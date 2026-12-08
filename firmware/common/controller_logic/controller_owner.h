/*
 * controller_owner.h - portable report-owner preparation (offline stage 4).
 *
 * Scope: docs/dispatch-controller-offline-2026-10-13.md item 4 (K7; T14
 * preparation; controller plan rev 2 section 3). Pure C17, no allocation,
 * RTOS, clock, SDK or transport. Not thread-safe: exactly one owner task
 * calls every function. Readiness is a caller input; nothing here is a BLE
 * claim and there is no successful transport stub.
 *
 * POLICIES (design choices, documented in README "Report owner"):
 *  P1 Discrete queue: ring of controller_owner_event, capacity 1..16 chosen
 *     at init. Button edges and wheel steps share one queue in arrival order.
 *  P2 Motion mailbox: one latest (x, y). A new nonzero post overwrites an
 *     unsent one (counted in motion_overwrite_count, never summed or
 *     replayed). Posting (0, 0) empties the mailbox.
 *  P3 One discrete event per report, so a press and its release are never
 *     merged into one report. Each report carries the acknowledged button
 *     mask with at most the head button event applied, or the head wheel
 *     count, plus the mailbox motion (taken at prepare).
 *  P4 Wheel coalescing: a wheel push merges into the queue tail only if the
 *     tail is a wheel entry of the same sign, is not in flight, and the sum
 *     stays within +-127. Opposite signs are never netted; no merge crosses
 *     a button event. Button events are never coalesced.
 *  P5 Button events must change the queued level (press of a released
 *     button or release of a pressed one); otherwise INVALID_EVENT.
 *  P6 Overflow (push with the queue full after P4): saturating
 *     overflow_count++, queue and mailbox cleared, NEUTRAL_REQUIRED. The
 *     all-released neutral report subsumes any discarded release.
 *  P7 Fault (caller-reported), failed submission, and overflow clear queue
 *     and mailbox and require neutral; disconnect clears everything and
 *     drops any in-flight submission. Reconnect starts NEUTRAL_REQUIRED.
 *  P8 Rearm: input is accepted only in ACTIVE, entered solely by
 *     controller_owner_rearm() after a neutral report was acknowledged.
 *  P9 Two-phase submission: prepare returns a nonzero token; complete must
 *     present it. Only one submission is in flight. A fault while in flight
 *     marks it abandoned: its completion only frees the slot and returns
 *     STALE_COMPLETION; it never acknowledges newer state. Tokens are a
 *     uint32 sequence starting at 1. Exhaustion fails closed without reuse.
 *     Reinitialization requires a stopped/drained transport callback domain;
 *     otherwise an old completion could collide with a new instance's token.
 */
#ifndef CONTROLLER_OWNER_H
#define CONTROLLER_OWNER_H

#include <stdbool.h>
#include <stdint.h>
#include "controller_report.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CONTROLLER_OWNER_QUEUE_MAX 16u

#define CONTROLLER_OWNER_EVENT_BUTTON 1
#define CONTROLLER_OWNER_EVENT_WHEEL  2

typedef struct {
    uint8_t kind;   /* CONTROLLER_OWNER_EVENT_*                         */
    uint8_t button; /* BUTTON: one CONTROLLER_REPORT_BUTTON_* bit, else 0 */
    int8_t value;   /* BUTTON: 1 press / 0 release; WHEEL: +-1..127      */
} controller_owner_event;

/* Zero is not a phase, so zero-filled memory is rejected. */
#define CONTROLLER_OWNER_PHASE_DISCONNECTED      1
#define CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED  2
#define CONTROLLER_OWNER_PHASE_NEUTRAL_IN_FLIGHT 3
#define CONTROLLER_OWNER_PHASE_AWAITING_REARM    4
#define CONTROLLER_OWNER_PHASE_ACTIVE            5

#define CONTROLLER_OWNER_FLIGHT_NONE    0
#define CONTROLLER_OWNER_FLIGHT_NEUTRAL 1
#define CONTROLLER_OWNER_FLIGHT_ACTIVE  2

/* Treat as opaque; only these functions write it (tests may inspect). */
typedef struct {
    uint8_t phase, capacity, head, count;
    uint8_t acked_buttons;   /* mask acknowledged by the last OK report    */
    uint8_t queued_buttons;  /* acked mask with all queued edges applied   */
    uint8_t motion_pending;  /* 0/1 */
    int16_t motion_x, motion_y;
    uint8_t in_flight;       /* CONTROLLER_OWNER_FLIGHT_*                  */
    uint8_t abandoned;       /* 0/1; in-flight submission must not ack     */
    uint8_t flight_has_event;/* 0/1; in-flight report consumed queue head  */
    uint8_t flight_buttons;  /* button mask of the in-flight report        */
    uint32_t token;          /* last issued token; 0 before the first      */
    uint32_t overflow_count, failed_submit_count, motion_overwrite_count;
    controller_owner_event queue[CONTROLLER_OWNER_QUEUE_MAX];
} controller_owner;

typedef enum {
    CONTROLLER_OWNER_OK = 0,
    CONTROLLER_OWNER_INVALID_ARGUMENT = 1, /* NULL, capacity, corrupt owner  */
    CONTROLLER_OWNER_NOT_CONNECTED = 2,
    CONTROLLER_OWNER_GATED = 3,            /* connected but not ACTIVE       */
    CONTROLLER_OWNER_INVALID_EVENT = 4,    /* P5, wheel 0/-128, motion range */
    CONTROLLER_OWNER_QUEUE_OVERFLOW = 5,   /* P6 applied                     */
    CONTROLLER_OWNER_BUSY = 6,             /* a submission is in flight      */
    CONTROLLER_OWNER_NOTHING_TO_SEND = 7,
    CONTROLLER_OWNER_STALE_COMPLETION = 8, /* no state acknowledged          */
    CONTROLLER_OWNER_SUBMIT_FAILED = 9,    /* P7 applied                     */
    CONTROLLER_OWNER_REARM_REJECTED = 10,   /* not AWAITING_REARM            */
    CONTROLLER_OWNER_TOKEN_EXHAUSTED = 11  /* no further submissions       */
} controller_owner_status;

/* capacity 1..CONTROLLER_OWNER_QUEUE_MAX; starts DISCONNECTED, counters 0. */
controller_owner_status controller_owner_init(controller_owner *owner, uint8_t capacity);

/* Caller-derived readiness (future: SDK events). false = disconnect (P7);
 * true while DISCONNECTED enters NEUTRAL_REQUIRED; otherwise no change. */
controller_owner_status controller_owner_set_link(controller_owner *owner, bool ready);

/* Input fault, reset or disable reported by the caller (P7). */
controller_owner_status controller_owner_fault(controller_owner *owner);

/* button: exactly one CONTROLLER_REPORT_BUTTON_* bit. */
controller_owner_status controller_owner_push_button(controller_owner *owner, uint8_t button,
                                                     bool pressed);
/* steps: nonzero, -127..127 (e.g. controller_encoder_output.steps). */
controller_owner_status controller_owner_push_wheel(controller_owner *owner, int8_t steps);
/* x, y: -32767..32767 (e.g. controller_motion_output). */
controller_owner_status controller_owner_post_motion(controller_owner *owner, int16_t x,
                                                     int16_t y);

/* OK only with a report to submit and a nonzero *token. Any other status
 * writes a zero report and token 0 (when non-NULL); do not submit them. */
controller_owner_status controller_owner_prepare(controller_owner *owner,
                                                 controller_report *report, uint32_t *token);

/* success is the transport's actual result for that token's submission. */
controller_owner_status controller_owner_complete(controller_owner *owner, uint32_t token,
                                                  bool success);

/* Explicit intentional rearm after an acknowledged neutral report. */
controller_owner_status controller_owner_rearm(controller_owner *owner);

#ifdef __cplusplus
}
#endif

#endif /* CONTROLLER_OWNER_H */
