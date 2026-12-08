/*
 * controller_button.h - T13C single-button debounce primitive.
 *
 * Scope: docs/dispatch-T13C-buttons-2026-10-13.md (T13/R10 subset; K7/K8;
 * controller plan rev 2 sections 3/4). Pure C17: no GPIO, clock, BLE, queue,
 * HID, persistence, allocation or multi-button ordering. Instantiate one
 * state per logical input (left/right/middle/movement-enable).
 *
 * No physical debounce value is built in. The controller plan's 5-10 ms is a
 * starting point to be measured, not a default. Every timing parameter is an
 * explicit caller configuration; test values are synthetic.
 *
 * Contract summary (full text in README.md, "T13C"):
 *  - Reset before first use, after any configuration change and after any
 *    sampling discontinuity. The core cannot detect a configuration change.
 *  - Arguments must be distinct, non-overlapping objects; one owner per state.
 *  - Non-OK, non-waiting statuses clear state and neutralize output with no
 *    synthetic edge. The consumer must itself release/neutralize downstream.
 *  - Release commits on a sample at/after release_ms from its first observed
 *    candidate; sampling cadence and bounce add latency. Movement enable must use
 *    controller_button_movement_enable() (or the same predicate) so a raw
 *    release or invalid sample stops movement immediately.
 */
#ifndef CONTROLLER_BUTTON_H
#define CONTROLLER_BUTTON_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All three fields must be nonzero; there are no defaults. */
typedef struct {
    uint32_t press_ms;       /* continuous pressed time to commit a press   */
    uint32_t release_ms;     /* continuous released time to commit release
                                and to arm after reset/fault/disable        */
    uint32_t maximum_gap_ms; /* elapsed_ms greater than this is a fault     */
} controller_button_config;

/*
 * Canonical state. Treat as opaque; only controller_button_reset and
 * controller_button_update write it. Fields are fixed-width integers so that
 * any byte pattern can be validated without reading an invalid bool.
 *
 * Invariants checked before every use (violation => INVALID_ARGUMENT):
 *  - phase is one of the CONTROLLER_BUTTON_PHASE_* values (zero is invalid,
 *    so a zero-filled state is rejected, not silently used). Uninitialized
 *    storage must never be passed; validation cannot make that safe.
 *  - candidate is 0 or 1.
 *  - candidate == 0 implies candidate_ms == 0.
 *  - candidate_ms < threshold of the phase: release_ms for UNARMED and
 *    ARMED_PRESSED, press_ms for ARMED_RELEASED (reaching it commits, so a
 *    stored value never equals it).
 */
/* Plain int constants: compared with a uint8_t field promoted to int. */
#define CONTROLLER_BUTTON_PHASE_UNARMED        1 /* waiting for release_ms of
                                                    released input            */
#define CONTROLLER_BUTTON_PHASE_ARMED_RELEASED 2 /* stable released           */
#define CONTROLLER_BUTTON_PHASE_ARMED_PRESSED  3 /* stable pressed            */

typedef struct {
    uint8_t phase;         /* CONTROLLER_BUTTON_PHASE_*                      */
    uint8_t candidate;     /* 1: a sample at the opposite (UNARMED: released)
                              level has been observed and is accumulating    */
    uint32_t candidate_ms; /* accumulated time of that candidate, < threshold */
} controller_button_state;

typedef enum {
    CONTROLLER_BUTTON_OK = 0,
    CONTROLLER_BUTTON_WAITING_TO_ARM = 1,   /* healthy, not yet armed        */
    CONTROLLER_BUTTON_INVALID_ARGUMENT = 2, /* NULL, config or state invalid */
    CONTROLLER_BUTTON_DISABLED = 3,         /* enabled == false              */
    CONTROLLER_BUTTON_INPUT_INVALID = 4,    /* input_valid == false          */
    CONTROLLER_BUTTON_TIMING_FAULT = 5      /* elapsed_ms > maximum_gap_ms   */
} controller_button_status;

typedef struct {
    bool pressed;       /* stable debounced level (false unless armed)       */
    bool armed;         /* release_ms of released input observed since reset */
    bool pressed_edge;  /* this call committed released -> pressed           */
    bool released_edge; /* this call committed pressed -> released           */
} controller_button_output;

/* Writes the canonical UNARMED state. NULL is a safe no-op. */
void controller_button_reset(controller_button_state *state);

/*
 * One sample. pressed is the LOGICAL level (adapter owns polarity);
 * elapsed_ms is the caller's monotonic time since the previous sample of
 * this instance (the core reads no clock and cannot detect reuse or wrap).
 *
 * Precedence: INVALID_ARGUMENT, DISABLED, INPUT_INVALID, TIMING_FAULT.
 * Each of these resets *state (if non-NULL) and writes neutral *output (if
 * non-NULL), even when another argument is NULL. Otherwise returns OK when
 * armed after this sample, else WAITING_TO_ARM (output then all false).
 * elapsed_ms == maximum_gap_ms is accepted.
 */
controller_button_status controller_button_update(
    const controller_button_config *config, controller_button_state *state,
    bool pressed, bool input_valid, bool enabled, uint32_t elapsed_ms,
    controller_button_output *output);

/*
 * Movement-enable predicate: true only for status OK, armed, debounced
 * pressed AND the current raw sample valid and pressed. Pass the same
 * raw_pressed/input_valid given to the update that produced status/output.
 * Debounce therefore never delays stopping movement. NULL output => false.
 */
bool controller_button_movement_enable(controller_button_status status,
                                       const controller_button_output *output,
                                       bool raw_pressed, bool input_valid);

#ifdef __cplusplus
}
#endif

#endif /* CONTROLLER_BUTTON_H */
