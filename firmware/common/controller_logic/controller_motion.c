#include "controller_motion.h"
#include <stddef.h>

void controller_motion_reset(controller_motion_state *state)
{
    if (state != NULL) {
        state->x_remainder = 0;
        state->y_remainder = 0;
        state->x_direction = 0;
        state->y_direction = 0;
    }
}

static bool valid_config(const controller_motion_config *config)
{
    return config->x_max_counts_per_second != 0 && config->y_max_counts_per_second != 0 &&
           config->max_delta_per_update >= 1 &&
           config->max_delta_per_update <= CONTROLLER_MOTION_DELTA_LIMIT_MAX &&
           config->maximum_interval_ms != 0;
}

static bool valid_axis_state(int32_t remainder, int8_t direction)
{
    if (remainder <= -CONTROLLER_MOTION_DENOMINATOR || remainder >= CONTROLLER_MOTION_DENOMINATOR)
        return false;
    if (direction == 0) return remainder == 0;
    if (direction == 1) return remainder >= 0;
    if (direction == -1) return remainder <= 0;
    return false;
}

static bool valid_normalized(int16_t value)
{
    return value >= -CONTROLLER_AXES_NORMALIZED_MAX && value <= CONTROLLER_AXES_NORMALIZED_MAX;
}

/* Explicit enumerator list: an out-of-range value converted to the enum type
 * is rejected instead of being treated as a failure or success. */
static bool known_upstream(controller_axes_status status)
{
    switch (status) {
    case CONTROLLER_AXES_OK:
    case CONTROLLER_AXES_DISABLED:
    case CONTROLLER_AXES_STALE:
    case CONTROLLER_AXES_INVALID_PAIR:
    case CONTROLLER_AXES_INVALID_ARGUMENT:
        return true;
    default:
        return false;
    }
}

static int16_t axis_motion(int16_t normalized, uint16_t counts_per_second, uint32_t elapsed_ms,
                           int32_t limit, int32_t *remainder, int8_t *direction)
{
    int8_t sign;
    int64_t numerator, quotient;
    if (normalized == 0) {
        *remainder = 0;
        *direction = 0;
        return 0;
    }
    sign = (int8_t)(normalized > 0 ? 1 : -1);
    /* Reversal drops the fraction accumulated in the old direction. Validated
     * state has remainder 0 whenever direction is 0. */
    if (*direction != sign) *remainder = 0;
    *direction = sign;
    /* Widen before multiplying: |normalized| <= 10000, counts <= 65535 and
     * elapsed <= 4294967295 give |product| <= 2814706816778250000; adding
     * |remainder| <= 9999999 stays below INT64_MAX 9223372036854775807.
     * Product and remainder share a sign, and / and % truncate toward zero
     * (C99+), so the new remainder is zero or has the input's sign and
     * |remainder| < 10000000. */
    numerator = (int64_t)normalized * (int64_t)counts_per_second * (int64_t)elapsed_ms +
                (int64_t)*remainder;
    quotient = numerator / (int64_t)CONTROLLER_MOTION_DENOMINATOR;
    if (quotient > limit || quotient < -limit) {
        /* Clipped: discard ALL remainder; never replay a backlog. Equality
         * with the limit is not clipping and keeps the fraction. */
        *remainder = 0;
        return (int16_t)((int32_t)sign * limit);
    }
    *remainder = (int32_t)(numerator % (int64_t)CONTROLLER_MOTION_DENOMINATOR);
    return (int16_t)quotient;
}

controller_motion_status controller_motion_update(
    const controller_motion_config *config, controller_motion_state *state,
    const controller_axes_output *axes, controller_axes_status axes_status,
    uint32_t elapsed_ms, bool movement_enabled, bool transport_ready,
    controller_motion_output *output)
{
    controller_motion_status status = CONTROLLER_MOTION_OK;
    int32_t limit;
    if (output != NULL) { output->x = 0; output->y = 0; }
    if (config == NULL || state == NULL || axes == NULL || output == NULL ||
        !valid_config(config) ||
        !valid_axis_state(state->x_remainder, state->x_direction) ||
        !valid_axis_state(state->y_remainder, state->y_direction) ||
        !known_upstream(axes_status) || !valid_normalized(axes->x) || !valid_normalized(axes->y)) {
        controller_motion_reset(state);
        return CONTROLLER_MOTION_INVALID_ARGUMENT;
    }
    /* Precedence after argument validation: disabled, transport not ready,
     * upstream not OK, zero interval, interval exceeded. */
    if (!movement_enabled) status = CONTROLLER_MOTION_DISABLED;
    else if (!transport_ready) status = CONTROLLER_MOTION_TRANSPORT_NOT_READY;
    else if (axes_status != CONTROLLER_AXES_OK) status = CONTROLLER_MOTION_UPSTREAM_NOT_OK;
    else if (elapsed_ms == 0) status = CONTROLLER_MOTION_INTERVAL_ZERO;
    else if (elapsed_ms > config->maximum_interval_ms) status = CONTROLLER_MOTION_INTERVAL_EXCEEDED;
    if (status != CONTROLLER_MOTION_OK) {
        controller_motion_reset(state);
        return status;
    }
    limit = (int32_t)config->max_delta_per_update;
    output->x = axis_motion(axes->x, config->x_max_counts_per_second, elapsed_ms, limit,
                            &state->x_remainder, &state->x_direction);
    output->y = axis_motion(axes->y, config->y_max_counts_per_second, elapsed_ms, limit,
                            &state->y_remainder, &state->y_direction);
    return status;
}
