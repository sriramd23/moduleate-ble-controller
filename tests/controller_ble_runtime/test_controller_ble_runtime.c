/*
 * Native tests for BLE-RUNTIME-20OCT br_policy, linked with the REAL
 * input_pipeline, runtime_snapshot/runtime_motion, controller_owner/report and
 * ctrl_ble_core bridge. Transport outcomes, batches and axis snapshots are
 * SYNTHETIC test inputs (evidence origin: native_test), never hardware data.
 */
#define _CRT_SECURE_NO_WARNINGS /* fopen in the static source check (MSVC) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "br_policy.h"
#include "controller_report.h"
#include "motion_profile.h"

static int g_fail, g_pass;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (c) {                                                              \
            g_pass++;                                                         \
        } else {                                                              \
            g_fail++;                                                         \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                \
        }                                                                     \
    } while (0)

/* ---- synthetic transport ---- */
typedef struct {
    int calls;
    ctrl_tx_status next;
    controller_report sent[64];
} fake_tx_t;

static ctrl_tx_status fake_send(void *ctx, const uint8_t report[CONTROLLER_REPORT_SIZE],
                                uint32_t generation, int *sdk_rc)
{
    fake_tx_t *f = (fake_tx_t *)ctx;
    (void)generation;
    *sdk_rc = 0;
    if (f->calls < 64) {
        (void)controller_report_unpack(report, CONTROLLER_REPORT_SIZE, &f->sent[f->calls]);
    }
    f->calls++;
    return f->next;
}

static const rm_profile_t k_profile = MOTION_PROFILE_INITIALIZER;
static const input_pipeline_config k_pcfg = {
    .button = {.press_ms = 10u, .release_ms = 10u, .maximum_gap_ms = 20u},
    .encoder = {.transitions_per_step = 4u, .invert = 0u},
};

/* Digital snapshot with `mask` stably held, sampled at t_ms (real pipeline). */
static br_digital_latest_t mk_dl(uint8_t mask, int64_t t_ms, uint32_t epoch, uint32_t last_seq)
{
    input_pipeline pl;
    input_pipeline_status pst = INPUT_PIPELINE_OK;
    br_digital_latest_t dl;
    int64_t k;
    memset(&dl, 0, sizeof dl);
    (void)input_pipeline_init(&pl, &k_pcfg);
    for (k = t_ms - 35; k <= t_ms; k++) {
        pst = input_pipeline_step(&pl, k, true, k < t_ms - 15 ? 0u : mask);
    }
    rt_digital_fill_from_pipeline(&dl.snap, &pl, pst, true, t_ms * 1000);
    dl.epoch_seen = epoch;
    dl.last_seq = last_seq;
    return dl;
}

/* SYNTHETIC axis snapshot (A0 = x_code, A1 = y_code), pair at t_us. */
static rt_axis_snapshot_t mk_ax(int16_t a0, int16_t a1, int64_t t_us)
{
    rt_axis_snapshot_t a;
    memset(&a, 0, sizeof a);
    a.magic = RT_AXIS_MAGIC;
    a.owner_state = RT_OWNER_RUNNING;
    a.published_us = t_us;
    a.pair_valid = true;
    a.sequence = (uint32_t)(t_us / 1000); /* newer pair => newer sequence */
    a.x_code = a0;
    a.y_code = a1;
    a.x_start_us = t_us - 400;
    a.x_done_us = t_us - 300;
    a.y_start_us = t_us - 200;
    a.y_done_us = t_us - 100;
    a.engine_state = (uint8_t)JOYSTICK_ACQ_STATE_IDLE;
    a.engine_fault = (uint8_t)JOYSTICK_ACQ_FAULT_NONE;
    a.bus_status = (int32_t)ADS1115_BUS_OK;
    return a;
}

static uint32_t g_seq;
static br_batch_t mk_batch(uint32_t epoch, int64_t t_us, unsigned n, const br_edge_t *e)
{
    br_batch_t b;
    memset(&b, 0, sizeof b);
    b.seq = g_seq++;
    b.epoch = epoch;
    b.sample_us = t_us;
    b.count = (uint8_t)n;
    memcpy(b.edges, e, n * sizeof(*e));
    return b;
}
static const br_edge_t E_EN_P = {BR_EDGE_BUTTON, INPUT_PIPELINE_BIT_ENABLE, 1};
static const br_edge_t E_EN_R = {BR_EDGE_BUTTON, INPUT_PIPELINE_BIT_ENABLE, 0};
static const br_edge_t E_L_P = {BR_EDGE_BUTTON, INPUT_PIPELINE_BIT_LEFT, 1};
static const br_edge_t E_L_R = {BR_EDGE_BUTTON, INPUT_PIPELINE_BIT_LEFT, 0};
static const br_edge_t E_W_P = {BR_EDGE_ENCODER, 0, 1};
static const br_edge_t E_W_N = {BR_EDGE_ENCODER, 0, -1};

static void link(br_session_t *s, bool ready, bool reset, uint32_t gen)
{
    ctrl_ble_transition t = {s->bridge.ready, ready, reset, gen};
    (void)br_session_apply_link(s, &t);
}

static int64_t g_t; /* test clock, us */

static void latest(br_session_t *s, uint8_t mask, rt_axis_snapshot_t ax)
{
    br_digital_latest_t dl = mk_dl(mask, g_t / 1000, s->epoch, g_seq - 1u);
    br_session_on_latest(s, &k_profile, &dl, true, &ax, true, g_t + 500);
}

static void setup_active(br_session_t *s, fake_tx_t *f)
{
    memset(f, 0, sizeof *f);
    f->next = CTRL_TX_OK;
    g_seq = 1u;
    g_t = 1000000;
    CHECK(br_session_init(s, fake_send, f) == CONTROLLER_OWNER_OK);
    link(s, true, false, 1u);
    CHECK(br_session_phase(s) == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    br_session_service(s);
    CHECK(f->calls == 1 && f->sent[0].buttons == 0 && f->sent[0].x == 0 && f->sent[0].wheel == 0);
    CHECK(br_session_phase(s) == CONTROLLER_OWNER_PHASE_AWAITING_REARM && s->neutral_ack == 1u);
    latest(s, 0u, mk_ax(13846, 13195, g_t));
    CHECK(s->released_seen);
    {
        br_batch_t b = mk_batch(s->epoch, g_t + 1000, 1, &E_EN_P);
        br_session_on_batch(s, &b, g_t + 2000);
    }
    CHECK(br_session_phase(s) == CONTROLLER_OWNER_PHASE_ACTIVE && s->rearm_count == 1u);
}

static void test_producer(void)
{
    input_pipeline pl;
    br_producer_t p;
    br_batch_t b;
    input_pipeline_status pst;
    int64_t k;
    int emitted = 0;
    br_batch_t last;

    (void)input_pipeline_init(&pl, &k_pcfg);
    br_producer_init(&p);
    memset(&last, 0, sizeof last);
    /* Epoch 0: tracked but never emitted. */
    for (k = 0; k < 30; k++) {
        pst = input_pipeline_step(&pl, k, true,
                                   k < 15 ? 0u : (uint8_t)(BR_MASK_LEFT | BR_MASK_RIGHT));
        CHECK(!br_producer_step(&p, &pl, pst, k * 1000, 0u, &b));
    }
    /* Release both at once (epoch 1): one batch, LEFT before RIGHT. */
    for (k = 30; k < 50; k++) {
        pst = input_pipeline_step(&pl, k, true, 0u);
        if (br_producer_step(&p, &pl, pst, k * 1000, 1u, &b)) {
            emitted++;
            last = b;
        }
    }
    CHECK(emitted == 1 && last.seq == 1u && last.epoch == 1u && last.count == 2u);
    CHECK(last.edges[0].index == INPUT_PIPELINE_BIT_LEFT && last.edges[0].value == 0);
    CHECK(last.edges[1].index == INPUT_PIPELINE_BIT_RIGHT && last.edges[1].value == 0);
    /* Press MIDDLE+ENABLE: one batch MIDDLE then ENABLE, seq 2. */
    emitted = 0;
    for (k = 50; k < 70; k++) {
        pst = input_pipeline_step(&pl, k, true, (uint8_t)(BR_MASK_MIDDLE | BR_MASK_ENABLE));
        if (br_producer_step(&p, &pl, pst, k * 1000, 1u, &b)) {
            emitted++;
            last = b;
        }
    }
    CHECK(emitted == 1 && last.seq == 2u && last.edges[0].index == INPUT_PIPELINE_BIT_MIDDLE &&
          last.edges[1].index == INPUT_PIPELINE_BIT_ENABLE && last.edges[1].value == 1);
    /* Gap fault while held: FAULT batch, no fake release edges. */
    pst = input_pipeline_step(&pl, 200, true, (uint8_t)(BR_MASK_MIDDLE | BR_MASK_ENABLE));
    CHECK(pst == INPUT_PIPELINE_GAP_FAULT);
    CHECK(br_producer_step(&p, &pl, pst, 200000, 1u, &b));
    CHECK(b.flags == BR_BATCH_FAULT && b.count == 0u && b.seq == 3u);
    /* Restart: baseline only, nothing emitted. */
    pst = input_pipeline_step(&pl, 201, true, 0u);
    CHECK(!br_producer_step(&p, &pl, pst, 201000, 1u, &b));
    /* Exhaustion: no wrap. */
    p.next_seq = UINT32_MAX;
    p.have_prev = true;
    CHECK(br_producer_step(&p, &pl, INPUT_PIPELINE_TIME_FAULT, 202000, 1u, &b) &&
          b.seq == UINT32_MAX && p.exhausted);
    p.have_prev = true;
    CHECK(!br_producer_step(&p, &pl, INPUT_PIPELINE_TIME_FAULT, 203000, 1u, &b));
}

static void test_boot_held_enable_and_neutral_before_rearm(void)
{
    br_session_t s;
    fake_tx_t f;
    br_batch_t b;
    memset(&f, 0, sizeof f);
    f.next = CTRL_TX_OK;
    g_seq = 1u;
    g_t = 1000000;
    CHECK(br_session_init(&s, NULL, NULL) != CONTROLLER_OWNER_OK); /* no null transport */
    CHECK(br_session_init(&s, fake_send, &f) == CONTROLLER_OWNER_OK);
    link(&s, true, false, 1u);
    /* ENABLE press before neutral ack: ignored. */
    b = mk_batch(s.epoch, g_t, 1, &E_EN_P);
    br_session_on_batch(&s, &b, g_t);
    CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED && f.calls == 0);
    br_session_service(&s);
    CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_AWAITING_REARM);
    /* ENABLE held through ack (boot-held): no release observed, no rearm. */
    latest(&s, (uint8_t)BR_MASK_ENABLE, mk_ax(13846, 13195, g_t));
    CHECK(!s.released_seen);
    b = mk_batch(s.epoch, g_t + 1000, 1, &E_EN_P);
    br_session_on_batch(&s, &b, g_t + 1000);
    CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_AWAITING_REARM);
    /* Release observed, then a fresh press with a newer sequence arms. */
    g_t += 20000;
    latest(&s, 0u, mk_ax(13846, 13195, g_t));
    CHECK(s.released_seen);
    b = mk_batch(s.epoch, g_t + 1000, 1, &E_EN_P);
    br_session_on_batch(&s, &b, g_t + 1000);
    CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_ACTIVE);
}

static void test_order_wheel_and_enable_release(void)
{
    br_session_t s;
    fake_tx_t f;
    br_batch_t b;
    br_edge_t pr[2] = {E_L_P, E_L_R};
    br_edge_t ww[2] = {E_W_P, E_W_N};
    br_edge_t rel[2] = {E_EN_R, E_L_P};
    int base;

    setup_active(&s, &f);
    base = f.calls;
    /* Press+release queued while no service ran: two separate reports. */
    b = mk_batch(s.epoch, g_t + 3000, 2, pr);
    br_session_on_batch(&s, &b, g_t + 3000);
    b = mk_batch(s.epoch, g_t + 4000, 2, ww); /* opposite steps, never netted */
    br_session_on_batch(&s, &b, g_t + 4000);
    br_session_service(&s);
    CHECK(f.calls == base + 4);
    CHECK(f.sent[base].buttons == CONTROLLER_REPORT_BUTTON_LEFT && f.sent[base + 1].buttons == 0);
    CHECK(f.sent[base + 2].wheel == 1 && f.sent[base + 3].wheel == -1);

    /* Motion signs: A1 high => right (+x); A0 low => down (+y). */
    g_t += 50000;
    latest(&s, (uint8_t)BR_MASK_ENABLE, mk_ax(13, 26458, g_t));
    g_t += 20000;
    latest(&s, (uint8_t)BR_MASK_ENABLE, mk_ax(13, 26458, g_t));
    CHECK(s.last_rm == RM_STATUS_OK && s.last_dx > 0 && s.last_dy > 0);
    CHECK(s.owner.motion_pending == 1u);
    /* ENABLE release with a LEFT press in the same batch: no old motion. */
    base = f.calls;
    b = mk_batch(s.epoch, g_t + 1000, 2, rel);
    br_session_on_batch(&s, &b, g_t + 1000);
    br_session_service(&s);
    CHECK(f.calls == base + 1 && f.sent[base].buttons == CONTROLLER_REPORT_BUTTON_LEFT &&
          f.sent[base].x == 0 && f.sent[base].y == 0);
}

static void test_faults(void)
{
    br_session_t s;
    fake_tx_t f;
    br_batch_t b;
    br_edge_t many[5] = {E_W_P, E_L_P, E_W_N, E_L_R, E_W_P};
    unsigned i;

    /* Freshness boundary: age 100000 accepted, 100001 faults. */
    setup_active(&s, &f);
    b = mk_batch(s.epoch, g_t, 1, &E_W_P);
    br_session_on_batch(&s, &b, g_t + BR_EVENT_MAX_AGE_US);
    CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_ACTIVE);
    b = mk_batch(s.epoch, g_t, 1, &E_W_P);
    br_session_on_batch(&s, &b, g_t + BR_EVENT_MAX_AGE_US + 1);
    CHECK(s.last_fault == BR_FAULT_STALE_EVENT &&
          br_session_phase(&s) == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);

    /* Missing sequence. */
    setup_active(&s, &f);
    g_seq++;
    b = mk_batch(s.epoch, g_t, 1, &E_W_P);
    br_session_on_batch(&s, &b, g_t);
    CHECK(s.last_fault == BR_FAULT_GAP && s.owner.count == 0u);

    /* Dropped-batch counter change (queue full). */
    setup_active(&s, &f);
    {
        br_digital_latest_t dl = mk_dl(0u, g_t / 1000, s.epoch, g_seq - 1u);
        rt_axis_snapshot_t ax = mk_ax(13846, 13195, g_t);
        dl.dropped_batches = 1u;
        br_session_on_latest(&s, &k_profile, &dl, true, &ax, true, g_t + 500);
        CHECK(s.last_fault == BR_FAULT_DROPPED);
        dl.dropped_batches = UINT32_MAX; /* saturated: permanent */
        br_session_on_latest(&s, &k_profile, &dl, true, &ax, true, g_t + 600);
        CHECK(s.latched && s.last_fault == BR_FAULT_LATCHED);
    }

    /* Owner queue overflow (16) requires neutral. */
    setup_active(&s, &f);
    for (i = 0u; i < 5u && s.last_fault == BR_FAULT_NONE; i++) {
        b = mk_batch(s.epoch, g_t + 3000, 5, many);
        br_session_on_batch(&s, &b, g_t + 3000);
    }
    CHECK(s.last_fault == BR_FAULT_OVERFLOW && s.owner.overflow_count == 1u);
    CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);

    /* Submission failure: one call, no automatic replay. */
    setup_active(&s, &f);
    f.next = CTRL_TX_SDK_ERROR;
    b = mk_batch(s.epoch, g_t + 3000, 1, &E_L_P);
    br_session_on_batch(&s, &b, g_t + 3000);
    i = (unsigned)f.calls;
    br_session_service(&s);
    CHECK((unsigned)f.calls == i + 1u && s.last_fault == BR_FAULT_SUBMIT);
    CHECK(s.owner.count == 0u && br_session_phase(&s) == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);

    /* Not-fresh digital while ACTIVE. */
    setup_active(&s, &f);
    {
        br_digital_latest_t dl = mk_dl(0u, g_t / 1000, s.epoch, g_seq - 1u);
        rt_axis_snapshot_t ax = mk_ax(13846, 13195, g_t);
        br_session_on_latest(&s, &k_profile, &dl, true, &ax, true, g_t + RT_DIGITAL_MAX_AGE_US + 1);
        CHECK(s.last_fault == BR_FAULT_NOT_FRESH);
    }

    /* Readiness/generation loss and old-epoch discard on reconnect. */
    setup_active(&s, &f);
    {
        uint32_t old = s.epoch;
        link(&s, false, true, 1u);
        CHECK(s.last_fault == BR_FAULT_LINK &&
              br_session_phase(&s) == CONTROLLER_OWNER_PHASE_DISCONNECTED);
        link(&s, true, true, 2u);
        CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
        br_session_service(&s);
        b = mk_batch(old, g_t, 1, &E_EN_P);
        br_session_on_batch(&s, &b, g_t);
        CHECK(s.batches_old_epoch >= 1u &&
              br_session_phase(&s) == CONTROLLER_OWNER_PHASE_AWAITING_REARM);
    }
}

static void test_rearm_debounce_timing(void)
{
    br_session_t s;
    fake_tx_t f = {0};
    br_digital_latest_t dl;
    rt_axis_snapshot_t ax;
    br_batch_t b;
    g_seq = 1u;
    g_t = 1000000;
    f.next = CTRL_TX_OK;
    CHECK(br_session_init(&s, fake_send, &f) == CONTROLLER_OWNER_OK);
    link(&s, true, false, 1u);
    br_session_service(&s);
    ax = mk_ax(13195, 13846, g_t);
    latest(&s, 0u, ax);
    CHECK(s.released_seen);
    /* Owner runs after raw press, before the 10 ms debounce completes. */
    dl = mk_dl(0u, g_t / 1000 + 5, s.epoch, 0u);
    dl.snap.raw_mask = BR_MASK_ENABLE;
    br_session_on_latest(&s, &k_profile, &dl, true, &ax, true, g_t + 5500);
    CHECK(s.released_seen);
    b = mk_batch(s.epoch, g_t + 15000, 1u, &E_EN_P);
    br_session_on_batch(&s, &b, g_t + 20000);
    CHECK(br_session_phase(&s) == CONTROLLER_OWNER_PHASE_ACTIVE);
    /* A fault while awaiting rearm still acknowledges a NEW neutral and
     * starts a new epoch; it must not reuse the earlier release evidence. */
    link(&s, false, true, 1u);
    link(&s, true, true, 2u);
    br_session_service(&s);
    {
        uint32_t old_epoch = s.epoch;
        uint32_t ack = s.neutral_ack;
        dl = mk_dl(0u, g_t / 1000 + 30, s.epoch, g_seq - 1u);
        dl.dropped_batches = 1u;
        br_session_on_latest(&s, &k_profile, &dl, true, &ax, true, g_t + 30500);
        br_session_service(&s);
        CHECK(s.neutral_ack == ack + 1u && s.epoch > old_epoch && !s.released_seen);
    }
}

static void test_raw_release_and_invalid_edge(void)
{
    br_session_t s;
    fake_tx_t f;
    br_batch_t b;
    br_digital_latest_t dl;
    rt_axis_snapshot_t ax;
    int base;
    setup_active(&s, &f);
    CHECK(controller_owner_post_motion(&s.owner, 6, 2) == CONTROLLER_OWNER_OK);
    b = mk_batch(s.epoch, g_t, 1u, &E_L_P);
    br_session_on_batch(&s, &b, g_t);
    dl = mk_dl((uint8_t)(BR_MASK_ENABLE | BR_MASK_LEFT), g_t / 1000,
               s.epoch, g_seq - 1u);
    dl.snap.raw_mask &= (uint8_t)(0xFFu ^ BR_MASK_ENABLE);
    ax = mk_ax(13195, 26458, g_t);
    br_session_on_latest(&s, &k_profile, &dl, true, &ax, true, g_t + 500);
    base = f.calls;
    br_session_service(&s);
    CHECK(f.calls == base + 1 && f.sent[base].buttons == CONTROLLER_REPORT_BUTTON_LEFT &&
          f.sent[base].x == 0 && f.sent[base].y == 0);
    {
        br_edge_t malformed = {99u, 0u, 1};
        b = mk_batch(s.epoch, g_t + 1000, 1u, &malformed);
        br_session_on_batch(&s, &b, g_t + 1000);
        CHECK(s.last_fault == BR_FAULT_INPUT &&
              br_session_phase(&s) == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    }
}

static void test_chord(void)
{
    br_chord_t c;
    br_digital_latest_t dl;
    int64_t ms;
    int fires = 0;
    memset(&c, 0, sizeof c);

    /* Not eligible: never fires. */
    for (ms = 1000; ms < 4000; ms += 20) {
        dl = mk_dl((uint8_t)BR_CHORD_MASK, ms, 1u, 0u);
        fires += br_chord_step(&c, &dl, true, ms * 1000, false) ? 1 : 0;
    }
    CHECK(fires == 0);
    /* Held 1980 ms then released: no fire. */
    for (ms = 10000; ms <= 11980; ms += 20) {
        dl = mk_dl((uint8_t)BR_CHORD_MASK, ms, 1u, 0u);
        fires += br_chord_step(&c, &dl, true, ms * 1000, true) ? 1 : 0;
    }
    dl = mk_dl(0u, ms, 1u, 0u);
    fires += br_chord_step(&c, &dl, true, ms * 1000, true) ? 1 : 0;
    CHECK(fires == 0);
    /* Held >= 2000 ms: fires only after full release, once. */
    for (ms = 20000; ms <= 22000; ms += 20) {
        dl = mk_dl((uint8_t)BR_CHORD_MASK, ms, 1u, 0u);
        fires += br_chord_step(&c, &dl, true, ms * 1000, true) ? 1 : 0;
    }
    CHECK(fires == 0 && c.state == BR_CHORD_WAIT_RELEASE);
    dl = mk_dl((uint8_t)BR_MASK_ENABLE, ms, 1u, 0u); /* partial release */
    fires += br_chord_step(&c, &dl, true, ms * 1000, true) ? 1 : 0;
    dl = mk_dl(0u, ms + 20, 1u, 0u);
    fires += br_chord_step(&c, &dl, true, (ms + 20) * 1000, true) ? 1 : 0;
    dl = mk_dl(0u, ms + 40, 1u, 0u);
    fires += br_chord_step(&c, &dl, true, (ms + 40) * 1000, true) ? 1 : 0;
    CHECK(fires == 1);
    /* Observation gap > 100 ms during the hold restarts the hold. */
    for (ms = 30000; ms <= 31000; ms += 20) {
        dl = mk_dl((uint8_t)BR_CHORD_MASK, ms, 1u, 0u);
        (void)br_chord_step(&c, &dl, true, ms * 1000, true);
    }
    ms += 200;
    dl = mk_dl((uint8_t)BR_CHORD_MASK, ms, 1u, 0u);
    (void)br_chord_step(&c, &dl, true, ms * 1000, true);
    CHECK(c.state == BR_CHORD_HOLDING && c.start_us == ms * 1000);
    /* Stale snapshot resets. */
    CHECK(!br_chord_step(&c, &dl, true, ms * 1000 + RT_DIGITAL_MAX_AGE_US + 1, true) &&
          c.state == BR_CHORD_IDLE);
}

static void test_init_classify(void)
{
    CHECK(br_init_classify(0, 0, 0, 0) == BR_INIT_OK);
    CHECK(br_init_classify(9, 0, 0, 0) == BR_INIT_CONFIG);
    CHECK(br_init_classify(0, 0x1105 /* ESP_ERR_NVS_NO_FREE_PAGES */, 0, 0) == BR_INIT_NVS);
    CHECK(br_init_classify(0, 0, 7, 0) == BR_INIT_BLE);
    CHECK(br_init_classify(0, 0, 0, 1) == BR_INIT_BRIDGE);
}

static char *slurp(const char *path)
{
    FILE *fp = fopen(path, "rb");
    long n;
    char *buf;
    if (fp == NULL) {
        return NULL;
    }
    (void)fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    (void)fseek(fp, 0, SEEK_SET);
    buf = (n >= 0) ? (char *)malloc((size_t)n + 1u) : NULL;
    if (buf != NULL) {
        size_t got = fread(buf, 1u, (size_t)n, fp);
        buf[got] = '\0';
    }
    (void)fclose(fp);
    return buf;
}

static int count(const char *hay, const char *needle)
{
    int c = 0;
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        c++;
        p += strlen(needle);
    }
    return c;
}

/* Source/config checks (static text, not a compile or hardware result). */
static void test_sources(void)
{
    char *m = slurp(BR_APP_DIR "/main/ble_runtime_main.c");
    char *d = slurp(BR_APP_DIR "/sdkconfig.defaults");
    char *bn = slurp(BR_APP_DIR "/sdkconfig.bench.defaults");
    CHECK(m != NULL && d != NULL && bn != NULL);
    if (m != NULL) {
        CHECK(count(m, "nvs_flash_erase") == 0);
        CHECK(count(m, "nvs_flash_init()") == 1);
        CHECK(count(m, "ctrl_ble_hid_clear_oldest_bond") == 0);
        CHECK(count(m, "ctrl_ble_hid_begin_pairing(") == 1);
        CHECK(count(m, "br_session_init(s, ctrl_ble_hid_send, NULL)") == 1);
        CHECK(count(m, "preview_mailbox") == 0);
        CHECK(count(m, "nvs_set") == 0 && count(m, "nvs_commit") == 0);
    }
    if (d != NULL) {
        CHECK(count(d, "CONFIG_CONTROLLER_BLE_RUNTIME_BENCH_ENABLE=n") == 1);
    }
    if (bn != NULL) {
        CHECK(count(bn, "CONFIG_CONTROLLER_BLE_RUNTIME_BENCH_ENABLE=y") == 1);
    }
    free(m);
    free(d);
    free(bn);
}

int main(void)
{
    {
        rt_axis_snapshot_t ax = mk_ax(13846, 13195, 1000000);
        int64_t a, h;
        CHECK(rt_classify_axis(&ax, true, 1000500, &a, &h) == RT_CLASS_FRESH); /* fixture */
    }
    test_producer();
    test_boot_held_enable_and_neutral_before_rearm();
    test_order_wheel_and_enable_release();
    test_faults();
    test_rearm_debounce_timing();
    test_raw_release_and_invalid_edge();
    test_chord();
    test_init_classify();
    test_sources();
    printf("controller_ble_runtime native: %d passed, %d failed (synthetic inputs)\n", g_pass,
           g_fail);
    return g_fail == 0 ? 0 : 1;
}
