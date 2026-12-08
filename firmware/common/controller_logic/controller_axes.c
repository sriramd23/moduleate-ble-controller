#include "controller_axes.h"
#include <stddef.h>

void controller_axes_reset(controller_axes_state *state)
{
    if (state != NULL) {
        state->x_direction = 0;
        state->y_direction = 0;
    }
}

static bool valid_axis(const controller_axis_config *axis)
{
    return axis->minimum < axis->centre && axis->centre < axis->maximum &&
           axis->exit_deadzone < axis->enter_deadzone &&
           axis->enter_deadzone < CONTROLLER_AXES_NORMALIZED_MAX;
}

static bool valid_direction(int8_t direction)
{
    return direction >= -1 && direction <= 1;
}

static int16_t axis_value(const controller_axis_config *axis, int16_t raw,
                          int8_t *active_direction)
{
    int32_t delta = (int32_t)raw - (int32_t)axis->centre;
    int32_t span = delta < 0 ? (int32_t)axis->centre - (int32_t)axis->minimum :
                               (int32_t)axis->maximum - (int32_t)axis->centre;
    int32_t direction = delta < 0 ? -1 : 1;
    /* Validated config gives |delta| <= 65534 and span >= 1, so the largest
     * product 65534 * 10000 fits int32_t. Division truncates toward zero. */
    int32_t magnitude = (delta < 0 ? -delta : delta) * CONTROLLER_AXES_NORMALIZED_MAX / span;
    if (magnitude > CONTROLLER_AXES_NORMALIZED_MAX) magnitude = CONTROLLER_AXES_NORMALIZED_MAX;
    /* Reversal drops hysteresis: the new direction must cross entry itself. */
    if ((int32_t)*active_direction != direction) *active_direction = 0;
    if (magnitude <= (int32_t)axis->exit_deadzone) *active_direction = 0;
    else if (magnitude > (int32_t)axis->enter_deadzone) *active_direction = (int8_t)direction;
    if (*active_direction == 0) return 0;
    return (int16_t)(direction * magnitude);
}

controller_axes_status controller_axes_update(
    const controller_axes_config *config, controller_axes_state *state,
    int16_t raw_x, int16_t raw_y, uint32_t pair_age_ms,
    bool pair_valid, bool movement_enabled, controller_axes_output *output)
{
    controller_axes_status status = CONTROLLER_AXES_OK;
    if (output != NULL) { output->x = 0; output->y = 0; }
    if (config == NULL || state == NULL || output == NULL ||
        !valid_axis(&config->x) || !valid_axis(&config->y) ||
        config->maximum_age_ms == 0 ||
        !valid_direction(state->x_direction) || !valid_direction(state->y_direction)) {
        controller_axes_reset(state);
        return CONTROLLER_AXES_INVALID_ARGUMENT;
    }
    /* Precedence after argument validation: disabled, invalid pair, stale. */
    if (!movement_enabled) status = CONTROLLER_AXES_DISABLED;
    else if (!pair_valid) status = CONTROLLER_AXES_INVALID_PAIR;
    else if (pair_age_ms > config->maximum_age_ms) status = CONTROLLER_AXES_STALE;
    if (status != CONTROLLER_AXES_OK) {
        controller_axes_reset(state);
        return status;
    }
    output->x = axis_value(&config->x, raw_x, &state->x_direction);
    output->y = axis_value(&config->y, raw_y, &state->y_direction);
    return status;
}
