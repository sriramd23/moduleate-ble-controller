#ifndef CONTROLLER_MOTION_H
#define CONTROLLER_MOTION_H
#include <stdbool.h>
#include <stdint.h>
#include "controller_axes.h"

/* T13B native pure logic: linear per-axis velocity from the T13A normalized
 * axes with a signed fractional remainder. No default speed, clock, allocation,
 * persistence, transport or HID packing. Output is a bounded per-update pointer
 * count, NOT a HID report. Consumer contract: README.md in this directory. */

/* Numerator units per output count: CONTROLLER_AXES_NORMALIZED_MAX * 1000 ms/s. */
#define CONTROLLER_MOTION_DENOMINATOR 10000000
#define CONTROLLER_MOTION_DELTA_LIMIT_MAX 32767

typedef struct {
    /* Counts per second at |normalized| == 10000; nonzero. Software parameters,
     * not measured tuning. */
    uint16_t x_max_counts_per_second, y_max_counts_per_second;
    uint16_t max_delta_per_update; /* 1..32767, applied to each axis separately */
    uint32_t maximum_interval_ms;  /* nonzero; elapsed greater than this resets */
} controller_motion_config;
/* Per axis: signed remainder strictly inside +/-CONTROLLER_MOTION_DENOMINATOR
 * and last direction -1/0/+1. Direction 0 requires remainder 0; a nonzero
 * remainder has the sign of its direction. Reset before first use, after any
 * configuration change, discontinuity or failed report submission. */
typedef struct {
    int32_t x_remainder, y_remainder;
    int8_t x_direction, y_direction;
} controller_motion_state;
typedef struct { int16_t x, y; } controller_motion_output;
typedef enum {
    CONTROLLER_MOTION_OK = 0,
    CONTROLLER_MOTION_DISABLED,
    CONTROLLER_MOTION_TRANSPORT_NOT_READY,
    CONTROLLER_MOTION_UPSTREAM_NOT_OK,
    CONTROLLER_MOTION_INTERVAL_ZERO,
    CONTROLLER_MOTION_INTERVAL_EXCEEDED,
    CONTROLLER_MOTION_INVALID_ARGUMENT
} controller_motion_status;

void controller_motion_reset(controller_motion_state *state);
/* Any status other than OK leaves output neutral and state reset (each when
 * non-NULL). No pointer argument may overlap another. */
controller_motion_status controller_motion_update(
    const controller_motion_config *config, controller_motion_state *state,
    const controller_axes_output *axes, controller_axes_status axes_status,
    uint32_t elapsed_ms, bool movement_enabled, bool transport_ready,
    controller_motion_output *output);
#endif
