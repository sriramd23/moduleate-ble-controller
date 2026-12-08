#ifndef CONTROLLER_AXES_H
#define CONTROLLER_AXES_H
#include <stdbool.h>
#include <stdint.h>

/* T13A native pure logic: no default calibration, clock, allocation or HID output.
 * Output is a signed normalized displacement, NOT a velocity or HID report.
 * Consumer contract: README.md in this directory. */
#define CONTROLLER_AXES_NORMALIZED_MAX 10000

typedef struct {
    int16_t minimum, centre, maximum;       /* raw counts, minimum < centre < maximum */
    uint16_t exit_deadzone, enter_deadzone; /* normalized, exit < enter < 10000 */
} controller_axis_config;
typedef struct {
    controller_axis_config x, y;
    uint32_t maximum_age_ms; /* nonzero; age greater than this is stale */
} controller_axes_config;
/* Hysteresis state, -1/0/+1 per axis. Reset before first use and after any
 * configuration change. */
typedef struct { int8_t x_direction, y_direction; } controller_axes_state;
typedef struct { int16_t x, y; } controller_axes_output;
typedef enum {
    CONTROLLER_AXES_OK = 0,
    CONTROLLER_AXES_DISABLED,
    CONTROLLER_AXES_STALE,
    CONTROLLER_AXES_INVALID_PAIR,
    CONTROLLER_AXES_INVALID_ARGUMENT
} controller_axes_status;

void controller_axes_reset(controller_axes_state *state);
/* Any status other than OK leaves output neutral and state reset. */
controller_axes_status controller_axes_update(
    const controller_axes_config *config, controller_axes_state *state,
    int16_t raw_x, int16_t raw_y, uint32_t pair_age_ms,
    bool pair_valid, bool movement_enabled, controller_axes_output *output);
#endif
