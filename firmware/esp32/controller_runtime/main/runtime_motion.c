/* runtime_motion.c - see runtime_motion.h. */
#include "runtime_motion.h"

#include <stddef.h>

/* Drop every piece of carried motion state: hysteresis, remainders, sub-ms
 * residue and the time/sequence baseline. Counters are kept. */
static void reset_all(rm_state_t *state)
{
    controller_axes_reset(&state->axes);
    controller_motion_reset(&state->motion);
    state->have_baseline = false;
    state->last_us = 0;
    state->residue_us = 0u;
    state->last_sequence = 0u;
    state->last_x_start_us = 0;
    rt_sat_inc_u32(&state->reset_count);
}

/* Reset, then take now_us and this pair as the new baseline. */
static void rebaseline(rm_state_t *state, int64_t now_us, const rt_axis_snapshot_t *axis)
{
    reset_all(state);
    state->have_baseline = true;
    state->last_us = now_us;
    state->last_sequence = axis->sequence;
    state->last_x_start_us = axis->x_start_us;
}

void rm_init(rm_state_t *state)
{
    if (state != NULL) {
        *state = (rm_state_t){0};
        controller_axes_reset(&state->axes);
        controller_motion_reset(&state->motion);
    }
}

static bool valid_axis(const controller_axis_config *a)
{
    return a->minimum < a->centre && a->centre < a->maximum &&
           a->exit_deadzone < a->enter_deadzone &&
           a->enter_deadzone < CONTROLLER_AXES_NORMALIZED_MAX;
}

rm_status_t rm_profile_check(const rm_profile_t *profile)
{
    const controller_motion_config *m;

    if (profile == NULL) {
        return RM_STATUS_INVALID_ARGUMENT;
    }
    if (!profile->calibration_valid) {
        return RM_STATUS_UNCALIBRATED;
    }
    if (!profile->mapping_valid) {
        return RM_STATUS_MAPPING_UNREVIEWED;
    }
    m = &profile->motion;
    /* Checked here as well as in the cores so a bad profile is reported as a
     * configuration error and never reaches a core. */
    if (!valid_axis(&profile->axes.x) || !valid_axis(&profile->axes.y) ||
        profile->axes.maximum_age_ms != (uint32_t)RM_AXIS_MAX_AGE_MS ||
        m->x_max_counts_per_second == 0u || m->y_max_counts_per_second == 0u ||
        m->max_delta_per_update < 1u ||
        m->max_delta_per_update > (uint16_t)CONTROLLER_MOTION_DELTA_LIMIT_MAX ||
        m->maximum_interval_ms == 0u) {
        return RM_STATUS_CONFIG_INVALID;
    }
    return RM_STATUS_OK;
}

static bool valid_state(const rm_state_t *state)
{
    return state->residue_us < 1000u && state->last_us >= 0 &&
           (state->have_baseline || (state->last_us == 0 && state->residue_us == 0u));
}

/* Same owner epoch and not older than the previous step's pair. */
static bool sequence_continuous(const rm_state_t *state, const rt_axis_snapshot_t *axis)
{
    if (axis->sequence == state->last_sequence) {
        return axis->x_start_us == state->last_x_start_us;
    }
    return axis->sequence > state->last_sequence && axis->x_start_us > state->last_x_start_us;
}

/* |v| <= 10000, so negation cannot overflow int16_t. */
static int16_t negate_normalized(int16_t v)
{
    return (int16_t)(-(int32_t)v);
}

static void map_axes(const rm_profile_t *profile, const controller_axes_output *raw,
                     controller_axes_output *mapped)
{
    mapped->x = profile->swap_axes ? raw->y : raw->x;
    mapped->y = profile->swap_axes ? raw->x : raw->y;
    if (profile->invert_x) {
        mapped->x = negate_normalized(mapped->x);
    }
    if (profile->invert_y) {
        mapped->y = negate_normalized(mapped->y);
    }
}

rm_status_t rm_step(rm_state_t *state, const rm_profile_t *profile,
                    const rt_axis_snapshot_t *axis, bool axis_present,
                    const rt_digital_snapshot_t *digital, bool digital_present,
                    int64_t now_us, rm_output_t *out)
{
    controller_axes_output raw_norm;
    controller_axes_output mapped;
    controller_motion_output delta;
    controller_axes_status ast;
    controller_motion_status mst;
    rm_status_t st;
    int64_t elapsed_us;
    uint32_t elapsed_ms;

    if (out == NULL) {
        if (state != NULL) {
            reset_all(state);
        }
        return RM_STATUS_INVALID_ARGUMENT;
    }
    *out = (rm_output_t){0};
    out->status = RM_STATUS_INVALID_ARGUMENT;
    out->now_us = now_us;
    out->axes_result = RM_NOT_RUN;
    out->motion_result = RM_NOT_RUN;
    out->preview_sink_ready = true;
    if (axis == NULL || digital == NULL || state == NULL || profile == NULL) {
        if (state != NULL) {
            reset_all(state);
        }
        return RM_STATUS_INVALID_ARGUMENT;
    }
    /* 1. Policy evaluation always first, at the caller's single clock read. */
    rt_evaluate(axis, axis_present, digital, digital_present, now_us, &out->eval);
    out->calibration_valid = profile->calibration_valid;
    out->mapping_valid = profile->mapping_valid;
    rt_sat_inc_u32(&state->step_count);

    /* UNCALIBRATED / MAPPING_UNREVIEWED / CONFIG_INVALID come from the check. */
    st = valid_state(state) ? rm_profile_check(profile) : RM_STATUS_INVALID_ARGUMENT;
    if (st == RM_STATUS_OK) {
        if (now_us < 0) {
            st = RM_STATUS_CLOCK_INVALID;
        } else if (out->eval.digital != RT_CLASS_FRESH) {
            st = RM_STATUS_DIGITAL_NOT_FRESH;
        } else if (!out->eval.digital_enable) {
            st = RM_STATUS_DISABLED;
        } else if (out->eval.axis != RT_CLASS_FRESH) {
            /* Strict microsecond cutoff (age_us > 100000 is stale) decided
             * here, before the floor-milliseconds axes API could accept
             * 100.999 ms. */
            st = RM_STATUS_AXIS_NOT_FRESH;
        }
    }
    if (st != RM_STATUS_OK) {
        reset_all(state);
        out->step_count = state->step_count;
        out->reset_count = state->reset_count;
        out->status = st;
        return st;
    }
    out->sequence = axis->sequence;

    /* 8./9. Discontinuities: re-baseline, neutral, no catch-up. */
    st = RM_STATUS_OK;
    if (!state->have_baseline) {
        st = RM_STATUS_BASELINE;
    } else if (!sequence_continuous(state, axis)) {
        st = RM_STATUS_SEQUENCE_DISCONTINUITY;
    } else if (now_us < state->last_us) {
        st = RM_STATUS_CLOCK_BACKWARD;
    } else if (now_us - state->last_us >
               (int64_t)profile->motion.maximum_interval_ms * 1000) {
        st = RM_STATUS_INTERVAL_EXCEEDED;
    }
    if (st != RM_STATUS_OK) {
        rebaseline(state, now_us, axis);
        out->step_count = state->step_count;
        out->reset_count = state->reset_count;
        out->status = st;
        return st;
    }
    /* 10. Same consumer timestamp: nothing new to consume; state unchanged. */
    if (now_us == state->last_us) {
        out->step_count = state->step_count;
        out->reset_count = state->reset_count;
        out->status = RM_STATUS_DUPLICATE_TIME;
        return RM_STATUS_DUPLICATE_TIME;
    }

    /* 11. 0 < now - last <= maximum_interval_ms * 1000 and residue < 1000, so
     * elapsed_ms <= maximum_interval_ms fits uint32_t. */
    elapsed_us = (now_us - state->last_us) + (int64_t)state->residue_us;
    elapsed_ms = (uint32_t)(elapsed_us / 1000);

    /* eval.axis FRESH guarantees 0 <= axis_age_us <= 100000, so the floor ms
     * value is <= 100 == maximum_age_ms and the core cannot re-decide it. */
    ast = controller_axes_update(&profile->axes, &state->axes, axis->x_code, axis->y_code,
                                 (uint32_t)(out->eval.axis_age_us / 1000), axis->pair_valid,
                                 true, &raw_norm);
    out->axes_result = (int32_t)ast;
    if (ast != CONTROLLER_AXES_OK) {
        reset_all(state);
        out->step_count = state->step_count;
        out->reset_count = state->reset_count;
        out->status = RM_STATUS_CORE_REJECTED;
        return RM_STATUS_CORE_REJECTED;
    }
    map_axes(profile, &raw_norm, &mapped);

    state->last_us = now_us;
    state->last_sequence = axis->sequence;
    state->last_x_start_us = axis->x_start_us;
    state->residue_us = (uint32_t)(elapsed_us % 1000);

    if (elapsed_ms == 0u) {
        /* Motion's INTERVAL_ZERO would drop the remainder; keep the residue
         * instead and emit no movement. */
        out->norm_x = mapped.x;
        out->norm_y = mapped.y;
        out->step_count = state->step_count;
        out->reset_count = state->reset_count;
        out->status = RM_STATUS_SUB_MS;
        return RM_STATUS_SUB_MS;
    }
    /* transport_ready = true is ONLY local preview-sink readiness: the output
     * goes to a serial PREVIEW line, never a HID/BLE transport. */
    mst = controller_motion_update(&profile->motion, &state->motion, &mapped, ast, elapsed_ms,
                                   true, true, &delta);
    out->motion_result = (int32_t)mst;
    if (mst != CONTROLLER_MOTION_OK) {
        reset_all(state);
        out->step_count = state->step_count;
        out->reset_count = state->reset_count;
        out->status = RM_STATUS_CORE_REJECTED;
        return RM_STATUS_CORE_REJECTED;
    }
    out->norm_x = mapped.x;
    out->norm_y = mapped.y;
    out->dx = delta.x;
    out->dy = delta.y;
    out->elapsed_ms = elapsed_ms;
    out->step_count = state->step_count;
    out->reset_count = state->reset_count;
    out->status = RM_STATUS_OK;
    return RM_STATUS_OK;
}

rm_pv_class_t rm_preview_classify(const rm_output_t *pv, bool present, int64_t now_us,
                                  const rt_eval_t *current, int64_t *age_us)
{
    int64_t age = -1;
    rm_pv_class_t c;

    if (!present || pv == NULL) {
        c = RM_PV_ABSENT;
    } else if (!rt_age_us(now_us, pv->now_us, &age)) {
        c = RM_PV_FUTURE;
    } else if (age > RM_PREVIEW_MAX_AGE_US) {
        c = RM_PV_OLD;
    } else if (current == NULL || !current->combined_enable) {
        c = RM_PV_INPUT_NOT_CURRENT;
    } else {
        c = RM_PV_CURRENT;
    }
    if (age_us != NULL) {
        *age_us = age;
    }
    return c;
}

const char *rm_status_name(rm_status_t s)
{
    switch (s) {
    case RM_STATUS_OK: return "OK";
    case RM_STATUS_SUB_MS: return "SUB_MS";
    case RM_STATUS_DUPLICATE_TIME: return "DUPLICATE_TIME";
    case RM_STATUS_BASELINE: return "BASELINE";
    case RM_STATUS_CLOCK_BACKWARD: return "CLOCK_BACKWARD";
    case RM_STATUS_INTERVAL_EXCEEDED: return "INTERVAL_EXCEEDED";
    case RM_STATUS_SEQUENCE_DISCONTINUITY: return "SEQUENCE_DISCONTINUITY";
    case RM_STATUS_AXIS_NOT_FRESH: return "AXIS_NOT_FRESH";
    case RM_STATUS_DISABLED: return "DISABLED";
    case RM_STATUS_DIGITAL_NOT_FRESH: return "DIGITAL_NOT_FRESH";
    case RM_STATUS_CLOCK_INVALID: return "CLOCK_INVALID";
    case RM_STATUS_CONFIG_INVALID: return "CONFIG_INVALID";
    case RM_STATUS_MAPPING_UNREVIEWED: return "MAPPING_UNREVIEWED";
    case RM_STATUS_UNCALIBRATED: return "UNCALIBRATED";
    case RM_STATUS_CORE_REJECTED: return "CORE_REJECTED";
    case RM_STATUS_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
    default: return "UNKNOWN";
    }
}

const char *rm_pv_name(rm_pv_class_t c)
{
    switch (c) {
    case RM_PV_ABSENT: return "ABSENT";
    case RM_PV_FUTURE: return "FUTURE";
    case RM_PV_OLD: return "OLD";
    case RM_PV_INPUT_NOT_CURRENT: return "INPUT_NOT_CURRENT";
    case RM_PV_CURRENT: return "CURRENT";
    default: return "UNKNOWN";
    }
}
