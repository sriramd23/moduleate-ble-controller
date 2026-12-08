/*
 * joystick_acquisition.h - portable sequential X/Y ADS1115 acquisition engine.
 *
 * Task JOYSTICK-ACQUISITION-17OCT. Contracts K4/K7/K8 (docs/contracts.md).
 *
 * Pure C17: no SDK include, no allocation, no sleep, no busy wait, no retry.
 * Uses ONLY the shared core driver/core/ads1115.c (linked, not forked):
 * checked start, config verify, readiness poll and signed result read.
 *
 * Fixed profile (ble-controller-plan.md rev 2 section 2; register encodings
 * via driver/include/ads1115.h, TI SBAS444E Table 8-3):
 *   X = AIN0/GND, Y = AIN1/GND, +/-4.096 V, single-shot, 860 SPS,
 *   comparator disabled (COMP_QUE=11b), other comparator fields reset value.
 *
 * OWNERSHIP PRECONDITION (K7): exactly one acquisition task owns the engine
 * object and the ads1115_dev_t for its whole lifetime. No ISR, BLE callback
 * or other task may call any function here, nor touch the device. There are
 * no internal locks.
 *
 * COOPERATIVE STEP: joystick_acq_step() performs at most ONE logical group
 * per call (checked start <=3 transfers; verify/poll/result 2 transfers each)
 * with a clock read before and after the group. The caller schedules calls
 * (joystick_acq_next_due_us only in IDLE); the engine never waits. Active
 * conversion groups must be stepped promptly within the channel deadline,
 * not delayed until the next pair period. The later RTOS owner supplies pacing.
 *
 * Native compilation/tests do not establish behaviour on silicon.
 */
#ifndef JOYSTICK_ACQUISITION_H
#define JOYSTICK_ACQUISITION_H

#include <stdbool.h>
#include <stdint.h>

#include "ads1115.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Design values from ble-controller-plan.md rev 2 section 3 / K7: 20 ms
 * nominal pair start period (50 pairs/s target, cadence unmeasured) and
 * 100 ms stale cutoff (age > limit is stale). Other values are rejected as
 * unsupported until a reviewed change (K8). */
#define JOYSTICK_ACQ_PERIOD_US 20000u
#define JOYSTICK_ACQ_STALE_LIMIT_US 100000u

/* Design choice JA-D3: finite readiness-poll guard per channel. One poll is
 * one step; the per-channel deadline (core conversion_deadline_us, 12326 us at
 * 860 SPS) normally expires first. Exhaustion with zero elapsed time is
 * CLOCK_FROZEN, otherwise POLL_LIMIT. Not a wall-clock safety guarantee. */
#define JOYSTICK_ACQ_MAX_READY_POLLS 256u

/* Monotonic 64-bit microsecond clock. Returns false if the source itself
 * reports a fault. Must return within a bounded time; must not do I2C. */
typedef bool (*joystick_acq_clock_fn)(void *ctx, int64_t *now_us);

typedef struct {
    const ads1115_dev_t *dev;       /* caller-owned, bound adapter */
    joystick_acq_clock_fn now_us;   /* required */
    void *clock_ctx;
    uint32_t period_us;             /* must equal JOYSTICK_ACQ_PERIOD_US */
    uint32_t stale_limit_us;        /* must equal JOYSTICK_ACQ_STALE_LIMIT_US */
} joystick_acq_config_t;

typedef enum {
    JOYSTICK_ACQ_OK = 0,
    JOYSTICK_ACQ_ERR_ARG,
    JOYSTICK_ACQ_ERR_UNSUPPORTED,
    JOYSTICK_ACQ_ERR_STATE
} joystick_acq_result_t;

typedef enum {
    JOYSTICK_ACQ_STATE_UNINIT = 0,
    JOYSTICK_ACQ_STATE_STOPPED, /* initialised or aborted; restart required */
    JOYSTICK_ACQ_STATE_IDLE,    /* waiting for next period start */
    JOYSTICK_ACQ_STATE_START,   /* next group: checked start of channel */
    JOYSTICK_ACQ_STATE_VERIFY,  /* next group: config readback */
    JOYSTICK_ACQ_STATE_POLL,    /* next group: readiness poll */
    JOYSTICK_ACQ_STATE_RESULT,  /* next group: conversion read */
    JOYSTICK_ACQ_STATE_FAULT    /* sticky until joystick_acq_restart */
} joystick_acq_state_t;

typedef enum {
    JOYSTICK_ACQ_FAULT_NONE = 0,
    JOYSTICK_ACQ_FAULT_CLOCK_SOURCE,   /* callback returned false */
    JOYSTICK_ACQ_FAULT_CLOCK_NEGATIVE, /* value < 0 */
    JOYSTICK_ACQ_FAULT_CLOCK_REVERSED, /* value below last observed value */
    JOYSTICK_ACQ_FAULT_CLOCK_FROZEN,   /* no elapsed time at poll exhaustion/result */
    JOYSTICK_ACQ_FAULT_POLL_LIMIT,
    JOYSTICK_ACQ_FAULT_DEADLINE,       /* elapsed >= channel deadline */
    JOYSTICK_ACQ_FAULT_DRIVER,         /* core status in fault_driver_status */
    JOYSTICK_ACQ_FAULT_CONFIG_MISMATCH,/* raw readback in fault_config_raw */
    JOYSTICK_ACQ_FAULT_SCHEDULE_EXHAUSTED,
    JOYSTICK_ACQ_FAULT_SEQUENCE_EXHAUSTED
} joystick_acq_fault_t;

typedef enum {
    JOYSTICK_ACQ_STEP_NOT_DUE = 0,  /* idle, no bus activity */
    JOYSTICK_ACQ_STEP_WORKING,      /* one group completed, pair pending */
    JOYSTICK_ACQ_STEP_PAIR_PUBLISHED,
    JOYSTICK_ACQ_STEP_FAULTED,      /* new or existing fault; no bus activity if existing */
    JOYSTICK_ACQ_STEP_STOPPED,      /* not started; no bus activity */
    JOYSTICK_ACQ_STEP_ERR_ARG
} joystick_acq_step_t;

typedef enum { JOYSTICK_ACQ_AXIS_X = 0, JOYSTICK_ACQ_AXIS_Y = 1 } joystick_acq_axis_t;

/* One complete pair. Timestamps are the engine clock: *_start_us is read
 * BEFORE the channel's checked start, *_done_us AFTER its result read.
 * Strictly x_start < x_done <= y_start < y_done (enforced). */
typedef struct {
    bool valid;          /* false => every other field is zero */
    uint32_t sequence;   /* 1.. ; never wraps (exhaustion faults) */
    int16_t x_code, y_code;
    int64_t x_start_us, x_done_us, y_start_us, y_done_us;
    int64_t age_us;      /* query now - x_start_us (conservative, oldest point) */
} joystick_acq_pair_t;

/* Caller-allocated; fields are engine-private. Tests may inspect them. */
typedef struct {
    joystick_acq_state_t state;
    joystick_acq_fault_t fault;
    ads1115_status_t fault_driver_status;
    uint16_t fault_config_raw;
    joystick_acq_axis_t fault_axis;

    const ads1115_dev_t *dev;
    joystick_acq_clock_fn now_us;
    void *clock_ctx;
    uint32_t period_us, stale_limit_us, channel_deadline_us;
    ads1115_config_t cfg[2];

    bool clock_seen;          /* clock_last_us meaningful (no zero sentinel) */
    int64_t clock_last_us;    /* monotonic baseline, retained across restart */
    int64_t next_start_us;    /* meaningful in IDLE..RESULT */
    uint32_t skipped_periods; /* saturating diagnostic */

    joystick_acq_axis_t axis; /* channel in progress */
    int64_t chan_start_us;
    uint32_t polls;
    int16_t partial_x_code;
    int64_t partial_x_start_us, partial_x_done_us;

    bool pair_present;
    uint32_t last_sequence;   /* 0 = none published; retained across restart */
    int16_t pair_x, pair_y;
    int64_t pair_x_start_us, pair_x_done_us, pair_y_start_us, pair_y_done_us;
} joystick_acq_t;

/* Validates config, encodes profile through the core, derives the channel
 * deadline via ads1115_conversion_deadline_us(860 SPS). No clock read, no bus
 * activity. State STOPPED. Rejects re-init of a non-UNINIT object (ERR_STATE);
 * the object must be zero-initialised before first init. */
joystick_acq_result_t joystick_acq_init(joystick_acq_t *acq,
                                        const joystick_acq_config_t *cfg);

/* STOPPED or FAULT -> IDLE, first period due immediately. Clears fault and all
 * partial state; retains clock baseline and sequence. Reads the clock once; a
 * clock fault leaves state FAULT (returns OK; inspect state). Restart does not
 * reset the adapter: a latched adapter fault requires its own reinit. */
joystick_acq_result_t joystick_acq_restart(joystick_acq_t *acq);

/* Any state except UNINIT -> STOPPED. Clears partial state and invalidates
 * the published pair. No bus activity. A conversion already started in the
 * ADC may still be running; a following checked start then reports ERR_BUSY
 * (fault) rather than relabelling it. */
joystick_acq_result_t joystick_acq_abort(joystick_acq_t *acq);

/* One cooperative step; see file header. */
joystick_acq_step_t joystick_acq_step(joystick_acq_t *acq);

/* Next period start (engine clock) only when IDLE; false while conversion
 * groups need prompt servicing or when stopped/faulted. Not a conversion wakeup. */
bool joystick_acq_next_due_us(const joystick_acq_t *acq, int64_t *due_us);

/* Snapshot at caller time now_us (same clock domain as the engine clock).
 * Design choice JA-D1: the previous complete pair stays readable while a new
 * acquisition is pending, gated by age; it is cleared immediately on any fault,
 * abort or restart. valid requires: pair present, state not FAULT/STOPPED,
 * 0 <= age <= stale_limit_us. now_us below the engine's clock baseline latches
 * CLOCK_REVERSED (negative: CLOCK_NEGATIVE). Output is all-zero when invalid. */
joystick_acq_result_t joystick_acq_get_pair(joystick_acq_t *acq, int64_t now_us,
                                            joystick_acq_pair_t *out);

const char *joystick_acq_fault_name(joystick_acq_fault_t fault);

#ifdef __cplusplus
}
#endif

#endif /* JOYSTICK_ACQUISITION_H */
