/*
 * runtime_snapshot.h - CONTROLLER-RUNTIME-20OCT copied latest-state snapshots
 * and the pure consumer-time validity policy (K4/K7/K8).
 *
 * Pure C17: no SDK include, no allocation, no clock read. Shared by the
 * ESP-IDF logger task and the native tests. The producer helpers only READ
 * the existing engine / pipeline objects (joystick_acquisition.h,
 * input_pipeline.h, linked in place) and are called solely by the task that
 * owns that object. Snapshots are plain values copied through length-one
 * FreeRTOS queues; they contain no pointer and no engine/core object.
 *
 * DESIGN CHOICES (this task; not measured properties):
 *  - A zero-filled snapshot has magic 0 and classifies ABSENT; a snapshot is
 *    never a successful sample unless its own flags and times say so.
 *  - Axis freshness is measured from the pair's OLDEST point (x_start_us), and
 *    valid through RT_AXIS_STALE_LIMIT_US inclusive (= JOYSTICK_ACQ_STALE_LIMIT_US).
 *  - Axis producer heartbeat (published_us) older than RT_AXIS_HEARTBEAT_LIMIT_US
 *    classifies OWNER_SILENT even if a pair is present.
 *  - Digital freshness is measured from the sample's clock read (sample_us),
 *    valid through RT_DIGITAL_MAX_AGE_US inclusive.
 *  - combined_enable is a DIAGNOSTIC predicate only: axis FRESH, digital FRESH
 *    and the pipeline's own movement_enable. No normalized axis output exists:
 *    no real calibration is available (JA-H2).
 *  - Axis and digital snapshots have independent producers, clocks reads and
 *    epochs; nothing here claims X/Y and digital inputs were read together.
 *    Cumulative counters cannot prove that no event was missed.
 */
#ifndef RUNTIME_SNAPSHOT_H
#define RUNTIME_SNAPSHOT_H

#include <stdbool.h>
#include <stdint.h>

#include "input_pipeline.h"
#include "joystick_acquisition.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RT_AXIS_MAGIC    0x52544158u /* "RTAX" */
#define RT_DIGITAL_MAGIC 0x52544449u /* "RTDI" */

#define RT_AXIS_STALE_LIMIT_US     100000
#define RT_AXIS_HEARTBEAT_LIMIT_US 100000
#define RT_DIGITAL_MAX_AGE_US      20000

/* Owner lifecycle as published by the owner itself. Zero is not a state. */
#define RT_OWNER_RUNNING     1u
#define RT_OWNER_INIT_FAILED 2u
#define RT_OWNER_FAULTED     3u /* owner-level fault, e.g. clock read failed */

/* Init stages (which call failed). */
#define RT_AXIS_STAGE_ADAPTER_INIT 1u
#define RT_AXIS_STAGE_ADAPTER_BIND 2u
#define RT_AXIS_STAGE_ENGINE_INIT  3u
#define RT_AXIS_STAGE_RESTART      4u
#define RT_AXIS_STAGE_CLOCK        5u
#define RT_DIGITAL_STAGE_PIPELINE_INIT  1u
#define RT_DIGITAL_STAGE_GPIO_CONFIGURE 2u

typedef struct {
    uint32_t magic;          /* RT_AXIS_MAGIC; anything else => ABSENT       */
    uint8_t owner_state;     /* RT_OWNER_*                                   */
    uint8_t init_stage;      /* RT_AXIS_STAGE_* when INIT_FAILED/FAULTED     */
    int32_t init_result;     /* adapter/engine result code of that stage     */
    int32_t cleanup_result;  /* adapter deinit result after init failure     */
    uint32_t publish_count;  /* saturating heartbeat counter                 */
    int64_t published_us;    /* owner clock at publication (heartbeat)       */

    bool pair_valid;         /* engine get_pair valid at published_us        */
    uint32_t sequence;       /* engine pair identity; 0 when !pair_valid     */
    int16_t x_code, y_code;  /* raw signed codes; 0 and meaningless if !valid */
    int64_t x_start_us, x_done_us, y_start_us, y_done_us;

    uint8_t engine_state;    /* joystick_acq_state_t                         */
    uint8_t engine_fault;    /* joystick_acq_fault_t                         */
    int32_t driver_status;   /* ads1115_status_t at engine fault             */
    uint16_t fault_config_raw;
    uint8_t adapter_state;   /* joystick_i2c_state_t (filled by SDK glue)    */
    uint8_t adapter_fault;   /* joystick_i2c_fault_t                         */
    int32_t bus_status;      /* ads1115_bus_status_t last classification     */
    int32_t sdk_err;         /* raw esp_err_t of last adapter SDK call       */

    uint32_t completed_pairs;  /* saturating, owner-counted PAIR_PUBLISHED   */
    uint32_t skipped_periods;  /* engine saturating counter                  */
} rt_axis_snapshot_t;

typedef struct {
    uint32_t magic;          /* RT_DIGITAL_MAGIC                             */
    uint8_t owner_state;
    uint8_t init_stage;
    int32_t init_result;     /* pipeline / ctrl_gpio status                  */
    int32_t sdk_err;         /* ctrl_gpio_detail.sdk_err                     */
    int32_t rollback_err;    /* ctrl_gpio_detail.rollback_err                */
    uint32_t publish_count;
    int64_t sample_us;       /* clock read for this sample (also heartbeat)  */

    bool gpio_valid;         /* ctrl_gpio_sample.valid                       */
    int32_t step_status;     /* input_pipeline_status of this sample         */
    uint8_t raw_mask, stable_mask, armed_mask;
    bool movement_enable;
    uint64_t last_elapsed_ms, max_elapsed_ms;
    uint32_t press_count[INPUT_PIPELINE_BUTTON_COUNT];
    uint32_t release_count[INPUT_PIPELINE_BUTTON_COUNT];
    int32_t encoder_total;
    uint32_t encoder_invalid_count, gap_fault_count, time_fault_count;
    uint32_t input_invalid_count, core_error_count;
} rt_digital_snapshot_t;

typedef enum {
    RT_CLASS_ABSENT = 0,     /* no mailbox item, or wrong/zero magic         */
    RT_CLASS_CLOCK_INVALID,  /* consumer clock negative                      */
    RT_CLASS_INIT_FAILED,    /* owner reported init failure and suspended    */
    RT_CLASS_MALFORMED,      /* negative/inconsistent snapshot fields        */
    RT_CLASS_FAULT,          /* engine/adapter/pipeline/owner fault          */
    RT_CLASS_FUTURE,         /* a snapshot time is after consumer now        */
    RT_CLASS_OWNER_SILENT,   /* axis heartbeat older than its limit          */
    RT_CLASS_NO_SAMPLE,      /* axis owner running, no valid pair published  */
    RT_CLASS_STALE,          /* sample age above its limit                   */
    RT_CLASS_FRESH
} rt_class_t;

typedef struct {
    rt_class_t axis;
    int64_t axis_age_us;           /* now - x_start_us, -1 if not computed  */
    int64_t axis_heartbeat_age_us; /* now - published_us, -1 if not computed */
    rt_class_t digital;
    int64_t digital_age_us;        /* now - sample_us, -1 if not computed   */
    bool digital_enable;           /* digital FRESH && movement_enable      */
    bool combined_enable;          /* axis FRESH && digital_enable           */
} rt_eval_t;

/* Overflow-safe age: true only when 0 <= then_us <= now_us; *age = now-then. */
bool rt_age_us(int64_t now_us, int64_t then_us, int64_t *age_us);

void rt_sat_inc_u32(uint32_t *counter);

/* Consumer policy. present = mailbox peek returned an item; s may be NULL. */
rt_class_t rt_classify_axis(const rt_axis_snapshot_t *s, bool present, int64_t now_us,
                            int64_t *age_us, int64_t *heartbeat_age_us);
rt_class_t rt_classify_digital(const rt_digital_snapshot_t *s, bool present, int64_t now_us,
                               int64_t *age_us);
void rt_evaluate(const rt_axis_snapshot_t *axis, bool axis_present,
                 const rt_digital_snapshot_t *digital, bool digital_present,
                 int64_t now_us, rt_eval_t *out);
const char *rt_class_name(rt_class_t c);

/* Producer helpers (owner task only). Engine fields and pair are rewritten;
 * owner counters, adapter fields and init fields are left to the caller.
 * pair must come from joystick_acq_get_pair(acq, published_us, pair). Any
 * engine state other than IDLE..RESULT forces pair_valid false. */
void rt_axis_fill_from_engine(rt_axis_snapshot_t *s, const joystick_acq_t *acq,
                              const joystick_acq_pair_t *pair, int64_t published_us);
void rt_axis_mark_init_failed(rt_axis_snapshot_t *s, uint8_t stage, int32_t result,
                              int64_t published_us);

void rt_digital_fill_from_pipeline(rt_digital_snapshot_t *s, const input_pipeline *p,
                                   input_pipeline_status step_status, bool gpio_valid,
                                   int64_t sample_us);
void rt_digital_mark_init_failed(rt_digital_snapshot_t *s, uint8_t stage, int32_t result,
                                 int64_t sample_us);

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_SNAPSHOT_H */
