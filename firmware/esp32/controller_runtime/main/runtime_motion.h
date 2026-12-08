/*
 * runtime_motion.h - MOTION-PREVIEW-20OCT calibrated-motion PREVIEW wrapper
 * (K7/K8).
 *
 * Pure C17: no SDK include, no allocation, no clock read, no logging. Consumes
 * the copied runtime snapshots (runtime_snapshot.h, policy reused unchanged)
 * and drives the EXISTING shared cores unchanged: controller_axes (T13A) and
 * controller_motion (T13B). Output is a bounded per-step dx/dy for a USB
 * serial PREVIEW only. It is NOT a HID report, NOT mouse movement and is never
 * queued to or submitted on any transport; nothing here asserts that a
 * transport is ready.
 *
 * Processing order of rm_step (each gate that fails writes neutral output and
 * resets axes hysteresis, motion remainders, the sub-ms residue and the time
 * baseline):
 *   1. rt_evaluate at the caller's now_us (always, first; copied into output).
 *   2. NULL arguments / corrupt wrapper state        -> INVALID_ARGUMENT.
 *   3. profile.calibration_valid false               -> UNCALIBRATED.
 *      profile.mapping_valid false                   -> MAPPING_UNREVIEWED.
 *      any config field outside its legal range      -> CONFIG_INVALID.
 *   4. now_us negative                               -> CLOCK_INVALID.
 *   5. digital class not FRESH                       -> DIGITAL_NOT_FRESH.
 *   6. pipeline movement_enable false                -> DISABLED.
 *   7. axis class not FRESH (strict microsecond
 *      cutoff RT_AXIS_STALE_LIMIT_US, checked BEFORE
 *      the floor-milliseconds axes API is called)    -> AXIS_NOT_FRESH.
 *   8. sequence discontinuity vs. the previous step  -> SEQUENCE_DISCONTINUITY
 *      (decreasing sequence, or same sequence with different pair time, or a
 *      newer sequence whose pair is not newer: owner restart/epoch change).
 *      Re-baselines at now_us; neutral.
 *   9. no baseline                                   -> BASELINE (neutral).
 *      now_us < previous                             -> CLOCK_BACKWARD.
 *      now_us - previous > maximum_interval_ms*1000  -> INTERVAL_EXCEEDED.
 *      Both re-baseline at now_us; neutral; no catch-up.
 *  10. now_us == previous                            -> DUPLICATE_TIME: neutral,
 *      state UNCHANGED (no gate failed; nothing is consumed twice).
 *  11. Otherwise elapsed = (now - previous) + residue_us; the residue (<1000 us)
 *      keeps sub-millisecond consumer time. elapsed_ms == 0 -> SUB_MS: axes are
 *      evaluated (normalized shown) but motion is not called; dx/dy 0.
 *      elapsed_ms >= 1 -> axes, swap, sign, motion -> OK.
 *
 * Cadence (design): motion is integrated over CONSUMER time between steps, at
 * the velocity implied by the newest fresh pair. A held pair (same sequence,
 * still fresh) may therefore drive motion at several distinct consumer times;
 * each consumer microsecond is consumed exactly once because the baseline only
 * moves forward and every reset drops all residue. The same consumer
 * timestamp never moves twice (DUPLICATE_TIME).
 *
 * Mapping (reviewed configuration, NOT inferred orientation): raw X/Y are ADC
 * channel labels only (A0/A1). The axes core normalizes per raw channel; then
 * swap_axes exchanges channels; then invert_x/invert_y negate the OUTPUT axes;
 * then motion runs per output axis with x/y_max_counts_per_second. Negation is
 * applied to normalized values bounded by +/-10000, never to raw int16 codes.
 */
#ifndef RUNTIME_MOTION_H
#define RUNTIME_MOTION_H

#include <stdbool.h>
#include <stdint.h>

#include "controller_axes.h"
#include "controller_motion.h"
#include "runtime_snapshot.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Required axes maximum_age_ms: must equal the snapshot policy limit. */
#define RM_AXIS_MAX_AGE_MS (RT_AXIS_STALE_LIMIT_US / 1000)
_Static_assert(RM_AXIS_MAX_AGE_MS * 1000 == RT_AXIS_STALE_LIMIT_US, "age ms/us");

/* Logger display bound for a queued preview item (design choice). */
#define RM_PREVIEW_MAX_AGE_US 40000

/* Sentinel for axes_result / motion_result when that core was not called. */
#define RM_NOT_RUN (-1)

typedef struct {
    bool calibration_valid; /* reviewed MEASURED raw endpoints/centre present   */
    bool mapping_valid;     /* reviewed swap/sign from human direction labels   */
    controller_axes_config axes;     /* per RAW channel (x = A0, y = A1)        */
    controller_motion_config motion; /* per OUTPUT axis (after swap)            */
    bool swap_axes; /* output x <- raw channel y and vice versa, before sign    */
    bool invert_x;  /* negate output x (after swap)                             */
    bool invert_y;  /* negate output y (after swap)                             */
} rm_profile_t;

typedef enum {
    RM_STATUS_OK = 0,
    RM_STATUS_SUB_MS,
    RM_STATUS_DUPLICATE_TIME,
    RM_STATUS_BASELINE,
    RM_STATUS_CLOCK_BACKWARD,
    RM_STATUS_INTERVAL_EXCEEDED,
    RM_STATUS_SEQUENCE_DISCONTINUITY,
    RM_STATUS_AXIS_NOT_FRESH,
    RM_STATUS_DISABLED,
    RM_STATUS_DIGITAL_NOT_FRESH,
    RM_STATUS_CLOCK_INVALID,
    RM_STATUS_CONFIG_INVALID,
    RM_STATUS_MAPPING_UNREVIEWED,
    RM_STATUS_UNCALIBRATED,
    RM_STATUS_CORE_REJECTED, /* shared core returned non-OK after our gates   */
    RM_STATUS_INVALID_ARGUMENT
} rm_status_t;

/* Owned by exactly one task. Initialize with rm_init before first use. */
typedef struct {
    controller_axes_state axes;
    controller_motion_state motion;
    bool have_baseline;
    int64_t last_us;          /* consumer time of baseline/last step, >= 0   */
    uint32_t residue_us;      /* < 1000: consumer time not yet given to motion */
    uint32_t last_sequence;   /* pair sequence at last_us                    */
    int64_t last_x_start_us;  /* that pair's x_start_us                      */
    uint32_t step_count;      /* saturating, every rm_step call              */
    uint32_t reset_count;     /* saturating, every gate reset / re-baseline  */
} rm_state_t;

/* Plain value; copied through the length-one preview queue. */
typedef struct {
    rm_status_t status;
    rt_eval_t eval;         /* rt_evaluate result at now_us                    */
    int64_t now_us;         /* consumer time of this step                      */
    uint32_t sequence;      /* pair sequence used, 0 if none                   */
    int32_t axes_result;    /* controller_axes_status or RM_NOT_RUN            */
    int32_t motion_result;  /* controller_motion_status or RM_NOT_RUN          */
    int16_t norm_x, norm_y; /* OUTPUT axes after swap/sign, -10000..10000      */
    int16_t dx, dy;         /* PREVIEW step counts, |d| <= max_delta_per_update */
    uint32_t elapsed_ms;    /* milliseconds given to motion this step          */
    bool calibration_valid; /* copied profile flags                            */
    bool mapping_valid;
    bool preview_sink_ready; /* always true: LOCAL PREVIEW sink only, no HID   */
    uint32_t step_count, reset_count;
} rm_output_t;

typedef enum {
    RM_PV_ABSENT = 0,        /* no queued preview                              */
    RM_PV_FUTURE,            /* preview time after logger now, or clock bad    */
    RM_PV_OLD,               /* preview age > RM_PREVIEW_MAX_AGE_US            */
    RM_PV_INPUT_NOT_CURRENT, /* logger's own evaluation: not combined_enable   */
    RM_PV_CURRENT
} rm_pv_class_t;

void rm_init(rm_state_t *state);

/* Validates a profile; OK, UNCALIBRATED, MAPPING_UNREVIEWED, CONFIG_INVALID or
 * INVALID_ARGUMENT (NULL). */
rm_status_t rm_profile_check(const rm_profile_t *profile);

/* One preview step. axis/digital are copies (may be zero-filled when absent).
 * Always writes *out when out is non-NULL. No pointer may overlap another. */
rm_status_t rm_step(rm_state_t *state, const rm_profile_t *profile,
                    const rt_axis_snapshot_t *axis, bool axis_present,
                    const rt_digital_snapshot_t *digital, bool digital_present,
                    int64_t now_us, rm_output_t *out);

/* Logger-side display gate. A nonzero preview may be shown only when CURRENT:
 * 0 <= now_us - pv->now_us <= RM_PREVIEW_MAX_AGE_US and the logger's own
 * evaluation at now_us has combined_enable. *age_us = -1 if not computed. */
rm_pv_class_t rm_preview_classify(const rm_output_t *pv, bool present, int64_t now_us,
                                  const rt_eval_t *current, int64_t *age_us);

const char *rm_status_name(rm_status_t s);
const char *rm_pv_name(rm_pv_class_t c);

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_MOTION_H */
