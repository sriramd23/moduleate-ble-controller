/* Measured profile for USB PREVIEW only, 20 October 2026.
 * Evidence and selection rules: hardware/controller/joystick-calibration-2026-10-20.json.
 * A0/A1 raw endpoints from deliberate full sweep; centre from hands-off median.
 * Right=A1 high, down=A0 low in the user's tested mounting orientation.
 * No NVS persistence or HID output. Tuning below is provisional software design.
 * Changing this compile-time profile requires a reset/reflash (no live mutation).
 */
#ifndef MOTION_PROFILE_H
#define MOTION_PROFILE_H
#include "runtime_motion.h"
#define MOTION_PROFILE_LABEL "MEASURED_20261020_USB_PREVIEW"
#define MOTION_PROFILE_INITIALIZER \
 { .calibration_valid=true, .mapping_valid=true, \
   .axes={.x={.minimum=12,.centre=13195,.maximum=26460,.exit_deadzone=700u,.enter_deadzone=1000u}, \
          .y={.minimum=13,.centre=13846,.maximum=26458,.exit_deadzone=700u,.enter_deadzone=1000u}, \
          .maximum_age_ms=100u}, \
   .motion={.x_max_counts_per_second=300u,.y_max_counts_per_second=300u, \
            .max_delta_per_update=30u,.maximum_interval_ms=100u}, \
   .swap_axes=true,.invert_x=false,.invert_y=true }
#endif
