/*
 * Native tests: production joystick_acquisition.c + REAL driver/core/ads1115.c
 * against a scripted bus. Expected wire bytes are literals derived by hand
 * from SBAS444E Figure 8-5 (not from ads1115_encode_config):
 *   X AIN0, +/-4.096 V, single-shot, 860 SPS, COMP_QUE=11b: 0x43E3 (OS=0),
 *   start 0xC3E3. Y AIN1: 0x53E3, start 0xD3E3. Pointer: 0x00 conv, 0x01 cfg.
 * Evidence origin: native_test. Not hardware evidence.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ads1115.h"
#include "joystick_acquisition.h"
#include "controller_axes.h"

static int g_checks, g_failures;
static void check(int ok, int line, const char *text)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("FAIL line %d: %s\n", line, text);
    }
}
#define CHECK(c) check((c) ? 1 : 0, __LINE__, #c)

typedef struct {
    int is_read;
    uint8_t b[3];
    size_t len;
    ads1115_bus_status_t st;
    int64_t adv; /* clock advance after this op */
} op_t;

#define MAX_OPS 1200
static op_t g_ops[MAX_OPS];
static size_t g_nops, g_pos;
static unsigned g_transfers;
static int g_script_errors;
static int64_t g_clk, g_adv;
static int g_clk_fail;

static ads1115_bus_status_t s_write(void *ctx, uint8_t addr7, const uint8_t *data, size_t len)
{
    const op_t *op;
    (void)ctx;
    g_transfers++;
    if (g_pos >= g_nops || g_ops[g_pos].is_read || addr7 != 0x48u ||
        len != g_ops[g_pos].len || memcmp(data, g_ops[g_pos].b, len) != 0) {
        g_script_errors++;
        return ADS1115_BUS_ERROR;
    }
    op = &g_ops[g_pos++];
    g_clk += op->adv;
    return op->st;
}

static ads1115_bus_status_t s_read(void *ctx, uint8_t addr7, uint8_t *data, size_t len)
{
    const op_t *op;
    (void)ctx;
    g_transfers++;
    if (g_pos >= g_nops || !g_ops[g_pos].is_read || addr7 != 0x48u || len != 2u) {
        g_script_errors++;
        return ADS1115_BUS_ERROR;
    }
    op = &g_ops[g_pos++];
    data[0] = op->b[0];
    data[1] = op->b[1];
    g_clk += op->adv;
    return op->st;
}

static uint32_t s_now32(void *ctx)
{
    (void)ctx;
    return (uint32_t)((uint64_t)g_clk & 0xFFFFFFFFu);
}

static bool s_now64(void *ctx, int64_t *now)
{
    (void)ctx;
    if (g_clk_fail) {
        return false;
    }
    *now = g_clk;
    return true;
}

static void push(int is_read, uint8_t b0, uint8_t b1, uint8_t b2, size_t len,
                 ads1115_bus_status_t st)
{
    op_t *op = &g_ops[g_nops++];
    op->is_read = is_read;
    op->b[0] = b0;
    op->b[1] = b1;
    op->b[2] = b2;
    op->len = len;
    op->st = st;
    op->adv = g_adv;
}
static void last_adv(int64_t adv) { g_ops[g_nops - 1u].adv = adv; }

static const uint8_t CFG_HI[2] = {0x43u, 0x53u};
#define CFG_LO 0xE3u

static void push_start(int axis)
{
    push(0, 0x01u, 0, 0, 1u, ADS1115_BUS_OK);
    push(1, 0x85u, 0x83u, 0, 2u, ADS1115_BUS_OK); /* reset image: OS=1, MODE=1 */
    push(0, 0x01u, (uint8_t)(CFG_HI[axis] | 0x80u), CFG_LO, 3u, ADS1115_BUS_OK);
}
static void push_verify(int axis)
{
    push(0, 0x01u, 0, 0, 1u, ADS1115_BUS_OK);
    push(1, CFG_HI[axis], CFG_LO, 0, 2u, ADS1115_BUS_OK); /* OS=0 converting */
}
static void push_poll(int axis, int ready)
{
    push(0, 0x01u, 0, 0, 1u, ADS1115_BUS_OK);
    push(1, ready ? (uint8_t)(CFG_HI[axis] | 0x80u) : CFG_HI[axis], CFG_LO, 0, 2u,
         ADS1115_BUS_OK);
}
static void push_result(uint8_t hi, uint8_t lo, ads1115_bus_status_t st)
{
    push(0, 0x00u, 0, 0, 1u, ADS1115_BUS_OK);
    push(1, hi, lo, 0, 2u, st);
}
static void push_channel(int axis, uint8_t hi, uint8_t lo)
{
    push_start(axis);
    push_verify(axis);
    push_poll(axis, 1);
    push_result(hi, lo, ADS1115_BUS_OK);
}
static void push_pair(uint8_t xh, uint8_t xl, uint8_t yh, uint8_t yl)
{
    push_channel(0, xh, xl);
    push_channel(1, yh, yl);
}

static ads1115_dev_t g_dev;
static joystick_acq_t g_acq;

static joystick_acq_config_t make_cfg(void)
{
    joystick_acq_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.dev = &g_dev;
    cfg.now_us = s_now64;
    cfg.clock_ctx = NULL;
    cfg.period_us = 20000u;
    cfg.stale_limit_us = 100000u;
    return cfg;
}

static void setup(int64_t t0, int64_t adv, int do_restart)
{
    joystick_acq_config_t cfg;
    g_nops = g_pos = 0u;
    g_transfers = 0u;
    g_script_errors = 0;
    g_clk = t0;
    g_adv = adv;
    g_clk_fail = 0;
    memset(&g_dev, 0, sizeof g_dev);
    g_dev.bus.write = s_write;
    g_dev.bus.read = s_read;
    g_dev.bus.now_us = s_now32;
    g_dev.addr7 = 0x48u;
    memset(&g_acq, 0, sizeof g_acq);
    cfg = make_cfg();
    CHECK(joystick_acq_init(&g_acq, &cfg) == JOYSTICK_ACQ_OK);
    if (do_restart) {
        CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_OK);
    }
}

/* Step until not WORKING; returns final step result and the step count. */
static joystick_acq_step_t run(unsigned max_steps, unsigned *steps)
{
    joystick_acq_step_t r = JOYSTICK_ACQ_STEP_ERR_ARG;
    unsigned n = 0u;
    while (n < max_steps) {
        r = joystick_acq_step(&g_acq);
        n++;
        if (r != JOYSTICK_ACQ_STEP_WORKING) {
            break;
        }
    }
    if (steps != NULL) {
        *steps = n;
    }
    return r;
}

static joystick_acq_pair_t pair_at(int64_t now)
{
    joystick_acq_pair_t p;
    CHECK(joystick_acq_get_pair(&g_acq, now, &p) == JOYSTICK_ACQ_OK);
    return p;
}

static void script_done(void)
{
    CHECK(g_script_errors == 0);
    CHECK(g_pos == g_nops);
}

static void test_init_validation(void)
{
    joystick_acq_config_t cfg;
    joystick_acq_t a;
    setup(0, 0, 0);
    cfg = make_cfg();
    memset(&a, 0, sizeof a);
    CHECK(joystick_acq_init(NULL, &cfg) == JOYSTICK_ACQ_ERR_ARG);
    CHECK(joystick_acq_init(&a, NULL) == JOYSTICK_ACQ_ERR_ARG);
    cfg.period_us = 19999u;
    CHECK(joystick_acq_init(&a, &cfg) == JOYSTICK_ACQ_ERR_UNSUPPORTED);
    cfg = make_cfg();
    cfg.stale_limit_us = 100001u;
    CHECK(joystick_acq_init(&a, &cfg) == JOYSTICK_ACQ_ERR_UNSUPPORTED);
    cfg = make_cfg();
    cfg.now_us = NULL;
    CHECK(joystick_acq_init(&a, &cfg) == JOYSTICK_ACQ_ERR_ARG);
    g_dev.addr7 = 0x47u;
    cfg = make_cfg();
    CHECK(joystick_acq_init(&a, &cfg) == JOYSTICK_ACQ_ERR_ARG);
    g_dev.addr7 = 0x48u;
    CHECK(joystick_acq_init(&g_acq, &cfg) == JOYSTICK_ACQ_ERR_STATE); /* re-init */
    CHECK(g_acq.channel_deadline_us == 12326u); /* ceil(2e6/860)+10000 */
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_STOPPED);
    CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_OK);
    CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_ERR_STATE); /* from IDLE */
    CHECK(g_transfers == 0u);
}

static void test_happy_signed_order(void)
{
    static const unsigned expect_transfers[8] = {3u, 2u, 2u, 2u, 3u, 2u, 2u, 2u};
    joystick_acq_pair_t p;
    int64_t due = 0;
    unsigned i;
    setup(1000, 50, 1);
    push_pair(0x80u, 0x00u, 0x7Fu, 0xFFu);
    for (i = 0u; i < 8u; ++i) {
        unsigned before = g_transfers;
        joystick_acq_step_t r = joystick_acq_step(&g_acq);
        CHECK(r == (i < 7u ? JOYSTICK_ACQ_STEP_WORKING : JOYSTICK_ACQ_STEP_PAIR_PUBLISHED));
        CHECK(g_transfers - before == expect_transfers[i]);
        if (i < 7u) {
            p = pair_at(g_clk);
            CHECK(!p.valid && p.sequence == 0u && p.x_code == 0); /* no partial publish */
        }
    }
    script_done();
    p = pair_at(g_clk);
    CHECK(p.valid && p.sequence == 1u);
    CHECK(p.x_code == -32768 && p.y_code == 32767);
    CHECK(p.x_start_us == 1000 && p.x_done_us == 1450);
    CHECK(p.y_start_us == 1450 && p.y_done_us == 1900);
    CHECK(p.age_us == 900);
    CHECK(joystick_acq_next_due_us(&g_acq, &due) && due == 21000);
    {
        unsigned before = g_transfers;
        CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_NOT_DUE);
        CHECK(g_transfers == before);
    }
    g_clk = 21000; /* due at equality */
    push_pair(0x12u, 0x34u, 0xFFu, 0xFEu);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    script_done();
    p = pair_at(g_clk);
    CHECK(p.valid && p.sequence == 2u && p.x_code == 4660 && p.y_code == -2);
}

static void test_not_ready_then_ready(void)
{
    unsigned steps = 0u;
    setup(0, 10, 1);
    push_start(0);
    push_verify(0);
    push_poll(0, 0);
    push_poll(0, 0);
    push_poll(0, 1);
    push_result(0x00u, 0x01u, ADS1115_BUS_OK);
    push_channel(1, 0xFFu, 0xFFu);
    CHECK(run(30u, &steps) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    CHECK(steps == 10u);
    script_done();
    CHECK(pair_at(g_clk).x_code == 1 && pair_at(g_clk).y_code == -1);
}

static void test_config_mismatch(void)
{
    unsigned before;
    setup(0, 10, 1);
    push_start(0);
    push(0, 0x01u, 0, 0, 1u, ADS1115_BUS_OK);
    push(1, 0x53u, 0xE3u, 0, 2u, ADS1115_BUS_OK); /* AIN1 MUX read back for X */
    CHECK(run(10u, NULL) == JOYSTICK_ACQ_STEP_FAULTED);
    script_done();
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CONFIG_MISMATCH);
    CHECK(g_acq.fault_config_raw == 0x53E3u);
    CHECK(g_acq.fault_axis == JOYSTICK_ACQ_AXIS_X);
    CHECK(!pair_at(g_clk).valid);
    before = g_transfers;
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED);
    CHECK(g_transfers == before); /* no silent retry */
}

static void test_busy_start(void)
{
    setup(0, 10, 1);
    push(0, 0x01u, 0, 0, 1u, ADS1115_BUS_OK);
    push(1, 0x43u, 0xE3u, 0, 2u, ADS1115_BUS_OK); /* OS=0: conversion running */
    CHECK(run(5u, NULL) == JOYSTICK_ACQ_STEP_FAULTED);
    script_done(); /* no config write was issued */
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_DRIVER);
    CHECK(g_acq.fault_driver_status == ADS1115_ERR_BUSY);
}

static void test_x_ok_y_fail_no_mixing(void)
{
    joystick_acq_pair_t p;
    unsigned i;
    setup(0, 50, 1);
    push_pair(0x01u, 0x00u, 0x02u, 0x00u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    g_clk = 20000;
    push_channel(0, 0x03u, 0x00u);
    push_start(1);
    push_verify(1);
    push_poll(1, 1);
    push_result(0x04u, 0x00u, ADS1115_BUS_NACK);
    for (i = 0u; i < 4u; ++i) {
        CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_WORKING);
    }
    p = pair_at(g_clk); /* JA-D1: previous complete pair, never new X */
    CHECK(p.valid && p.sequence == 1u && p.x_code == 256 && p.y_code == 512);
    CHECK(run(10u, NULL) == JOYSTICK_ACQ_STEP_FAULTED);
    script_done();
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_DRIVER && g_acq.fault_axis == JOYSTICK_ACQ_AXIS_Y);
    CHECK(g_acq.fault_driver_status == ADS1115_ERR_NACK);
    p = pair_at(g_clk);
    CHECK(!p.valid && p.sequence == 0u && p.x_code == 0 && p.y_code == 0);
    CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_OK);
    push_pair(0x05u, 0x00u, 0x06u, 0x00u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    script_done();
    p = pair_at(g_clk);
    CHECK(p.valid && p.sequence == 2u && p.x_code == 1280 && p.y_code == 1536);
}

static void test_deadlines(void)
{
    unsigned before;
    /* a) readiness seen but group ends exactly at deadline -> DEADLINE */
    setup(0, 0, 1);
    push_start(0);
    push_verify(0);
    push_poll(0, 1);
    last_adv(12326);
    CHECK(run(10u, NULL) == JOYSTICK_ACQ_STEP_FAULTED);
    script_done();
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_DEADLINE);
    CHECK(g_acq.fault_driver_status == ADS1115_ERR_TIMEOUT);
    CHECK(!pair_at(g_clk).valid);

    /* b) result at deadline - 1 accepted */
    setup(0, 0, 1);
    push_start(0);
    push_verify(0);
    push_poll(0, 1);
    last_adv(12325);
    push_result(0x00u, 0x07u, ADS1115_BUS_OK);
    g_adv = 1;
    push_channel(1, 0x00u, 0x08u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    script_done();
    CHECK(pair_at(g_clk).x_code == 7 && pair_at(g_clk).x_done_us == 12325);

    /* c) late start of a group: no transfer issued at/after expiry */
    setup(0, 0, 1);
    push_start(0);
    push_verify(0);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_WORKING);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_WORKING);
    g_clk = 12326;
    before = g_transfers;
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED);
    CHECK(g_transfers == before);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_DEADLINE);

    /* d) late result read: value discarded, nothing published */
    setup(0, 1, 1);
    push_start(0);
    push_verify(0);
    push_poll(0, 1);
    push_result(0x12u, 0x34u, ADS1115_BUS_OK);
    last_adv(12326);
    CHECK(run(10u, NULL) == JOYSTICK_ACQ_STEP_FAULTED);
    script_done();
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_DEADLINE && g_acq.last_sequence == 0u);
    CHECK(!pair_at(g_clk).valid);
}

static void test_poll_guard(int64_t adv, joystick_acq_fault_t expect, ads1115_status_t st)
{
    unsigned i;
    setup(5000, adv, 1);
    push_start(0);
    push_verify(0);
    for (i = 0u; i < JOYSTICK_ACQ_MAX_READY_POLLS; ++i) {
        push_poll(0, 0);
    }
    CHECK(run(JOYSTICK_ACQ_MAX_READY_POLLS + 10u, NULL) == JOYSTICK_ACQ_STEP_FAULTED);
    script_done();
    CHECK(g_acq.fault == expect && g_acq.fault_driver_status == st);
}

static void test_clock_faults(void)
{
    unsigned before;
    /* frozen clock with immediate readiness: zero-time conversion rejected */
    setup(5000, 0, 1);
    push_channel(0, 0x00u, 0x01u);
    CHECK(run(10u, NULL) == JOYSTICK_ACQ_STEP_FAULTED);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CLOCK_FROZEN);

    /* reversed between steps */
    setup(1000, 50, 1);
    push_pair(0x01u, 0x00u, 0x01u, 0x00u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    g_clk = 1899;
    before = g_transfers;
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED);
    CHECK(g_transfers == before);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CLOCK_REVERSED);
    CHECK(!pair_at(1899).valid);
    CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_OK); /* baseline retained */
    CHECK(g_acq.state == JOYSTICK_ACQ_STATE_FAULT);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CLOCK_REVERSED);
    g_clk = 30000;
    CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_OK);
    CHECK(g_acq.state == JOYSTICK_ACQ_STATE_IDLE);

    /* reversed mid-acquisition (after group) */
    setup(1000, 0, 1);
    push_start(0);
    last_adv(-1);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CLOCK_REVERSED);

    /* negative */
    setup(-5, 0, 1);
    CHECK(g_acq.state == JOYSTICK_ACQ_STATE_FAULT);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CLOCK_NEGATIVE);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED && g_transfers == 0u);

    /* source failure */
    setup(0, 0, 1);
    g_clk_fail = 1;
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED && g_transfers == 0u);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CLOCK_SOURCE);
}

static void test_low32_rollover(void)
{
    const int64_t base = (int64_t)0x100000000LL - 300;
    joystick_acq_pair_t p;
    setup(base, 50, 1);
    push_pair(0x00u, 0x10u, 0x00u, 0x20u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    script_done();
    p = pair_at(g_clk);
    CHECK(p.valid && p.x_start_us == base && p.y_done_us == (int64_t)0x100000000LL + 600);
    CHECK(p.age_us == 900);
    CHECK(g_dev.bus.now_us(NULL) == 600u); /* core low-32 view wrapped */
}

static void test_stale_boundary(void)
{
    setup(1000, 50, 1);
    push_pair(0x00u, 0x01u, 0x00u, 0x02u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    CHECK(pair_at(101000).valid && pair_at(101000).age_us == 100000);
    CHECK(!pair_at(101001).valid); /* age > 100 ms stale */
    CHECK(g_acq.state == JOYSTICK_ACQ_STATE_IDLE); /* stale is not a fault */
    CHECK(!pair_at(100999).valid); /* query clock reversed */
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_CLOCK_REVERSED);
}

static void test_abort_restart(void)
{
    unsigned before;
    setup(0, 50, 1);
    push_pair(0x00u, 0x01u, 0x00u, 0x02u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    g_clk = 20000;
    push_start(0);
    push_verify(0);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_WORKING);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_WORKING);
    CHECK(joystick_acq_abort(&g_acq) == JOYSTICK_ACQ_OK);
    CHECK(g_acq.state == JOYSTICK_ACQ_STATE_STOPPED && g_acq.polls == 0u);
    CHECK(!pair_at(g_clk).valid);
    before = g_transfers;
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_STOPPED);
    CHECK(g_transfers == before);
    CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_OK);
    push_pair(0x00u, 0x03u, 0x00u, 0x04u); /* starts again from checked start */
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    script_done();
    CHECK(pair_at(g_clk).sequence == 2u && pair_at(g_clk).x_code == 3);
}

static void test_schedule_skip(void)
{
    int64_t due = 0;
    unsigned before;
    setup(1000, 50, 1);
    push_pair(0x00u, 0x01u, 0x00u, 0x02u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    g_clk = 21000 + 3 * 20000 + 5000;
    push_pair(0x00u, 0x05u, 0x00u, 0x06u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    script_done();
    CHECK(g_acq.skipped_periods == 3u);
    CHECK(joystick_acq_next_due_us(&g_acq, &due) && due == 101000);
    CHECK(pair_at(g_clk).x_start_us == 86000); /* no replayed backlog */
    before = g_transfers;
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_NOT_DUE);
    CHECK(g_transfers == before);
}

static void test_exhaustion(void)
{
    joystick_acq_pair_t p;
    setup(INT64_MAX - 10000, 50, 1);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED);
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_SCHEDULE_EXHAUSTED && g_transfers == 0u);

    setup(0, 50, 1);
    g_acq.last_sequence = UINT32_MAX - 1u; /* white-box state injection */
    push_pair(0x00u, 0x01u, 0x00u, 0x02u);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    p = pair_at(g_clk);
    CHECK(p.valid && p.sequence == UINT32_MAX);
    g_clk = 20000;
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED);
    script_done(); /* no transfer for the unidentifiable pair */
    CHECK(g_acq.fault == JOYSTICK_ACQ_FAULT_SEQUENCE_EXHAUSTED);
    CHECK(!pair_at(g_clk).valid);
    CHECK(joystick_acq_restart(&g_acq) == JOYSTICK_ACQ_ERR_STATE);
}

/* Explicit SYNTHETIC calibration fixture, never saved as hardware settings.
 * Exercise actual downstream consumer with valid, stale, failed and disabled
 * acquisition snapshots. No HID or motion emitted. */
static void test_axes_handoff(void)
{
    const controller_axes_config cfg = {
        {-1000, 0, 1000, 100, 200}, {-1000, 0, 1000, 100, 200}, 100u
    };
    controller_axes_state axes = {0};
    controller_axes_output out = {0};
    joystick_acq_pair_t p;
    int64_t due = -1;
    setup(1000, 50, 1);
    push_pair(0x01u, 0xF4u, 0xFEu, 0x0Cu); /* +500, -500 */
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_WORKING);
    CHECK(!joystick_acq_next_due_us(&g_acq, &due) && due == 0);
    CHECK(run(20u, NULL) == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED);
    p = pair_at(g_clk);
    CHECK(controller_axes_update(&cfg, &axes, p.x_code, p.y_code,
        (uint32_t)(p.age_us / 1000), p.valid, true, &out) == CONTROLLER_AXES_OK);
    CHECK(out.x == 5000 && out.y == -5000);
    CHECK(controller_axes_update(&cfg, &axes, p.x_code, p.y_code,
        0u, p.valid, false, &out) == CONTROLLER_AXES_DISABLED);
    CHECK(out.x == 0 && out.y == 0);
    p = pair_at(101001); /* >100ms from X start; even sub-ms excess invalidates */
    CHECK(!p.valid);
    CHECK(controller_axes_update(&cfg, &axes, p.x_code, p.y_code,
        0u, p.valid, true, &out) == CONTROLLER_AXES_INVALID_PAIR);
    CHECK(out.x == 0 && out.y == 0);
    g_clk = 102000;
    push(0, 0x01u, 0, 0, 1u, ADS1115_BUS_ERROR);
    CHECK(joystick_acq_step(&g_acq) == JOYSTICK_ACQ_STEP_FAULTED);
    p = pair_at(g_clk);
    CHECK(controller_axes_update(&cfg, &axes, p.x_code, p.y_code,
        0u, p.valid, true, &out) == CONTROLLER_AXES_INVALID_PAIR);
    CHECK(out.x == 0 && out.y == 0);
    script_done();
}

int main(void)
{
    test_init_validation();
    test_happy_signed_order();
    test_not_ready_then_ready();
    test_config_mismatch();
    test_busy_start();
    test_x_ok_y_fail_no_mixing();
    test_deadlines();
    test_poll_guard(0, JOYSTICK_ACQ_FAULT_CLOCK_FROZEN, ADS1115_ERR_CLOCK);
    test_poll_guard(1, JOYSTICK_ACQ_FAULT_POLL_LIMIT, ADS1115_ERR_POLL_LIMIT);
    test_clock_faults();
    test_low32_rollover();
    test_stale_boundary();
    test_abort_restart();
    test_schedule_skip();
    test_exhaustion();
    test_axes_handoff();
    printf("joystick_acquisition: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
