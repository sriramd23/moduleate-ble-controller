/*
 * input_pipeline.h - INPUT-INTEGRATION-17OCT glue policy (K7/K8).
 *
 * Pure C17 (no SDK headers): one owner feeds one logical sample per poll into
 * the EXISTING shared cores (firmware/common/controller_logic): four
 * controller_button instances and one controller_encoder. All core state is
 * written only through the core APIs (reset/update). No queue, HID, BLE, ADC
 * or host output; scroll semantics are not assigned, so encoder steps are only
 * accumulated into a diagnostic total.
 *
 * Bit layout of active_mask equals CTRL_GPIO_IN_* (the application asserts
 * it at compile time): bit set = input logically active after polarity.
 *
 * Fault policy (design choice of this task, see DELIVERY.md):
 *  - The caller passes absolute milliseconds since boot. The first sample
 *    after init or after any fault uses elapsed 0. Otherwise the difference is
 *    computed in uint64_t; a difference greater than maximum_gap_ms is a gap
 *    fault detected BEFORE narrowing to the core's uint32_t. A negative time
 *    or a time earlier than the previous sample is a time fault.
 *  - Gap fault, time fault, invalid sample or unexpected core status: ALL four
 *    buttons and the encoder are reset through the core APIs, stable/armed
 *    masks and movement enable become false, no press/release is counted, the
 *    fault is counted, and the faulting sample is discarded. The next sample
 *    restarts like the first: buttons must observe release_ms of release
 *    before re-arming, the encoder takes a new baseline.
 *
 * Not thread-safe: one owner task calls every function.
 */
#ifndef INPUT_PIPELINE_H
#define INPUT_PIPELINE_H

#include <stdbool.h>
#include <stdint.h>

#include "controller_button.h"
#include "controller_encoder.h"

#ifdef __cplusplus
extern "C" {
#endif

#define INPUT_PIPELINE_BUTTON_COUNT 4u
#define INPUT_PIPELINE_BIT_LEFT     0u
#define INPUT_PIPELINE_BIT_RIGHT    1u
#define INPUT_PIPELINE_BIT_MIDDLE   2u
#define INPUT_PIPELINE_BIT_ENABLE   3u
#define INPUT_PIPELINE_BIT_ENC_A    4u
#define INPUT_PIPELINE_BIT_ENC_B    5u
#define INPUT_PIPELINE_INPUT_MASK   0x3Fu

/* No defaults; both must satisfy the core validity rules. maximum_gap_ms
 * must also be below UINT32_MAX. */
typedef struct {
    controller_button_config button;   /* shared by all four buttons */
    controller_encoder_config encoder;
} input_pipeline_config;

typedef enum {
    INPUT_PIPELINE_OK = 0,                /* sample processed                   */
    INPUT_PIPELINE_RESTARTED = 1,         /* first sample after init/fault:
                                             processed with elapsed 0          */
    INPUT_PIPELINE_INVALID_ARGUMENT = 2,  /* NULL or uninitialized; no change   */
    INPUT_PIPELINE_INPUT_INVALID = 3,     /* sample_valid false; all reset      */
    INPUT_PIPELINE_GAP_FAULT = 4,         /* elapsed > maximum_gap_ms; reset    */
    INPUT_PIPELINE_TIME_FAULT = 5,        /* negative or reversed time; reset   */
    INPUT_PIPELINE_CORE_ERROR = 6         /* unexpected core status; reset      */
} input_pipeline_status;

/* Treat as opaque except for reading the diagnostic fields. Counters
 * saturate; encoder_total saturates at INT32_MIN/INT32_MAX. */
typedef struct {
    uint32_t magic; /* zero-filled memory is rejected */
    input_pipeline_config config;
    controller_button_state buttons[INPUT_PIPELINE_BUTTON_COUNT];
    controller_encoder_state encoder;
    bool have_time;
    int64_t last_ms;

    /* Last processed sample (cleared by faults). */
    uint8_t raw_mask;    /* logical active mask of the last accepted sample */
    uint8_t stable_mask; /* debounced pressed, bits 0..3                    */
    uint8_t armed_mask;  /* armed, bits 0..3                                */
    bool movement_enable;
    uint64_t last_elapsed_ms;
    uint64_t max_elapsed_ms; /* largest measured difference, faults included */

    uint32_t press_count[INPUT_PIPELINE_BUTTON_COUNT];
    uint32_t release_count[INPUT_PIPELINE_BUTTON_COUNT];
    int32_t encoder_total;
    uint32_t encoder_invalid_count; /* INVALID_TRANSITION (diagonal) */
    uint32_t gap_fault_count;
    uint32_t time_fault_count;
    uint32_t input_invalid_count;
    uint32_t core_error_count;
} input_pipeline;

/* Validates config, copies it and resets every core state. On failure the
 * pipeline is left zero-filled (rejected by step). */
input_pipeline_status input_pipeline_init(input_pipeline *pipeline,
                                          const input_pipeline_config *config);

/* One poll. now_ms: absolute milliseconds since boot from the caller's clock.
 * active_mask is ignored when sample_valid is false. */
input_pipeline_status input_pipeline_step(input_pipeline *pipeline, int64_t now_ms,
                                          bool sample_valid, uint8_t active_mask);

#ifdef __cplusplus
}
#endif

#endif /* INPUT_PIPELINE_H */
