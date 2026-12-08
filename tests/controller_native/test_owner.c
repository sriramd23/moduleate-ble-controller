#include "controller_owner.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
#define L CONTROLLER_REPORT_BUTTON_LEFT
#define R CONTROLLER_REPORT_BUTTON_RIGHT
#define M CONTROLLER_REPORT_BUTTON_MIDDLE
/* Synthetic traces only. Readiness and completion results are injected by
 * the test; there is no transport and no BLE or host evidence here. */
static controller_owner o;
static controller_report rep;
static uint32_t tok;

static uint32_t prepare_ok(unsigned buttons, int x, int y, int wheel)
{
    rep.buttons = 0xFF; rep.x = 99; rep.wheel = 99; tok = 12345u;
    CHECK(controller_owner_prepare(&o, &rep, &tok) == CONTROLLER_OWNER_OK);
    CHECK(tok != 0);
    CHECK((unsigned)rep.buttons == buttons && rep.x == x && rep.y == y && rep.wheel == wheel);
    CHECK(controller_report_validate(&rep) == CONTROLLER_REPORT_OK);
    return tok;
}

static void send(unsigned buttons, int x, int y, int wheel)
{
    uint32_t t = prepare_ok(buttons, x, y, wheel);
    CHECK(controller_owner_complete(&o, t, true) == CONTROLLER_OWNER_OK);
}

static void expect_prepare(controller_owner_status want)
{
    rep.buttons = 0xFF; rep.x = 99; tok = 12345u;
    CHECK(controller_owner_prepare(&o, &rep, &tok) == want);
    CHECK(rep.buttons == 0 && rep.x == 0 && rep.y == 0 && rep.wheel == 0 && tok == 0);
}

static void neutral_and_rearm(void)
{
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    CHECK(controller_owner_rearm(&o) == CONTROLLER_OWNER_REARM_REJECTED);
    {
        uint32_t t = prepare_ok(0, 0, 0, 0);
        CHECK(o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_IN_FLIGHT);
        CHECK(controller_owner_rearm(&o) == CONTROLLER_OWNER_REARM_REJECTED);
        CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_GATED);
        CHECK(controller_owner_complete(&o, t, true) == CONTROLLER_OWNER_OK);
    }
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_AWAITING_REARM);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_GATED);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_GATED);
    CHECK(controller_owner_post_motion(&o, 1, 1) == CONTROLLER_OWNER_GATED);
    expect_prepare(CONTROLLER_OWNER_NOTHING_TO_SEND);
    CHECK(controller_owner_rearm(&o) == CONTROLLER_OWNER_OK);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_ACTIVE);
    CHECK(controller_owner_rearm(&o) == CONTROLLER_OWNER_REARM_REJECTED);
}

static void activate(uint8_t capacity)
{
    CHECK(controller_owner_init(&o, capacity) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_set_link(&o, true) == CONTROLLER_OWNER_OK);
    neutral_and_rearm();
}

static void init_and_disconnected(void)
{
    CHECK(controller_owner_init(&o, 0) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_set_link(&o, true) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_init(&o, CONTROLLER_OWNER_QUEUE_MAX + 1) ==
          CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_init(NULL, 4) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_init(&o, CONTROLLER_OWNER_QUEUE_MAX) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_init(&o, 4) == CONTROLLER_OWNER_OK);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_DISCONNECTED);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_NOT_CONNECTED);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_NOT_CONNECTED);
    CHECK(controller_owner_post_motion(&o, 1, 0) == CONTROLLER_OWNER_NOT_CONNECTED);
    CHECK(controller_owner_rearm(&o) == CONTROLLER_OWNER_NOT_CONNECTED);
    expect_prepare(CONTROLLER_OWNER_NOT_CONNECTED);
    CHECK(controller_owner_complete(&o, 1u, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(controller_owner_set_link(&o, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_set_link(&o, true) == CONTROLLER_OWNER_OK); /* idempotent */
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_GATED);
    neutral_and_rearm();
}

static void release_ordering(void)
{
    activate(8);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, L, false) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, R, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, M, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, R, false) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, M, false) == CONTROLLER_OWNER_OK);
    /* One event per report: a quick click is never merged away. */
    send(L, 0, 0, 0);
    send(0, 0, 0, 0);
    send(R, 0, 0, 0);
    send(R, 0, 0, 1);
    send(R | M, 0, 0, 0);
    send(M, 0, 0, 0);
    send(0, 0, 0, 0);
    expect_prepare(CONTROLLER_OWNER_NOTHING_TO_SEND);
    /* P5: levels must change; invalid button values rejected. */
    CHECK(controller_owner_push_button(&o, L, false) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_push_button(&o, 0, true) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_push_button(&o, L | R, true) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_push_button(&o, 0x08, true) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_push_wheel(&o, 0) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_push_wheel(&o, -128) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_post_motion(&o, -32768, 0) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(controller_owner_post_motion(&o, 0, -32768) == CONTROLLER_OWNER_INVALID_EVENT);
    CHECK(o.count == 1);
    send(L, 0, 0, 0);
}

static void queue_wrap_and_full(void)
{
    int lap;
    activate(3);
    for (lap = 0; lap < 7; ++lap) { /* head walks round the ring */
        CHECK(controller_owner_push_button(&o, R, true) == CONTROLLER_OWNER_OK);
        CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_OK);
        CHECK(controller_owner_push_button(&o, R, false) == CONTROLLER_OWNER_OK);
        CHECK(o.count == 3);
        send(R, 0, 0, 0);
        send(R, 0, 0, -1);
        send(0, 0, 0, 0);
        CHECK(o.head == (uint8_t)(((lap + 1) * 3) % 3) && o.count == 0);
    }
    /* Offset the head so the full ring wraps, then overflow. */
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    send(0, 0, 0, 1);
    CHECK(o.head == 1);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_OK);
    send(L, 0, 0, 0); /* L acknowledged pressed */
    CHECK(controller_owner_push_button(&o, L, false) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, M, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(o.count == 3 && o.head == 2);
    CHECK(controller_owner_post_motion(&o, 4, -4) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, R, true) == CONTROLLER_OWNER_QUEUE_OVERFLOW);
    CHECK(o.overflow_count == 1 && o.count == 0 && o.motion_pending == 0);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_GATED);
    /* Neutral releases L (the discarded release is subsumed), then rearm;
     * neither the backlog nor the old motion is replayed. */
    neutral_and_rearm();
    expect_prepare(CONTROLLER_OWNER_NOTHING_TO_SEND);
    CHECK(controller_owner_push_button(&o, L, false) == CONTROLLER_OWNER_INVALID_EVENT);
}

static void coalescing(void)
{
    int i;
    activate(4);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(o.count == 1);
    CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_OK); /* never netted */
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_OK); /* not across button */
    CHECK(o.count == 4);
    send(0, 0, 0, 3);
    send(0, 0, 0, -1);
    send(L, 0, 0, 0);
    send(L, 0, 0, -1);
    /* Limit: 127 merges, the next step opens a new entry; total preserved. */
    for (i = 0; i < 128; ++i) CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(o.count == 2);
    send(L, 0, 0, 127);
    send(L, 0, 0, 1);
    CHECK(controller_owner_push_wheel(&o, 100) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, 28) == CONTROLLER_OWNER_OK); /* 128 > 127 */
    CHECK(o.count == 2);
    send(L, 0, 0, 100);
    send(L, 0, 0, 28);
    /* Never into the in-flight entry. */
    CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_OK);
    {
        uint32_t t = prepare_ok(L, 0, 0, -1);
        CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_OK);
        CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_OK);
        CHECK(o.count == 2);
        expect_prepare(CONTROLLER_OWNER_BUSY);
        CHECK(controller_owner_complete(&o, t, true) == CONTROLLER_OWNER_OK);
    }
    send(L, 0, 0, -2);
    /* Motion mailbox: latest wins, overwrites counted, zero empties. */
    CHECK(controller_owner_post_motion(&o, 5, 5) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_post_motion(&o, 7, -3) == CONTROLLER_OWNER_OK);
    CHECK(o.motion_overwrite_count == 1);
    send(L, 7, -3, 0);
    CHECK(controller_owner_post_motion(&o, 9, 9) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_post_motion(&o, 0, 0) == CONTROLLER_OWNER_OK);
    expect_prepare(CONTROLLER_OWNER_NOTHING_TO_SEND);
    CHECK(o.motion_overwrite_count == 1);
    /* Motion rides with the head event. */
    CHECK(controller_owner_push_button(&o, L, false) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_post_motion(&o, -32767, 32767) == CONTROLLER_OWNER_OK);
    send(0, -32767, 32767, 0);
}

static void failed_and_stale(void)
{
    uint32_t t1, t2, t3;
    activate(4);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_post_motion(&o, 3, 3) == CONTROLLER_OWNER_OK);
    t1 = prepare_ok(L, 3, 3, 0);
    CHECK(controller_owner_complete(&o, t1 + 1u, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(controller_owner_complete(&o, 0u, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(o.in_flight == CONTROLLER_OWNER_FLIGHT_ACTIVE && o.count == 2);
    CHECK(controller_owner_post_motion(&o, 6, 6) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_complete(&o, t1, false) == CONTROLLER_OWNER_SUBMIT_FAILED);
    CHECK(o.failed_submit_count == 1 && o.count == 0 && o.motion_pending == 0);
    CHECK(controller_owner_complete(&o, t1, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    /* Failed neutral retries neutral. */
    t2 = prepare_ok(0, 0, 0, 0);
    CHECK(controller_owner_complete(&o, t2, false) == CONTROLLER_OWNER_SUBMIT_FAILED);
    CHECK(o.failed_submit_count == 2 && o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    neutral_and_rearm();
    expect_prepare(CONTROLLER_OWNER_NOTHING_TO_SEND); /* old motion never replayed */

    /* Fault while in flight: completion of the abandoned token acks nothing. */
    CHECK(controller_owner_push_button(&o, R, true) == CONTROLLER_OWNER_OK);
    t1 = prepare_ok(R, 0, 0, 0);
    CHECK(controller_owner_fault(&o) == CONTROLLER_OWNER_OK);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED && o.abandoned == 1);
    expect_prepare(CONTROLLER_OWNER_BUSY); /* transport slot still occupied */
    CHECK(controller_owner_complete(&o, t1, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(o.acked_buttons == 0 && o.in_flight == CONTROLLER_OWNER_FLIGHT_NONE);
    t3 = prepare_ok(0, 0, 0, 0);
    CHECK(t3 != t1);
    CHECK(controller_owner_complete(&o, t1, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_IN_FLIGHT);
    /* Fault during the neutral itself: neutral again. */
    CHECK(controller_owner_fault(&o) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_complete(&o, t3, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    neutral_and_rearm();
}

static void token_exhaustion(void)
{
    uint32_t t;
    activate(2);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    o.token = UINT32_MAX - 1u;
    t = prepare_ok(0, 0, 0, 1);
    CHECK(t == UINT32_MAX);
    CHECK(controller_owner_complete(&o, t, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    controller_report report;
    CHECK(controller_owner_prepare(&o, &report, &t) == CONTROLLER_OWNER_TOKEN_EXHAUSTED);
    CHECK(t == 0 && report.buttons == 0 && report.x == 0 && report.y == 0 && report.wheel == 0);
    CHECK(o.count == 0 && o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    CHECK(controller_owner_complete(&o, UINT32_MAX, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(controller_owner_complete(&o, 1u, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(controller_owner_set_link(&o, false) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_set_link(&o, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_prepare(&o, &report, &t) == CONTROLLER_OWNER_TOKEN_EXHAUSTED);
}

static void reconnect(void)
{
    uint32_t t;
    activate(4);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_OK);
    send(L, 0, 0, 0);
    CHECK(controller_owner_push_button(&o, R, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_post_motion(&o, 10, 0) == CONTROLLER_OWNER_OK);
    t = prepare_ok(L | R, 10, 0, 0);
    CHECK(controller_owner_set_link(&o, false) == CONTROLLER_OWNER_OK);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_DISCONNECTED && o.count == 0 &&
          o.motion_pending == 0 && o.in_flight == CONTROLLER_OWNER_FLIGHT_NONE &&
          o.acked_buttons == 0);
    CHECK(controller_owner_complete(&o, t, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(controller_owner_fault(&o) == CONTROLLER_OWNER_OK);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_DISCONNECTED);
    CHECK(controller_owner_set_link(&o, true) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_complete(&o, t, true) == CONTROLLER_OWNER_STALE_COMPLETION);
    CHECK(controller_owner_push_button(&o, R, false) == CONTROLLER_OWNER_GATED);
    neutral_and_rearm(); /* reconnect starts neutral; rearm after its ack */
    expect_prepare(CONTROLLER_OWNER_NOTHING_TO_SEND);
    CHECK(controller_owner_push_button(&o, R, true) == CONTROLLER_OWNER_OK);
    send(R, 0, 0, 0);
}

static void counters_saturate(void)
{
    uint32_t t;
    activate(1);
    o.overflow_count = UINT32_MAX - 1u;
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, L, true) == CONTROLLER_OWNER_QUEUE_OVERFLOW);
    CHECK(o.overflow_count == UINT32_MAX);
    neutral_and_rearm();
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_wheel(&o, -1) == CONTROLLER_OWNER_QUEUE_OVERFLOW);
    CHECK(o.overflow_count == UINT32_MAX);
    neutral_and_rearm();
    o.motion_overwrite_count = UINT32_MAX;
    CHECK(controller_owner_post_motion(&o, 1, 0) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_post_motion(&o, 2, 0) == CONTROLLER_OWNER_OK);
    CHECK(o.motion_overwrite_count == UINT32_MAX);
    o.failed_submit_count = UINT32_MAX;
    t = prepare_ok(0, 2, 0, 0);
    CHECK(controller_owner_complete(&o, t, false) == CONTROLLER_OWNER_SUBMIT_FAILED);
    CHECK(o.failed_submit_count == UINT32_MAX);
}

static void corrupt_state(void)
{
    controller_owner saved;
    activate(4);
    saved = o;
    o.phase = 0; expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_push_wheel(&o, 1) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.count = 5; expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.head = 4; expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.acked_buttons = 0x08; expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.motion_pending = 1; expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.in_flight = 3; expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.count = 1; o.queue[0].kind = 0; expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.count = 1; o.queue[0].kind = CONTROLLER_OWNER_EVENT_WHEEL; o.queue[0].value = 0;
    expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved; o.phase = CONTROLLER_OWNER_PHASE_NEUTRAL_IN_FLIGHT;
    expect_prepare(CONTROLLER_OWNER_INVALID_ARGUMENT);
    o = saved;
    CHECK(controller_owner_prepare(NULL, &rep, &tok) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_prepare(&o, NULL, &tok) == CONTROLLER_OWNER_INVALID_ARGUMENT && tok == 0);
    CHECK(controller_owner_prepare(&o, &rep, NULL) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_complete(NULL, 1u, true) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_set_link(NULL, true) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_fault(NULL) == CONTROLLER_OWNER_INVALID_ARGUMENT);
    CHECK(controller_owner_rearm(NULL) == CONTROLLER_OWNER_INVALID_ARGUMENT);
}

int main(void)
{
    init_and_disconnected();
    release_ordering();
    queue_wrap_and_full();
    coalescing();
    failed_and_stale();
    token_exhaustion();
    reconnect();
    counters_saturate();
    corrupt_state();
    printf("controller_owner native tests passed (synthetic; no transport/BLE evidence)\n");
    return 0;
}
