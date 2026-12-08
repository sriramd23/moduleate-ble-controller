/*
 * test_controller_runtime.c - native tests for CONTROLLER-RUNTIME-20OCT.
 *
 * Exercises the REAL pure snapshot policy (runtime_snapshot.c), the REAL
 * joystick acquisition engine and shared ADS1115 core (through a synthetic
 * in-memory ADS1115 register model and synthetic clock), and the REAL input
 * pipeline with button/encoder cores. All inputs are synthetic software test
 * data (evidence origin native_test); nothing here is physical evidence or
 * calibration. RTOS tasks/queues are not exercised natively.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "runtime_snapshot.h"

static int g_checks;
static int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_failures;                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                    \
    } while (0)

/* ---------------- synthetic ADS1115 register model + clock ---------------- */

typedef struct {
    uint8_t ptr;
    uint16_t config;
    int busy_reads;   /* config reads still reporting OS=0 after a start */
    int16_t x, y;
    int fail;         /* nonzero: every transfer returns BUS_ERROR */
    int64_t now;
    int64_t tick;     /* clock advance per engine clock read */
} fake_t;

static ads1115_bus_status_t fake_write(void *ctx, uint8_t addr7, const uint8_t *data, size_t len)
{
    fake_t *f = (fake_t *)ctx;
    (void)addr7;
    if (f->fail) {
        return ADS1115_BUS_ERROR;
    }
    f->ptr = data[0];
    if (len == 3u && f->ptr == 0x01u) {
        uint16_t v = (uint16_t)(((unsigned)data[1] << 8) | data[2]);
        f->config = (uint16_t)(v & 0x7FFFu);
        if ((v & 0x8000u) != 0u) {
            f->busy_reads = 2; /* verify sees busy, first poll not ready */
        }
    }
    return ADS1115_BUS_OK;
}

static ads1115_bus_status_t fake_read(void *ctx, uint8_t addr7, uint8_t *data, size_t len)
{
    fake_t *f = (fake_t *)ctx;
    uint16_t v;
    (void)addr7;
    (void)len;
    if (f->fail) {
        return ADS1115_BUS_ERROR;
    }
    if (f->ptr == 0x01u) {
        v = (uint16_t)(f->config | (f->busy_reads > 0 ? 0u : 0x8000u));
        if (f->busy_reads > 0) {
            --f->busy_reads;
        }
    } else {
        unsigned mux = ((unsigned)f->config >> 12) & 7u;
        v = (uint16_t)(mux == 4u ? f->x : f->y);
    }
    data[0] = (uint8_t)(v >> 8);
    data[1] = (uint8_t)(v & 0xFFu);
    return ADS1115_BUS_OK;
}

static uint32_t fake_now32(void *ctx)
{
    return (uint32_t)((uint64_t)((fake_t *)ctx)->now & 0xFFFFFFFFu);
}

static bool fake_now64(void *ctx, int64_t *now_us)
{
    fake_t *f = (fake_t *)ctx;
    *now_us = f->now;
    f->now += f->tick;
    return true;
}

typedef struct {
    fake_t fake;
    ads1115_dev_t dev;
    joystick_acq_t acq;
} rig_t;

static void rig_init(rig_t *r)
{
    joystick_acq_config_t cfg;

    memset(r, 0, sizeof *r);
    r->fake.config = 0x0583u; /* reset 8583h minus OS (OS reported when idle) */
    r->fake.x = 1234;
    r->fake.y = -321;
    r->fake.now = 1000000;
    r->fake.tick = 50;
    r->dev.bus.write = fake_write;
    r->dev.bus.read = fake_read;
    r->dev.bus.now_us = fake_now32;
    r->dev.bus.ctx = &r->fake;
    r->dev.addr7 = 0x48u;
    cfg.dev = &r->dev;
    cfg.now_us = fake_now64;
    cfg.clock_ctx = &r->fake;
    cfg.period_us = JOYSTICK_ACQ_PERIOD_US;
    cfg.stale_limit_us = JOYSTICK_ACQ_STALE_LIMIT_US;
    CHECK(joystick_acq_init(&r->acq, &cfg) == JOYSTICK_ACQ_OK);
    CHECK(joystick_acq_restart(&r->acq) == JOYSTICK_ACQ_OK);
    CHECK(r->acq.state == JOYSTICK_ACQ_STATE_IDLE);
}

/* Owner-equivalent publication: step result, then get_pair at a fresh read. */
static joystick_acq_step_t rig_step_publish(rig_t *r, rt_axis_snapshot_t *s)
{
    joystick_acq_pair_t pair;
    int64_t now = 0;
    joystick_acq_step_t step = joystick_acq_step(&r->acq);

    if (step == JOYSTICK_ACQ_STEP_PAIR_PUBLISHED) {
        rt_sat_inc_u32(&s->completed_pairs);
    }
    (void)fake_now64(&r->fake, &now);
    (void)joystick_acq_get_pair(&r->acq, now, &pair);
    rt_axis_fill_from_engine(s, &r->acq, &pair, now);
    return step;
}

static void rig_until_pair(rig_t *r, rt_axis_snapshot_t *s)
{
    int guard = 0;
    while (rig_step_publish(r, s) != JOYSTICK_ACQ_STEP_PAIR_PUBLISHED && guard < 64) {
        ++guard;
    }
    CHECK(guard < 64);
}

/* --------------------------------- tests --------------------------------- */

static void test_age_helper(void)
{
    int64_t age = 0;
    CHECK(rt_age_us(INT64_MAX, 0, &age) && age == INT64_MAX);
    CHECK(!rt_age_us(0, INT64_MAX, &age) && age == -1);
    CHECK(!rt_age_us(-1, 0, &age));
    CHECK(!rt_age_us(10, -1, &age));
    CHECK(rt_age_us(5, 5, &age) && age == 0);
    CHECK(!rt_age_us(5, 6, &age));
}

static void test_missing_mailboxes(void)
{
    rt_axis_snapshot_t zero_ax;
    rt_digital_snapshot_t zero_dg;
    rt_eval_t ev;

    rt_evaluate(NULL, false, NULL, false, 1000, &ev);
    CHECK(ev.axis == RT_CLASS_ABSENT && ev.digital == RT_CLASS_ABSENT);
    CHECK(!ev.combined_enable && !ev.digital_enable);
    CHECK(ev.axis_age_us == -1 && ev.digital_age_us == -1);

    /* A zero-filled item is not a sample even when "present". */
    memset(&zero_ax, 0, sizeof zero_ax);
    memset(&zero_dg, 0, sizeof zero_dg);
    rt_evaluate(&zero_ax, true, &zero_dg, true, 1000, &ev);
    CHECK(ev.axis == RT_CLASS_ABSENT && ev.digital == RT_CLASS_ABSENT);
    CHECK(!ev.combined_enable);
}

static void test_axis_real_engine_boundaries(void)
{
    rig_t r;
    rt_axis_snapshot_t s;
    int64_t age = 0;
    int64_t hb = 0;

    memset(&s, 0, sizeof s);
    rig_init(&r);
    rig_until_pair(&r, &s);
    CHECK(s.magic == RT_AXIS_MAGIC && s.pair_valid && s.sequence == 1u);
    CHECK(s.x_code == 1234 && s.y_code == -321);
    CHECK(s.completed_pairs == 1u);
    CHECK(rt_classify_axis(&s, true, s.published_us, &age, &hb) == RT_CLASS_FRESH);
    CHECK(hb == 0 && age == s.published_us - s.x_start_us);

    /* Exact and just-over boundary from the OLDEST point (x_start). */
    CHECK(rt_classify_axis(&s, true, s.x_start_us + 100000, &age, &hb) == RT_CLASS_FRESH);
    CHECK(age == 100000);
    CHECK(rt_classify_axis(&s, true, s.x_start_us + 100001, &age, &hb) == RT_CLASS_STALE);
    CHECK(rt_classify_axis(&s, true, s.x_start_us + 99999, NULL, NULL) == RT_CLASS_FRESH);

    /* Future and negative consumer clocks. */
    CHECK(rt_classify_axis(&s, true, s.published_us - 1, &age, &hb) == RT_CLASS_FUTURE);
    CHECK(age == -1 && hb == -1);
    CHECK(rt_classify_axis(&s, true, -1, NULL, NULL) == RT_CLASS_CLOCK_INVALID);

    /* Heartbeat silence beats a present pair. */
    CHECK(rt_classify_axis(&s, true, s.published_us + 100000, NULL, &hb) == RT_CLASS_STALE);
    CHECK(rt_classify_axis(&s, true, s.published_us + 100001, NULL, &hb) ==
          RT_CLASS_OWNER_SILENT);
}

static void test_axis_old_pair_fresh_heartbeat(void)
{
    rig_t r;
    rt_axis_snapshot_t s;

    memset(&s, 0, sizeof s);
    rig_init(&r);
    rig_until_pair(&r, &s);
    /* Producer still publishing recently, but the pair itself is old. */
    s.published_us = s.x_start_us + 150000;
    CHECK(rt_classify_axis(&s, true, s.published_us + 10, NULL, NULL) == RT_CLASS_STALE);
}

static void test_axis_retained_pair_while_pending(void)
{
    rig_t r;
    rt_axis_snapshot_t s;
    rt_axis_snapshot_t first;
    joystick_acq_step_t step;

    memset(&s, 0, sizeof s);
    rig_init(&r);
    rig_until_pair(&r, &s);
    first = s;

    /* Next period due: one group of the new pair starts. */
    r.fake.now = first.x_start_us + (int64_t)JOYSTICK_ACQ_PERIOD_US;
    step = rig_step_publish(&r, &s);
    CHECK(step == JOYSTICK_ACQ_STEP_WORKING);
    CHECK(s.engine_state != JOYSTICK_ACQ_STATE_IDLE);
    CHECK(s.pair_valid && s.sequence == first.sequence);
    CHECK(s.x_start_us == first.x_start_us && s.y_done_us == first.y_done_us);
    CHECK(s.published_us > first.published_us); /* heartbeat moved, sample time did not */
    CHECK(rt_classify_axis(&s, true, s.published_us, NULL, NULL) == RT_CLASS_FRESH);

    rig_until_pair(&r, &s);
    CHECK(s.sequence == first.sequence + 1u && s.x_start_us > first.x_start_us);
    CHECK(s.completed_pairs == 2u);
}

static void test_axis_fault_invalidates(void)
{
    rig_t r;
    rt_axis_snapshot_t s;
    joystick_acq_step_t step;

    memset(&s, 0, sizeof s);
    rig_init(&r);
    rig_until_pair(&r, &s);
    r.fake.now = s.x_start_us + (int64_t)JOYSTICK_ACQ_PERIOD_US;
    r.fake.fail = 1; /* synthetic native-only transfer failure */
    step = rig_step_publish(&r, &s);
    CHECK(step == JOYSTICK_ACQ_STEP_FAULTED);
    CHECK(!s.pair_valid && s.sequence == 0u && s.x_code == 0 && s.y_code == 0);
    CHECK(s.engine_state == JOYSTICK_ACQ_STATE_FAULT);
    CHECK(s.engine_fault == JOYSTICK_ACQ_FAULT_DRIVER);
    CHECK(rt_classify_axis(&s, true, s.published_us, NULL, NULL) == RT_CLASS_FAULT);
    /* Sticky: no automatic recovery even if the bus recovers. */
    r.fake.fail = 0;
    step = rig_step_publish(&r, &s);
    CHECK(step == JOYSTICK_ACQ_STEP_FAULTED && !s.pair_valid);
}

static void test_axis_malformed_and_init_failed(void)
{
    rig_t r;
    rt_axis_snapshot_t s;
    rt_axis_snapshot_t bad;

    memset(&s, 0, sizeof s);
    rig_init(&r);
    rig_until_pair(&r, &s);
    bad = s;
    bad.x_done_us = bad.x_start_us;
    CHECK(rt_classify_axis(&bad, true, s.published_us, NULL, NULL) == RT_CLASS_MALFORMED);
    bad = s;
    bad.pair_valid = false; /* codes left nonzero: no invented sample allowed */
    CHECK(rt_classify_axis(&bad, true, s.published_us, NULL, NULL) == RT_CLASS_MALFORMED);

    memset(&bad, 0, sizeof bad);
    rt_axis_mark_init_failed(&bad, RT_AXIS_STAGE_ADAPTER_INIT, 4, 5000);
    CHECK(rt_classify_axis(&bad, true, 5000, NULL, NULL) == RT_CLASS_INIT_FAILED);
    CHECK(!bad.pair_valid);
}

/* ----------------------- digital: real pipeline ----------------------- */

#define EN_BIT (1u << INPUT_PIPELINE_BIT_ENABLE)

static const input_pipeline_config k_cfg = {
    .button = {.press_ms = 10u, .release_ms = 10u, .maximum_gap_ms = 20u},
    .encoder = {.transitions_per_step = 4u, .invert = 0u},
};

/* Synthetic fresh axis snapshot in the same consumer clock domain. */
static void fresh_axis(rt_axis_snapshot_t *s, int64_t published_us)
{
    memset(s, 0, sizeof *s);
    s->magic = RT_AXIS_MAGIC;
    s->owner_state = RT_OWNER_RUNNING;
    s->engine_state = JOYSTICK_ACQ_STATE_IDLE;
    s->published_us = published_us;
    s->pair_valid = true;
    s->sequence = 7u;
    s->x_start_us = published_us - 3000;
    s->x_done_us = published_us - 2000;
    s->y_start_us = published_us - 2000;
    s->y_done_us = published_us - 1000;
}

static input_pipeline_status dstep(input_pipeline *p, rt_digital_snapshot_t *d, int64_t us,
                                   uint8_t mask)
{
    input_pipeline_status st = input_pipeline_step(p, us / 1000, true, mask);
    rt_digital_fill_from_pipeline(d, p, st, true, us);
    return st;
}

static void test_digital_enable_policy(void)
{
    input_pipeline p;
    rt_digital_snapshot_t d;
    rt_axis_snapshot_t ax;
    rt_eval_t ev;
    int64_t t = 200500; /* synthetic origin permits a >100ms-old nonnegative sample */
    int i;

    memset(&d, 0, sizeof d);
    CHECK(input_pipeline_init(&p, &k_cfg) == INPUT_PIPELINE_OK);

    /* Boot-held ENABLE with valid XY: blocked (needs release to arm). */
    for (i = 0; i < 40; ++i, t += 1000) {
        (void)dstep(&p, &d, t, EN_BIT);
    }
    fresh_axis(&ax, d.sample_us);
    rt_evaluate(&ax, true, &d, true, d.sample_us, &ev);
    CHECK(ev.axis == RT_CLASS_FRESH && ev.digital == RT_CLASS_FRESH);
    CHECK((d.armed_mask & EN_BIT) == 0u && !d.movement_enable);
    CHECK(!ev.digital_enable && !ev.combined_enable);

    /* Deliberate rearm: release >= 10 ms, then press >= 10 ms. */
    for (i = 0; i < 12; ++i, t += 1000) {
        (void)dstep(&p, &d, t, 0u);
    }
    CHECK((d.armed_mask & EN_BIT) != 0u && !d.movement_enable);
    for (i = 0; i < 12; ++i, t += 1000) {
        (void)dstep(&p, &d, t, EN_BIT);
    }
    CHECK(d.movement_enable && d.press_count[INPUT_PIPELINE_BIT_ENABLE] == 1u);
    fresh_axis(&ax, d.sample_us);
    rt_evaluate(&ax, true, &d, true, d.sample_us, &ev);
    CHECK(ev.digital_enable && ev.combined_enable);

    /* Exact and just-over digital age boundary (sub-ms resolution). */
    fresh_axis(&ax, d.sample_us + 20000);
    rt_evaluate(&ax, true, &d, true, d.sample_us + 20000, &ev);
    CHECK(ev.digital == RT_CLASS_FRESH && ev.digital_age_us == 20000 && ev.combined_enable);
    fresh_axis(&ax, d.sample_us + 20001);
    rt_evaluate(&ax, true, &d, true, d.sample_us + 20001, &ev);
    CHECK(ev.digital == RT_CLASS_STALE && !ev.digital_enable && !ev.combined_enable);
    CHECK(rt_classify_digital(&d, true, d.sample_us - 1, NULL) == RT_CLASS_FUTURE);
    CHECK(rt_classify_digital(&d, true, -5, NULL) == RT_CLASS_CLOCK_INVALID);

    /* Stale axis blocks combined even with digital enable. */
    fresh_axis(&ax, d.sample_us);
    ax.x_start_us = d.sample_us - 100001;
    ax.x_done_us = ax.x_start_us + 1;
    rt_evaluate(&ax, true, &d, true, d.sample_us, &ev);
    CHECK(ev.axis == RT_CLASS_STALE && ev.digital_enable && !ev.combined_enable);

    /* Raw release inhibits at once, before debounce commits the release. */
    (void)dstep(&p, &d, t, 0u);
    t += 1000;
    CHECK(!d.movement_enable && (d.stable_mask & EN_BIT) != 0u);
    fresh_axis(&ax, d.sample_us);
    rt_evaluate(&ax, true, &d, true, d.sample_us, &ev);
    CHECK(ev.digital == RT_CLASS_FRESH && !ev.combined_enable);

    /* Producer fault (gap > 20 ms) invalidates and resets arming. */
    t += 25000;
    CHECK(dstep(&p, &d, t, EN_BIT) == INPUT_PIPELINE_GAP_FAULT);
    CHECK(d.gap_fault_count == 1u && !d.movement_enable);
    fresh_axis(&ax, d.sample_us);
    rt_evaluate(&ax, true, &d, true, d.sample_us, &ev);
    CHECK(ev.digital == RT_CLASS_FAULT && !ev.combined_enable);

    /* Adapter-invalid sample is a fault too. */
    rt_digital_fill_from_pipeline(&d, &p, input_pipeline_step(&p, t / 1000, false, 0u), false,
                                  t);
    CHECK(rt_classify_digital(&d, true, t, NULL) == RT_CLASS_FAULT);

    memset(&d, 0, sizeof d);
    rt_digital_mark_init_failed(&d, RT_DIGITAL_STAGE_GPIO_CONFIGURE, 11, 100);
    CHECK(rt_classify_digital(&d, true, 100, NULL) == RT_CLASS_INIT_FAILED);
}

static void test_adapter_fault_blocks_pair(void)
{
    rt_axis_snapshot_t ax;
    fresh_axis(&ax, 300000);
    CHECK(rt_classify_axis(&ax, true, 300000, NULL, NULL) == RT_CLASS_FRESH);
    ax.adapter_fault = 1u; /* explicit synthetic nonzero adapter fault */
    CHECK(rt_classify_axis(&ax, true, 300000, NULL, NULL) == RT_CLASS_FAULT);
    ax.adapter_fault = 0u;
    ax.bus_status = ADS1115_BUS_ERROR;
    CHECK(rt_classify_axis(&ax, true, 300000, NULL, NULL) == RT_CLASS_FAULT);
    ax.bus_status = ADS1115_BUS_OK;
    ax.sdk_err = -1;
    CHECK(rt_classify_axis(&ax, true, 300000, NULL, NULL) == RT_CLASS_FAULT);
}

int main(void)
{
    test_age_helper();
    test_missing_mailboxes();
    test_axis_real_engine_boundaries();
    test_axis_old_pair_fresh_heartbeat();
    test_axis_retained_pair_while_pending();
    test_axis_fault_invalidates();
    test_axis_malformed_and_init_failed();
    test_digital_enable_policy();
    test_adapter_fault_blocks_pair();
    printf("controller_runtime: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
