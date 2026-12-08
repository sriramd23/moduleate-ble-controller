/*
 * test_button.c - native synthetic tests for the T13C button debounce core.
 *
 * Evidence origin: native_test. Every timing value here is a named synthetic
 * fixture, not a measured bounce time or physical debounce parameter. A pass
 * is a software result only; it says nothing about GPIO, switches or HID.
 *
 * Two independent expectation sources:
 *  1. Literal per-sample traces (status, stable level, armed, both edges).
 *  2. A reference model over an absolute uint64 timeline that tracks the
 *     start time of the current run of identical samples. It has no phase
 *     enum, candidate flag or accumulator, so it does not mirror the
 *     production representation; it is compared on deterministic pseudo-
 *     random traces.
 */
#include "controller_button.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned g_checks;
static unsigned g_failures;

static void check_impl(bool ok, const char *what, const char *ctx,
                       unsigned at, int line)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        if (g_failures <= 50u) {
            printf("FAIL line %d: %s [%s #%u]\n", line, what, ctx, at);
        }
    }
}

#define CHECK(c) check_impl((c), #c, "", 0u, __LINE__)
#define CHECK_AT(c, ctx, at) check_impl((c), #c, (ctx), (at), __LINE__)

#define S_OK CONTROLLER_BUTTON_OK
#define S_WAIT CONTROLLER_BUTTON_WAITING_TO_ARM
#define S_INVARG CONTROLLER_BUTTON_INVALID_ARGUMENT
#define S_DIS CONTROLLER_BUTTON_DISABLED
#define S_INV CONTROLLER_BUTTON_INPUT_INVALID
#define S_TF CONTROLLER_BUTTON_TIMING_FAULT

/* Synthetic fixture: press 10, release 20 (asymmetric), maximum gap 50. */
static const controller_button_config SYN = {10u, 20u, 50u};

/* ------------------------------------------------------------------------ */
/* Literal traces                                                           */

typedef struct {
    bool in_pressed;
    bool in_valid;
    bool in_enabled;
    uint32_t elapsed_ms;
    controller_button_status status;
    bool pressed;
    bool armed;
    bool pressed_edge;
    bool released_edge;
} row;

/* Samples: raw pressed / released, valid and enabled. */
#define SP(ms) true, true, true, (ms)
#define SR(ms) false, true, true, (ms)
/* Disabled / invalid samples carry UINT32_MAX elapsed to show they take
 * precedence over a timing fault. */
#define SP_DISABLED true, true, false, UINT32_MAX
#define SR_DISABLED false, true, false, UINT32_MAX
#define SP_INVALID true, false, true, UINT32_MAX
#define SR_INVALID false, false, true, UINT32_MAX

/* Expected outputs: status, pressed, armed, pressed_edge, released_edge. */
#define WAIT S_WAIT, false, false, false, false
#define UP S_OK, false, true, false, false
#define DOWN S_OK, true, true, false, false
#define PRESS_EDGE S_OK, true, true, true, false
#define RELEASE_EDGE S_OK, false, true, false, true
#define NEUTRAL(st) (st), false, false, false, false

static bool output_neutral(const controller_button_output *o)
{
    return !o->pressed && !o->armed && !o->pressed_edge && !o->released_edge;
}

static bool state_is_reset(const controller_button_state *s)
{
    controller_button_state r;
    controller_button_reset(&r);
    return s->phase == r.phase && s->candidate == r.candidate &&
           s->candidate_ms == r.candidate_ms;
}

static void fill_output(controller_button_output *o)
{
    o->pressed = true;
    o->armed = true;
    o->pressed_edge = true;
    o->released_edge = true;
}

static void apply_rows(const char *name, const controller_button_config *cfg,
                       controller_button_state *st, const row *rows, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        const row *r = &rows[i];
        controller_button_output o;
        fill_output(&o);
        controller_button_status s = controller_button_update(
            cfg, st, r->in_pressed, r->in_valid, r->in_enabled, r->elapsed_ms, &o);
        unsigned at = (unsigned)i;
        CHECK_AT(s == r->status, name, at);
        CHECK_AT(o.pressed == r->pressed, name, at);
        CHECK_AT(o.armed == r->armed, name, at);
        CHECK_AT(o.pressed_edge == r->pressed_edge, name, at);
        CHECK_AT(o.released_edge == r->released_edge, name, at);
        if (s != S_OK && s != S_WAIT) {
            CHECK_AT(state_is_reset(st), name, at);
        }
    }
}

static void run_trace(const char *name, const controller_button_config *cfg,
                      const row *rows, size_t n)
{
    controller_button_state st;
    controller_button_reset(&st);
    apply_rows(name, cfg, &st, rows, n);
}

#define RUN(name, cfg, rows) run_trace((name), (cfg), (rows), sizeof(rows) / sizeof((rows)[0]))

static void test_startup_released_cycle(void)
{
    static const row rows[] = {
        {SR(5), WAIT},          /* first observation: 5 not counted      */
        {SR(10), WAIT},         /* 10                                    */
        {SR(9), WAIT},          /* 19: just before release threshold     */
        {SR(1), UP},            /* 20 == release_ms: arms, NO edge       */
        {SR(30), UP},           /* held released: nothing repeats        */
        {SP(40), UP},           /* first press sample: 40 not counted    */
        {SP(9), UP},            /* 9                                     */
        {SP(1), PRESS_EDGE},    /* 10 == press_ms                        */
        {SP(50), DOWN},         /* held, gap equality allowed, no repeat */
        {SP(50), DOWN},
        {SR(7), DOWN},          /* release candidate; stable still down  */
        {SR(19), DOWN},         /* 19: bounded release latency           */
        {SR(1), RELEASE_EDGE},  /* 20 == release_ms                      */
        {SR(0), UP},
        {SR(50), UP},
    };
    RUN("startup_released_cycle", &SYN, rows);
}

static void test_threshold_overshoot(void)
{
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(25), UP},           /* 25 > 20: saturates and arms           */
        {SP(0), UP},
        {SP(9), UP},            /* 9 < 10                                */
        {SP(5), PRESS_EDGE},    /* 14 > 10                               */
        {SR(0), DOWN},
        {SR(19), DOWN},
        {SR(50), RELEASE_EDGE}, /* 69 > 20                               */
    };
    RUN("threshold_overshoot", &SYN, rows);
}

static void test_press_release_asymmetry(void)
{
    /* Same 10 ms of continuous level commits a press but not a release. */
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(10), PRESS_EDGE},   /* press_ms = 10                         */
        {SR(0), DOWN},
        {SR(10), DOWN},         /* 10 < release_ms = 20                  */
        {SR(9), DOWN},
        {SR(1), RELEASE_EDGE},
    };
    RUN("press_release_asymmetry", &SYN, rows);

    /* Mirror-image configuration: release faster than press. */
    static const controller_button_config fast_release = {20u, 10u, 50u};
    static const row rows2[] = {
        {SR(0), WAIT},
        {SR(10), UP},           /* arming uses release_ms = 10           */
        {SP(0), UP},
        {SP(10), UP},           /* 10 < press_ms = 20                    */
        {SP(10), PRESS_EDGE},
        {SR(0), DOWN},
        {SR(10), RELEASE_EDGE},
    };
    RUN("press_release_asymmetry_mirror", &fast_release, rows2);
}

static void test_startup_held(void)
{
    static const row rows[] = {
        {SP(0), WAIT},          /* held at boot: must never press        */
        {SP(50), WAIT},
        {SP(50), WAIT},
        {SP(50), WAIT},
        {SP(10), WAIT},
        {SR(50), WAIT},         /* first released sample: not counted    */
        {SR(19), WAIT},
        {SP(1), WAIT},          /* bounce cancels arming progress        */
        {SR(1), WAIT},          /* restarts: first observation           */
        {SR(19), WAIT},
        {SR(1), UP},            /* arms; no release edge                 */
        {SP(0), UP},
        {SP(10), PRESS_EDGE},   /* only now an intentional press         */
    };
    RUN("startup_held", &SYN, rows);
}

static void test_zero_intervals(void)
{
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(0), WAIT},          /* zero elapsed: no progress             */
        {SR(0), WAIT},
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(0), UP},
        {SP(0), UP},
        {SP(0), UP},
        {SP(9), UP},
        {SP(0), UP},
        {SP(1), PRESS_EDGE},
        {SR(0), DOWN},
        {SR(0), DOWN},
        {SR(20), RELEASE_EDGE},
    };
    RUN("zero_intervals", &SYN, rows);
}

static void test_first_candidate_not_counted_alternating(void)
{
    /* If the elapsed of a first observation counted, every SP(50) would
     * press (50 >= 10) and every SR(50) would release (50 >= 20). */
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(50), UP}, {SR(50), UP}, {SP(50), UP}, {SR(50), UP},
        {SP(50), UP}, {SR(50), UP}, {SP(50), UP}, {SR(50), UP},
        {SP(10), UP},
        {SP(10), PRESS_EDGE},
        {SR(50), DOWN}, {SP(50), DOWN}, {SR(50), DOWN}, {SP(50), DOWN},
        {SR(50), DOWN}, {SP(50), DOWN},
        {SR(20), DOWN},
        {SR(20), RELEASE_EDGE},
    };
    RUN("first_candidate_not_counted_alternating", &SYN, rows);

    /* Alternating during arming never arms. */
    static const row arming[] = {
        {SR(50), WAIT}, {SP(50), WAIT}, {SR(50), WAIT}, {SP(50), WAIT},
        {SR(50), WAIT}, {SP(50), WAIT}, {SR(50), WAIT}, {SP(50), WAIT},
    };
    RUN("alternating_never_arms", &SYN, arming);
}

static void test_maximum_gap(void)
{
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(10), PRESS_EDGE},
        {SP(50), DOWN},             /* equality accepted                 */
        {SP(51), NEUTRAL(S_TF)},    /* over: neutral, NO released edge   */
        {SP(0), WAIT},              /* held through recovery: no press   */
        {SP(50), WAIT},
        {SR(0), WAIT},
        {SR(51), NEUTRAL(S_TF)},    /* fault during arming resets it     */
        {SR(0), WAIT},
        {SR(19), WAIT},
        {SR(1), UP},
        {SP(0), UP},
        {SP(10), PRESS_EDGE},
        {SR(0), DOWN},
        {SR(51), NEUTRAL(S_TF)},    /* fault during release debounce     */
        {SR(0), WAIT},
        {SR(20), UP},
    };
    RUN("maximum_gap", &SYN, rows);
}

static void test_bounce_cancellation(void)
{
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(9), UP},            /* 9                                     */
        {SR(0), UP},            /* bounce back to stable: cancel         */
        {SP(30), UP},           /* restart: first observation            */
        {SP(9), UP},            /* 9 again, old 9 not carried            */
        {SP(1), PRESS_EDGE},
        {SR(0), DOWN},
        {SR(19), DOWN},
        {SP(0), DOWN},          /* bounce cancels release candidate      */
        {SR(5), DOWN},          /* restart                               */
        {SR(19), DOWN},
        {SR(1), RELEASE_EDGE},
    };
    RUN("bounce_cancellation", &SYN, rows);
}

static void test_disable_while_pressed(void)
{
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(10), PRESS_EDGE},
        {SP_DISABLED, NEUTRAL(S_DIS)},  /* no synthetic release edge     */
        {SP(10), WAIT},                 /* held through recovery         */
        {SP(10), WAIT},
        {SP(50), WAIT},
        {SR_DISABLED, NEUTRAL(S_DIS)},
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(10), PRESS_EDGE},
    };
    RUN("disable_while_pressed", &SYN, rows);
}

static void test_invalid_input_while_pressed(void)
{
    static const row rows[] = {
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(10), PRESS_EDGE},
        {SP_INVALID, NEUTRAL(S_INV)},
        {SP(10), WAIT},
        {SP(10), WAIT},
        {SR(0), WAIT},
        {SR(20), UP},
        {SP(0), UP},
        {SP(10), PRESS_EDGE},
        {SR(0), DOWN},
        {SR(10), DOWN},
        {SR_INVALID, NEUTRAL(S_INV)},   /* during release debounce       */
        {SR(0), WAIT},
        {SR(20), UP},
    };
    RUN("invalid_input_while_pressed", &SYN, rows);
}

static void test_edge_order_log(void)
{
    /* Literal edge ordering over three press/release cycles with bounces. */
    static const row rows[] = {
        {SR(0), WAIT}, {SR(20), UP},
        {SP(0), UP}, {SR(0), UP}, {SP(0), UP}, {SP(10), PRESS_EDGE},
        {SP(50), DOWN}, {SR(0), DOWN}, {SP(0), DOWN}, {SR(0), DOWN},
        {SR(20), RELEASE_EDGE}, {SR(50), UP},
        {SP(0), UP}, {SP(10), PRESS_EDGE}, {SR(0), DOWN},
        {SR(20), RELEASE_EDGE},
        {SP(0), UP}, {SP(50), PRESS_EDGE}, {SP(50), DOWN},
    };
    RUN("edge_order_rows", &SYN, rows);

    controller_button_state st;
    controller_button_reset(&st);
    char log[32];
    size_t len = 0;
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        controller_button_output o;
        (void)controller_button_update(&SYN, &st, rows[i].in_pressed, true, true,
                                       rows[i].elapsed_ms, &o);
        if (o.pressed_edge && len < sizeof(log) - 1u) {
            log[len++] = 'P';
        }
        if (o.released_edge && len < sizeof(log) - 1u) {
            log[len++] = 'R';
        }
    }
    log[len] = '\0';
    CHECK(strcmp(log, "PRPRP") == 0);
}

static void test_independent_instances(void)
{
    controller_button_state a;
    controller_button_state b;
    controller_button_output oa;
    controller_button_output ob;
    controller_button_reset(&a);
    controller_button_reset(&b);

    /* a released at boot, b held at boot; interleaved samples. */
    CHECK(controller_button_update(&SYN, &a, false, true, true, 0u, &oa) == S_WAIT);
    CHECK(controller_button_update(&SYN, &b, true, true, true, 0u, &ob) == S_WAIT);
    CHECK(controller_button_update(&SYN, &a, false, true, true, 20u, &oa) == S_OK);
    CHECK(controller_button_update(&SYN, &b, true, true, true, 20u, &ob) == S_WAIT);
    CHECK(controller_button_update(&SYN, &a, true, true, true, 0u, &oa) == S_OK);
    CHECK(controller_button_update(&SYN, &b, true, true, true, 50u, &ob) == S_WAIT);
    CHECK(controller_button_update(&SYN, &a, true, true, true, 10u, &oa) == S_OK);
    CHECK(oa.pressed_edge && oa.pressed);
    CHECK(output_neutral(&ob));

    /* Fault on b leaves a untouched. */
    CHECK(controller_button_update(&SYN, &b, true, true, false, 0u, &ob) == S_DIS);
    CHECK(controller_button_update(&SYN, &a, true, true, true, 50u, &oa) == S_OK);
    CHECK(oa.pressed && !oa.pressed_edge);

    /* Fault on a leaves b's arming progress untouched. */
    CHECK(controller_button_update(&SYN, &b, false, true, true, 0u, &ob) == S_WAIT);
    CHECK(controller_button_update(&SYN, &b, false, true, true, 19u, &ob) == S_WAIT);
    CHECK(controller_button_update(&SYN, &a, true, false, true, 0u, &oa) == S_INV);
    CHECK(output_neutral(&oa));
    CHECK(controller_button_update(&SYN, &b, false, true, true, 1u, &ob) == S_OK);
    CHECK(ob.armed && !ob.pressed && !ob.released_edge);

    /* Different configurations per instance. */
    static const controller_button_config slow = {40u, 40u, 50u};
    controller_button_reset(&a);
    controller_button_reset(&b);
    (void)controller_button_update(&SYN, &a, false, true, true, 0u, &oa);
    (void)controller_button_update(&slow, &b, false, true, true, 0u, &ob);
    CHECK(controller_button_update(&SYN, &a, false, true, true, 30u, &oa) == S_OK);
    CHECK(controller_button_update(&slow, &b, false, true, true, 30u, &ob) == S_WAIT);
}

static void test_precedence(void)
{
    /* Every combination of disabled / invalid / over-gap from armed pressed. */
    for (unsigned mask = 0u; mask < 8u; ++mask) {
        const bool enabled = (mask & 1u) == 0u;
        const bool valid = (mask & 2u) == 0u;
        const uint32_t elapsed = (mask & 4u) != 0u ? 51u : 50u;
        controller_button_status expect = S_OK;
        if (!enabled) {
            expect = S_DIS;
        } else if (!valid) {
            expect = S_INV;
        } else if (elapsed > SYN.maximum_gap_ms) {
            expect = S_TF;
        }

        controller_button_state st;
        controller_button_output o;
        controller_button_reset(&st);
        (void)controller_button_update(&SYN, &st, false, true, true, 0u, &o);
        (void)controller_button_update(&SYN, &st, false, true, true, 20u, &o);
        (void)controller_button_update(&SYN, &st, true, true, true, 0u, &o);
        CHECK_AT(controller_button_update(&SYN, &st, true, true, true, 10u, &o) == S_OK,
                 "precedence_setup", mask);
        CHECK_AT(o.pressed, "precedence_setup", mask);

        fill_output(&o);
        controller_button_status s =
            controller_button_update(&SYN, &st, true, valid, enabled, elapsed, &o);
        CHECK_AT(s == expect, "precedence", mask);
        if (expect == S_OK) {
            CHECK_AT(o.pressed && o.armed && !o.pressed_edge && !o.released_edge,
                     "precedence", mask);
        } else {
            CHECK_AT(output_neutral(&o), "precedence", mask);
            CHECK_AT(state_is_reset(&st), "precedence", mask);
        }

        /* Invalid configuration outranks every gate. */
        static const controller_button_config bad = {0u, 20u, 50u};
        controller_button_reset(&st);
        fill_output(&o);
        CHECK_AT(controller_button_update(&bad, &st, true, valid, enabled, elapsed, &o) ==
                     S_INVARG, "precedence_bad_config", mask);
        CHECK_AT(output_neutral(&o), "precedence_bad_config", mask);
        CHECK_AT(state_is_reset(&st), "precedence_bad_config", mask);

        /* Invalid state outranks every gate. */
        st.phase = 0u;
        fill_output(&o);
        CHECK_AT(controller_button_update(&SYN, &st, true, valid, enabled, elapsed, &o) ==
                     S_INVARG, "precedence_bad_state", mask);
        CHECK_AT(output_neutral(&o), "precedence_bad_state", mask);
        CHECK_AT(state_is_reset(&st), "precedence_bad_state", mask);
    }
}

static void test_bad_config(void)
{
    static const controller_button_config bad[] = {
        {0u, 20u, 50u}, {10u, 0u, 50u}, {10u, 20u, 0u}, {0u, 0u, 0u},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        controller_button_state st;
        controller_button_output o;
        controller_button_reset(&st);
        (void)controller_button_update(&SYN, &st, false, true, true, 0u, &o);
        (void)controller_button_update(&SYN, &st, false, true, true, 10u, &o);
        fill_output(&o);
        CHECK_AT(controller_button_update(&bad[i], &st, false, true, true, 10u, &o) ==
                     S_INVARG, "bad_config", (unsigned)i);
        CHECK_AT(output_neutral(&o), "bad_config", (unsigned)i);
        CHECK_AT(state_is_reset(&st), "bad_config", (unsigned)i);
    }
}

static void test_bad_state(void)
{
    typedef struct {
        uint8_t phase;
        uint8_t candidate;
        uint32_t candidate_ms;
        bool valid;
    } state_case;
    static const state_case cases[] = {
        {0u, 0u, 0u, false},                    /* zero-filled state       */
        {4u, 0u, 0u, false},
        {0xFFu, 0u, 0u, false},
        {CONTROLLER_BUTTON_PHASE_UNARMED, 2u, 0u, false},
        {CONTROLLER_BUTTON_PHASE_ARMED_RELEASED, 0xFFu, 0u, false},
        {CONTROLLER_BUTTON_PHASE_ARMED_PRESSED, 0u, 5u, false}, /* ms w/o cand */
        {CONTROLLER_BUTTON_PHASE_UNARMED, 1u, 20u, false},      /* == release */
        {CONTROLLER_BUTTON_PHASE_ARMED_RELEASED, 1u, 10u, false}, /* == press */
        {CONTROLLER_BUTTON_PHASE_ARMED_RELEASED, 1u, 15u, false}, /* > press,
                                                                     < release */
        {CONTROLLER_BUTTON_PHASE_ARMED_PRESSED, 1u, 20u, false},  /* == release */
        {CONTROLLER_BUTTON_PHASE_ARMED_PRESSED, 1u, UINT32_MAX, false},
        /* Valid edge-of-range states. */
        {CONTROLLER_BUTTON_PHASE_UNARMED, 0u, 0u, true},
        {CONTROLLER_BUTTON_PHASE_UNARMED, 1u, 19u, true},
        {CONTROLLER_BUTTON_PHASE_ARMED_RELEASED, 1u, 0u, true},
        {CONTROLLER_BUTTON_PHASE_ARMED_RELEASED, 1u, 9u, true},
        {CONTROLLER_BUTTON_PHASE_ARMED_PRESSED, 1u, 15u, true},   /* > press OK */
        {CONTROLLER_BUTTON_PHASE_ARMED_PRESSED, 1u, 19u, true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        controller_button_state st;
        controller_button_output o;
        st.phase = cases[i].phase;
        st.candidate = cases[i].candidate;
        st.candidate_ms = cases[i].candidate_ms;
        fill_output(&o);
        /* elapsed 0 keeps a valid state's candidate time unchanged. */
        controller_button_status s = controller_button_update(
            &SYN, &st, cases[i].phase == CONTROLLER_BUTTON_PHASE_ARMED_RELEASED,
            true, true, 0u, &o);
        if (cases[i].valid) {
            CHECK_AT(s == S_OK || s == S_WAIT, "bad_state_valid", (unsigned)i);
        } else {
            CHECK_AT(s == S_INVARG, "bad_state", (unsigned)i);
            CHECK_AT(output_neutral(&o), "bad_state", (unsigned)i);
            CHECK_AT(state_is_reset(&st), "bad_state", (unsigned)i);
        }
    }

    /* Valid state one below threshold commits after 1 ms. */
    controller_button_state st;
    controller_button_output o;
    st.phase = CONTROLLER_BUTTON_PHASE_ARMED_RELEASED;
    st.candidate = 1u;
    st.candidate_ms = 9u;
    CHECK(controller_button_update(&SYN, &st, true, true, true, 1u, &o) == S_OK);
    CHECK(o.pressed_edge);

    /* Arbitrary non-reset bytes (simulating uninitialized memory content
     * that a caller forgot to reset) are rejected, not used. */
    memset(&st, 0xA5, sizeof(st));
    CHECK(controller_button_update(&SYN, &st, false, true, true, 0u, &o) == S_INVARG);
    CHECK(state_is_reset(&st));
    memset(&st, 0, sizeof(st));
    CHECK(controller_button_update(&SYN, &st, false, true, true, 0u, &o) == S_INVARG);
    CHECK(state_is_reset(&st));
}

static void test_config_change_needs_reset(void)
{
    /* Release candidate of 15 ms is valid under SYN (release 20) but not
     * under a config with release 10: a config swap without reset is
     * rejected here, and in general is not detectable. */
    static const controller_button_config shorter = {10u, 10u, 50u};
    controller_button_state st;
    controller_button_output o;
    controller_button_reset(&st);
    (void)controller_button_update(&SYN, &st, false, true, true, 0u, &o);
    (void)controller_button_update(&SYN, &st, false, true, true, 20u, &o);
    (void)controller_button_update(&SYN, &st, true, true, true, 0u, &o);
    (void)controller_button_update(&SYN, &st, true, true, true, 10u, &o);
    (void)controller_button_update(&SYN, &st, false, true, true, 0u, &o);
    CHECK(controller_button_update(&SYN, &st, false, true, true, 15u, &o) == S_OK);
    CHECK(o.pressed);
    CHECK(controller_button_update(&shorter, &st, false, true, true, 0u, &o) == S_INVARG);
    CHECK(output_neutral(&o));
    CHECK(state_is_reset(&st));
}

static void test_nulls(void)
{
    controller_button_state st;
    controller_button_output o;

    controller_button_reset(NULL); /* safe no-op */

    /* NULL config: nonnull state and output still cleared. */
    st.phase = CONTROLLER_BUTTON_PHASE_ARMED_PRESSED;
    st.candidate = 1u;
    st.candidate_ms = 3u;
    fill_output(&o);
    CHECK(controller_button_update(NULL, &st, true, true, true, 0u, &o) == S_INVARG);
    CHECK(state_is_reset(&st));
    CHECK(output_neutral(&o));

    /* NULL state: output cleared. */
    fill_output(&o);
    CHECK(controller_button_update(&SYN, NULL, true, true, true, 0u, &o) == S_INVARG);
    CHECK(output_neutral(&o));

    /* NULL output: state reset, even with disabled input. */
    st.phase = CONTROLLER_BUTTON_PHASE_ARMED_PRESSED;
    st.candidate = 0u;
    st.candidate_ms = 0u;
    CHECK(controller_button_update(&SYN, &st, true, true, false, 0u, NULL) == S_INVARG);
    CHECK(state_is_reset(&st));

    /* Everything NULL. */
    CHECK(controller_button_update(NULL, NULL, false, false, false, 0u, NULL) == S_INVARG);

    /* NULL config plus invalid state: state still overwritten with reset. */
    memset(&st, 0xA5, sizeof(st));
    CHECK(controller_button_update(NULL, &st, true, true, true, 0u, NULL) == S_INVARG);
    CHECK(state_is_reset(&st));
}

static void test_movement_enable(void)
{
    controller_button_state st;
    controller_button_output o;
    controller_button_status s;
    controller_button_reset(&st);

    s = controller_button_update(&SYN, &st, true, true, true, 0u, &o);
    CHECK(!controller_button_movement_enable(s, &o, true, true)); /* waiting */
    s = controller_button_update(&SYN, &st, false, true, true, 0u, &o);
    s = controller_button_update(&SYN, &st, false, true, true, 20u, &o);
    CHECK(!controller_button_movement_enable(s, &o, false, true)); /* armed up */
    s = controller_button_update(&SYN, &st, true, true, true, 0u, &o);
    CHECK(!controller_button_movement_enable(s, &o, true, true)); /* not debounced */
    s = controller_button_update(&SYN, &st, true, true, true, 10u, &o);
    CHECK(controller_button_movement_enable(s, &o, true, true));
    s = controller_button_update(&SYN, &st, true, true, true, 10u, &o);
    CHECK(controller_button_movement_enable(s, &o, true, true));

    /* Raw release: debounced level stays pressed, movement stops now. */
    s = controller_button_update(&SYN, &st, false, true, true, 10u, &o);
    CHECK(s == S_OK && o.pressed);
    CHECK(!controller_button_movement_enable(s, &o, false, true));
    s = controller_button_update(&SYN, &st, true, true, true, 10u, &o);
    CHECK(controller_button_movement_enable(s, &o, true, true));

    /* Invalid sample: non-OK and neutral. */
    s = controller_button_update(&SYN, &st, true, false, true, 10u, &o);
    CHECK(!controller_button_movement_enable(s, &o, true, false));

    /* Predicate itself, independent of the core. */
    controller_button_output down;
    down.pressed = true;
    down.armed = true;
    down.pressed_edge = false;
    down.released_edge = false;
    CHECK(controller_button_movement_enable(S_OK, &down, true, true));
    CHECK(!controller_button_movement_enable(S_OK, &down, true, false));
    CHECK(!controller_button_movement_enable(S_OK, &down, false, true));
    CHECK(!controller_button_movement_enable(S_WAIT, &down, true, true));
    CHECK(!controller_button_movement_enable(S_TF, &down, true, true));
    CHECK(!controller_button_movement_enable(S_OK, NULL, true, true));
    down.armed = false;
    CHECK(!controller_button_movement_enable(S_OK, &down, true, true));
    down.armed = true;
    down.pressed = false;
    CHECK(!controller_button_movement_enable(S_OK, &down, true, true));
}

static void test_uint32_max_timing(void)
{
    static const controller_button_config big = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    static const row rows[] = {
        {SR(UINT32_MAX), WAIT},              /* first: not counted        */
        {SR(UINT32_MAX - 1u), WAIT},
        {SR(1u), UP},                        /* exactly UINT32_MAX        */
        {SP(0u), UP},
        {SP(UINT32_MAX - 1u), UP},
        {SP(UINT32_MAX), PRESS_EDGE},        /* 32-bit sum would wrap     */
        {SP(UINT32_MAX), DOWN},              /* gap equality at maximum   */
        {SR(UINT32_MAX), DOWN},
        {SR(UINT32_MAX), RELEASE_EDGE},
    };
    RUN("uint32_max_timing", &big, rows);

    /* Wrap detector: candidate UINT32_MAX-2 + 5 would wrap to 2 in 32 bits. */
    static const controller_button_config gap_max = {UINT32_MAX - 1u, 10u, UINT32_MAX};
    static const row rows2[] = {
        {SR(0u), WAIT},
        {SR(10u), UP},
        {SP(0u), UP},
        {SP(UINT32_MAX - 2u), UP},
        {SP(5u), PRESS_EDGE},
    };
    RUN("uint32_wrap_detector", &gap_max, rows2);
}

/* ------------------------------------------------------------------------ */
/* Independent reference: absolute timeline + start time of the current run  */

typedef struct {
    uint64_t now_ms;       /* sum of every elapsed_ms ever supplied         */
    bool have_run;         /* a valid sample has been seen since last fault */
    bool run_pressed;      /* level of the current run of identical samples */
    uint64_t run_start_ms; /* timeline time of the run's first sample       */
    bool armed;
    bool stable_pressed;
} reference;

static void reference_forget(reference *m)
{
    m->have_run = false;
    m->run_pressed = false;
    m->run_start_ms = 0u;
    m->armed = false;
    m->stable_pressed = false;
}

static controller_button_status reference_step(const controller_button_config *c,
                                               reference *m, bool pressed,
                                               bool valid, bool enabled,
                                               uint32_t elapsed,
                                               controller_button_output *o)
{
    o->pressed = false;
    o->armed = false;
    o->pressed_edge = false;
    o->released_edge = false;
    m->now_ms += elapsed;

    controller_button_status s = S_OK;
    if (!enabled) {
        s = S_DIS;
    } else if (!valid) {
        s = S_INV;
    } else if (elapsed > c->maximum_gap_ms) {
        s = S_TF;
    }
    if (s != S_OK) {
        reference_forget(m);
        return s;
    }

    if (!m->have_run || m->run_pressed != pressed) {
        m->have_run = true;
        m->run_pressed = pressed;
        m->run_start_ms = m->now_ms;
    }
    const uint64_t held_for = m->now_ms - m->run_start_ms;

    if (!m->armed) {
        if (!pressed && held_for >= c->release_ms) {
            m->armed = true;
        }
    } else if (pressed != m->stable_pressed) {
        const uint64_t need = pressed ? c->press_ms : c->release_ms;
        if (held_for >= need) {
            m->stable_pressed = pressed;
            if (pressed) {
                o->pressed_edge = true;
            } else {
                o->released_edge = true;
            }
        }
    }
    o->armed = m->armed;
    o->pressed = m->armed && m->stable_pressed;
    return m->armed ? S_OK : S_WAIT;
}

static uint32_t rng_next(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static uint32_t pick_elapsed(const controller_button_config *c, uint32_t *rng)
{
    const uint32_t gap = c->maximum_gap_ms;
    const uint32_t r = rng_next(rng) % 32u;
    if (r < 3u) {
        return 0u;
    }
    if (r < 5u) {
        return gap;
    }
    if (r == 5u) {
        return gap == UINT32_MAX ? gap : gap + 1u; /* timing fault if < MAX */
    }
    if (r == 6u) {
        return UINT32_MAX;
    }
    const uint32_t v = rng_next(rng);
    return gap == UINT32_MAX ? v : v % (gap + 1u);
}

static void test_reference_traces(void)
{
    static const controller_button_config cfgs[] = {
        {10u, 20u, 50u},
        {1u, 1u, 1u},
        {3u, 7u, 2u},
        {20u, 5u, 100u},
        {UINT32_MAX, UINT32_MAX, UINT32_MAX},
        {UINT32_MAX - 1u, 2u, UINT32_MAX},
    };
    for (size_t k = 0; k < sizeof(cfgs) / sizeof(cfgs[0]); ++k) {
        const controller_button_config *c = &cfgs[k];
        uint32_t rng = 0x9E3779B9u ^ (uint32_t)(k * 0x85EBCA6Bu);
        controller_button_state st;
        reference m;
        controller_button_reset(&st);
        m.now_ms = 0u;
        reference_forget(&m);

        bool level = false;
        bool prev_pressed = false;
        unsigned mismatches = 0u;
        unsigned arms = 0u, presses = 0u, releases = 0u;
        unsigned dis = 0u, inv = 0u, tf = 0u, waits = 0u;
        controller_button_status prev_status = S_WAIT;

        for (unsigned i = 0u; i < 100000u; ++i) {
            if (rng_next(&rng) % 8u == 0u) {
                level = !level;
            }
            const bool enabled = rng_next(&rng) % 211u != 0u;
            const bool valid = rng_next(&rng) % 199u != 0u;
            const uint32_t elapsed = pick_elapsed(c, &rng);

            controller_button_output o;
            controller_button_output e;
            fill_output(&o);
            const controller_button_status s =
                controller_button_update(c, &st, level, valid, enabled, elapsed, &o);
            const controller_button_status es =
                reference_step(c, &m, level, valid, enabled, elapsed, &e);

            const bool same = s == es && o.pressed == e.pressed &&
                              o.armed == e.armed &&
                              o.pressed_edge == e.pressed_edge &&
                              o.released_edge == e.released_edge;
            if (!same) {
                mismatches++;
                if (mismatches <= 5u) {
                    printf("reference mismatch cfg %u step %u\n", (unsigned)k, i);
                }
            }

            /* Output invariants independent of either model. */
            CHECK_AT(!(o.pressed_edge && o.released_edge), "ref_inv", i);
            CHECK_AT(!o.pressed || o.armed, "ref_inv", i);
            if (s != S_OK) {
                CHECK_AT(output_neutral(&o), "ref_inv", i);
            }
            if (o.pressed_edge) {
                CHECK_AT(s == S_OK && o.pressed && !prev_pressed, "ref_inv", i);
            }
            if (o.released_edge) {
                CHECK_AT(s == S_OK && !o.pressed && prev_pressed, "ref_inv", i);
            }

            if (s == S_OK && prev_status != S_OK) {
                arms++;
            }
            presses += o.pressed_edge ? 1u : 0u;
            releases += o.released_edge ? 1u : 0u;
            dis += s == S_DIS ? 1u : 0u;
            inv += s == S_INV ? 1u : 0u;
            tf += s == S_TF ? 1u : 0u;
            waits += s == S_WAIT ? 1u : 0u;
            prev_pressed = o.pressed;
            prev_status = s;
        }
        const unsigned at = (unsigned)k;
        CHECK_AT(mismatches == 0u, "reference_traces", at);
        /* The trace must actually exercise the behaviour it compares. */
        CHECK_AT(arms > 10u, "reference_coverage_arms", at);
        CHECK_AT(presses > 10u, "reference_coverage_presses", at);
        CHECK_AT(releases > 10u, "reference_coverage_releases", at);
        CHECK_AT(dis > 0u && inv > 0u && waits > 0u, "reference_coverage_faults", at);
        if (c->maximum_gap_ms != UINT32_MAX) {
            CHECK_AT(tf > 0u, "reference_coverage_timing", at);
        }
    }
}

/* Reference self-check on a literal trace, so the reference is not only
 * trusted through agreement with production. */
static void test_reference_literal(void)
{
    static const row rows[] = {
        {SP(0), WAIT}, {SR(50), WAIT}, {SR(19), WAIT}, {SR(1), UP},
        {SP(50), UP}, {SP(10), PRESS_EDGE}, {SP(51), NEUTRAL(S_TF)},
        {SP(0), WAIT}, {SR(0), WAIT}, {SR(20), UP},
    };
    reference m;
    m.now_ms = 0u;
    reference_forget(&m);
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        controller_button_output e;
        const row *r = &rows[i];
        const controller_button_status es = reference_step(
            &SYN, &m, r->in_pressed, r->in_valid, r->in_enabled, r->elapsed_ms, &e);
        const unsigned at = (unsigned)i;
        CHECK_AT(es == r->status, "reference_literal", at);
        CHECK_AT(e.pressed == r->pressed && e.armed == r->armed &&
                     e.pressed_edge == r->pressed_edge &&
                     e.released_edge == r->released_edge,
                 "reference_literal", at);
    }
    RUN("reference_literal_production", &SYN, rows);
}

int main(void)
{
    test_startup_released_cycle();
    test_threshold_overshoot();
    test_press_release_asymmetry();
    test_startup_held();
    test_zero_intervals();
    test_first_candidate_not_counted_alternating();
    test_maximum_gap();
    test_bounce_cancellation();
    test_disable_while_pressed();
    test_invalid_input_while_pressed();
    test_edge_order_log();
    test_independent_instances();
    test_precedence();
    test_bad_config();
    test_bad_state();
    test_config_change_needs_reset();
    test_nulls();
    test_movement_enable();
    test_uint32_max_timing();
    test_reference_literal();
    test_reference_traces();

    printf("controller_button: %u checks, %u failures\n", g_checks, g_failures);
    return g_failures == 0u ? 0 : 1;
}
