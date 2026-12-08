/*
 * controller_encoder.h - pure quadrature decoding core (offline batch stage 1).
 *
 * Scope: docs/dispatch-controller-offline-2026-10-13.md item 1 (T13 subset;
 * K7/K8; controller plan rev 2 sections 3/4). Pure C17: no GPIO, ISR, clock,
 * timing debounce, allocation, queue or HID. One state per encoder.
 *
 * DESIGN CHOICES (not physical facts; see README "Encoder"):
 *  - Logical AB code = (A << 1) | B, 0..3. The adapter owns pin polarity.
 *  - Positive cycle is 00 -> 01 -> 11 -> 10 -> 00. Whether that is clockwise
 *    on any real encoder is unknown; `invert` exists so a later bench step
 *    can choose the sign without changing the core.
 *  - transitions_per_step (1, 2 or 4) is an explicit parameter. The mapping of
 *    electrical transitions to physical detents is NOT inferred (P08).
 *  - A transition opposite to the current partial progress subtracts from it,
 *    preserving net progress. One transition per step emits adjacent bounce
 *    as opposite steps; larger thresholds cannot suppress every bounce near
 *    a commit boundary. This is not a physical debounce guarantee.
 */
#ifndef CONTROLLER_ENCODER_H
#define CONTROLLER_ENCODER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* No defaults: transitions_per_step in {1, 2, 4}; invert in {0, 1}. */
typedef struct {
    uint8_t transitions_per_step;
    uint8_t invert;
} controller_encoder_config;

/* Zero is not a phase, so zero-filled memory is rejected. */
#define CONTROLLER_ENCODER_PHASE_NO_BASELINE 1
#define CONTROLLER_ENCODER_PHASE_TRACKING    2

/*
 * Treat as opaque; only reset/update write it. Invariants (else
 * INVALID_ARGUMENT): phase is a PHASE_* value; NO_BASELINE implies
 * last_ab == 0 and partial == 0; last_ab <= 3; |partial| < transitions_per_step.
 */
typedef struct {
    uint8_t phase;
    uint8_t last_ab;
    int8_t partial; /* signed transitions since the last emitted step */
} controller_encoder_state;

typedef enum {
    CONTROLLER_ENCODER_OK = 0,                 /* tracked; steps may be +-1/0 */
    CONTROLLER_ENCODER_BASELINE = 1,           /* first sample; no movement   */
    CONTROLLER_ENCODER_INVALID_TRANSITION = 2, /* diagonal; rebaselined       */
    CONTROLLER_ENCODER_INVALID_ARGUMENT = 3,   /* NULL, config, state, ab > 3 */
    CONTROLLER_ENCODER_DISABLED = 4,
    CONTROLLER_ENCODER_INPUT_INVALID = 5
} controller_encoder_status;

typedef struct {
    int8_t steps; /* -1, 0 or +1 wheel steps committed by this sample */
} controller_encoder_output;

/* Writes the canonical NO_BASELINE state. NULL is a safe no-op. */
void controller_encoder_reset(controller_encoder_state *state);

/* true when config fields are within the legal ranges. NULL => false. */
bool controller_encoder_config_valid(const controller_encoder_config *config);

/*
 * One sample of the logical AB code. Output steps is written on every path
 * (0 unless OK commits a step). Precedence: INVALID_ARGUMENT, DISABLED,
 * INPUT_INVALID; each resets *state and neutralizes *output when non-NULL.
 * Otherwise: no baseline => BASELINE (stores ab); same code => OK, 0 steps;
 * adjacent code => OK, partial progress +-1 and a step at |partial| ==
 * transitions_per_step; diagonal (both bits changed) => INVALID_TRANSITION,
 * partial cleared, ab stored as the new baseline.
 */
controller_encoder_status controller_encoder_update(
    const controller_encoder_config *config, controller_encoder_state *state,
    uint8_t ab, bool input_valid, bool enabled, controller_encoder_output *output);

#ifdef __cplusplus
}
#endif

#endif /* CONTROLLER_ENCODER_H */
