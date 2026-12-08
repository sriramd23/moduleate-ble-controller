/*
 * t06_chan_select.h - pre-bus admission for the T06 next-session candidate
 * that performs ONE single-ended conversion on a human-selected AIN0..AIN3.
 *
 * Pure logic: no SDK, no HAL, no clock, no bus.  The target main calls
 * t06_chan_admit() BEFORE any I2C power/mux/init, so every refusal (including
 * an invalid channel selector) happens with no bus operation.
 *
 * Selector semantics (design choice batch15, root-accepted design):
 *   - the debugger selector is a uint32_t whose reset value is
 *     T06_CHAN_SELECTOR_INVALID, never 0, so AIN0 is never selected by default;
 *   - only the exact values 0,1,2,3 are admitted; 4, 256, UINT32_MAX and any
 *     other value refuse (no truncation, no modulo, no clamping);
 *   - the value is read ONCE at trigger time and snapshotted; later edits of
 *     the selector do not affect an admitted attempt.
 * Channel index -> MUX encoding is owned by the unchanged K4 core
 * (SBAS444E section 8.1.3, Figure 8-5 / Table 8-3: AINx/GND = 100b + x).
 */
#ifndef T06_CHAN_SELECT_H
#define T06_CHAN_SELECT_H

#include <stdbool.h>
#include <stdint.h>

#include "ads1115.h"
#include "t06_diag.h"

/* Same physical-review gate value as the first-test candidate. */
#define T06_CHAN_GATE_MAGIC 0x54303647u /* "T06G" */

/* Reset value of the selector: deliberately outside 0..3. */
#define T06_CHAN_SELECTOR_INVALID 0xFFFFFFFFu

/* Refusal reasons, OR-ed; all are evaluated.  0 means admitted. */
#define T06_CHAN_REFUSE_GATE    0x01u /* gate != T06_CHAN_GATE_MAGIC */
#define T06_CHAN_REFUSE_DISCARD 0x02u /* discard request already set */
#define T06_CHAN_REFUSE_CLOCK   0x04u /* clock backend not supported */
#define T06_CHAN_REFUSE_CHANNEL 0x08u /* selector not exactly 0..3 */
#define T06_CHAN_REFUSE_CONFIG  0x10u /* proposed profile unusable/NULL */

typedef struct {
    uint32_t selector_snapshot; /* raw selector value read once */
    uint32_t selected_channel;  /* 0..3 if channel valid, else INVALID */
    uint32_t refusal_mask;      /* T06_CHAN_REFUSE_* bits, 0 = admitted */
} t06_chan_admission_t;

/* True only for selector 0,1,2 or 3; writes *ch only then. */
bool t06_chan_selector_valid(uint32_t selector, ads1115_channel_t *ch);

/* Evaluate every pre-bus precondition.  On admission (returns true) fills
 * *cfg with the first-test proposed profile, sets the selected channel and
 * hw_config_reviewed=true (the runtime gate was a deliberate human action,
 * not proof of electrical review).  On refusal *cfg is left untouched.
 * *res is always filled when non-NULL. */
bool t06_chan_admit(uint32_t gate, uint32_t discard, bool clock_supported,
                    uint32_t selector, t06_diag_cfg_t *cfg,
                    t06_chan_admission_t *res);

#endif /* T06_CHAN_SELECT_H */
