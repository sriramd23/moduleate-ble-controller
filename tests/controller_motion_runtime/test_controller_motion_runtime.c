/*
 * test_controller_motion_runtime.c - MOTION-PREVIEW-20OCT native tests.
 *
 * Links the REAL runtime_snapshot policy, controller_axes and controller_motion
 * cores, and (for the boot-held case) the real input_pipeline with its
 * button/encoder cores. Every profile below except the compiled
 * MOTION_PROFILE_INITIALIZER is a SYNTHETIC TEST FIXTURE: it is not
 * calibration, tuning or orientation of any physical joystick. A pass is a
 * native synthetic software result only.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "controller_axes.h"
#include "controller_motion.h"
#include "input_pipeline.h"
#include "motion_profile.h"
#include "runtime_motion.h"
#include "runtime_snapshot.h"

static int g_checks;
static int g_failures;

static void check_eq(long long got, long long want, const char *expr, int line)
{
    ++g_checks;
    if (got != want) {
        ++g_failures;
        printf("FAIL line %d: %s = %lld, want %lld\n", line, expr, got, want);
    }
}
#define EQ(a, b) check_eq((long long)(a), (long long)(b), #a, __LINE__)

#define T0 1000000 /* synthetic consumer time base, us */

/* SYNTHETIC TEST FIXTURE (not calibration). X spans 12000 counts each side of
 * centre; Y spans 10000 below and 14000 above. Speeds etc. equal the
 * provisional preview design values. */
static rm_profile_t fixture(void)
{
    rm_profile_t p;
    memset(&p, 0, sizeof p);
    p.calibration_valid = true;
    p.mapping_valid = true;
    p.axes.x.minimum = 1000;
    p.axes.x.centre = 13000;
    p.axes.x.maximum = 25000;
    p.axes.x.exit_deadzone = 700u;
    p.axes.x.enter_deadzone = 1000u;
    p.axes.y.minimum = 2000;
    p.axes.y.centre = 12000;
    p.axes.y.maximum = 26000;
    p.axes.y.exit_deadzone = 700u;
    p.axes.y.enter_deadzone = 1000u;
    p.axes.maximum_age_ms = 100u;
    p.motion.x_max_counts_per_second = 300u;
    p.motion.y_max_counts_per_second = 300u;
    p.motion.max_delta_per_update = 30u;
    p.motion.maximum_interval_ms = 100u;
    return p;
}

typedef struct {
    rm_state_t st;
    rm_profile_t prof;
    rt_axis_snapshot_t ax;
    rt_digital_snapshot_t dg;
    rm_output_t out;
} rig_t;

static void rig_init(rig_t *r)
{
    memset(r, 0, sizeof *r);
    rm_init(&r->st);
    r->prof = fixture();
}

/* A complete, consistent, fault-free pair: x then y conversion, 1 ms each. */
static void set_pair(rig_t *r, uint32_t seq, int16_t x, int16_t y, int64_t x_start)
{
    r->ax.magic = RT_AXIS_MAGIC;
    r->ax.owner_state = RT_OWNER_RUNNING;
    r->ax.engine_state = (uint8_t)JOYSTICK_ACQ_STATE_IDLE;
    r->ax.pair_valid = true;
    r->ax.sequence = seq;
    r->ax.x_code = x;
    r->ax.y_code = y;
    r->ax.x_start_us = x_start;
    r->ax.x_done_us = x_start + 1000;
    r->ax.y_start_us = x_start + 1000;
    r->ax.y_done_us = x_start + 2000;
    r->ax.published_us = x_start + 2000;
}

static void set_digital(rig_t *r, int64_t sample_us, bool enable)
{
    r->dg.magic = RT_DIGITAL_MAGIC;
    r->dg.owner_state = RT_OWNER_RUNNING;
    r->dg.gpio_valid = true;
    r->dg.step_status = (int32_t)INPUT_PIPELINE_OK;
    r->dg.sample_us = sample_us;
    r->dg.movement_enable = enable;
}

static rm_status_t run(rig_t *r, int64_t now)
{
    return rm_step(&r->st, &r->prof, &r->ax, true, &r->dg, true, now, &r->out);
}

/* Heartbeat and digital sample both at now (pair times unchanged). */
static rm_status_t live(rig_t *r, int64_t now)
{
    if (now >= r->ax.y_done_us) {
        r->ax.published_us = now;
    }
    set_digital(r, now, true);
    return run(r, now);
}

static void expect_neutral(const rig_t *r, int line)
{
    check_eq(r->out.dx, 0, "dx neutral", line);
    check_eq(r->out.dy, 0, "dy neutral", line);
    check_eq(r->out.norm_x, 0, "norm_x neutral", line);
    check_eq(r->out.norm_y, 0, "norm_y neutral", line);
}

static void expect_reset(const rig_t *r, int line)
{
    check_eq(r->st.have_baseline, 0, "have_baseline", line);
    check_eq(r->st.residue_us, 0, "residue_us", line);
    check_eq(r->st.motion.x_remainder, 0, "x_remainder", line);
    check_eq(r->st.motion.y_remainder, 0, "y_remainder", line);
    check_eq(r->st.axes.x_direction, 0, "axes x_direction", line);
    check_eq(r->st.axes.y_direction, 0, "axes y_direction", line);
}

/* ------------------------------------------------------------------------ */

static void test_unavailable_profile(void)
{
    rig_t r;
    const rm_profile_t compiled = {0}; /* explicitly unavailable test fixture */
    int i;

    rig_init(&r);
    r.prof = compiled;
    EQ(rm_profile_check(&compiled), RM_STATUS_UNCALIBRATED);
    set_pair(&r, 1u, 25000, 26000, T0 - 3000);
    for (i = 0; i < 4; ++i) {
        EQ(live(&r, T0 + i * 20000), RM_STATUS_UNCALIBRATED);
        expect_neutral(&r, __LINE__);
        expect_reset(&r, __LINE__);
        EQ(r.out.calibration_valid, 0);
        EQ(r.out.mapping_valid, 0);
        EQ(r.out.eval.combined_enable, 1); /* inputs fresh; profile is the gate */
        EQ(r.out.axes_result, RM_NOT_RUN);
        EQ(r.out.motion_result, RM_NOT_RUN);
    }
    /* Calibration flag alone is not enough: mapping is separately required. */
    r.prof.calibration_valid = true;
    EQ(live(&r, T0 + 100000), RM_STATUS_MAPPING_UNREVIEWED);
    expect_neutral(&r, __LINE__);
    /* Even with both flags forced, the zero placeholders are not usable. */
    r.prof.mapping_valid = true;
    EQ(rm_profile_check(&r.prof), RM_STATUS_CONFIG_INVALID);
    EQ(live(&r, T0 + 120000), RM_STATUS_CONFIG_INVALID);
    expect_neutral(&r, __LINE__);
    EQ(rm_profile_check(NULL), RM_STATUS_INVALID_ARGUMENT);
}

static void test_malformed_config(void)
{
    enum { N = 14 };
    int i;
    for (i = 0; i < N; ++i) {
        rig_t r;
        rig_init(&r);
        set_pair(&r, 1u, 19000, 7000, T0 - 3000);
        EQ(live(&r, T0), RM_STATUS_BASELINE);
        switch (i) {
        case 0: r.prof.axes.x.minimum = r.prof.axes.x.centre; break;
        case 1: r.prof.axes.x.maximum = r.prof.axes.x.centre; break;
        case 2: r.prof.axes.y.minimum = 13000; break; /* above centre */
        case 3: r.prof.axes.y.exit_deadzone = r.prof.axes.y.enter_deadzone; break;
        case 4: r.prof.axes.x.enter_deadzone = 10000u; break;
        case 5: r.prof.axes.maximum_age_ms = 99u; break;
        case 6: r.prof.axes.maximum_age_ms = 101u; break;
        case 7: r.prof.axes.maximum_age_ms = 0u; break;
        case 8: r.prof.motion.x_max_counts_per_second = 0u; break;
        case 9: r.prof.motion.y_max_counts_per_second = 0u; break;
        case 10: r.prof.motion.max_delta_per_update = 0u; break;
        case 11: r.prof.motion.max_delta_per_update = 32768u; break;
        case 12: r.prof.motion.maximum_interval_ms = 0u; break;
        default: r.prof.axes.x.centre = INT16_MIN; break; /* minimum > centre */
        }
        EQ(rm_profile_check(&r.prof), RM_STATUS_CONFIG_INVALID);
        EQ(live(&r, T0 + 20000), RM_STATUS_CONFIG_INVALID);
        expect_neutral(&r, __LINE__);
        expect_reset(&r, __LINE__);
    }
}

static void test_first_step_numeric(void)
{
    rig_t r;
    rig_init(&r);
    /* x: (19000-13000)*10000/12000 = 5000; y: (7000-12000)*10000/10000 = -5000 */
    set_pair(&r, 7u, 19000, 7000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    expect_neutral(&r, __LINE__);
    EQ(r.st.have_baseline, 1);
    EQ(r.out.motion_result, RM_NOT_RUN);
    /* 20 ms: 5000*300*20 = 30000000 -> 3 counts, remainder 0. */
    EQ(live(&r, T0 + 20000), RM_STATUS_OK);
    EQ(r.out.norm_x, 5000);
    EQ(r.out.norm_y, -5000);
    EQ(r.out.dx, 3);
    EQ(r.out.dy, -3);
    EQ(r.out.elapsed_ms, 20);
    EQ(r.out.sequence, 7);
    EQ(r.out.preview_sink_ready, 1);
    EQ(r.out.axes_result, CONTROLLER_AXES_OK);
    EQ(r.out.motion_result, CONTROLLER_MOTION_OK);
    /* (14200-13000)*10000/12000 = 1000: an ACTIVE axis stays active above
     * exit 700 (hysteresis); 1000*300*20 = 6e6 -> 0, fraction kept. */
    set_pair(&r, 8u, 14200, 12000, T0 + 15000);
    EQ(live(&r, T0 + 40000), RM_STATUS_OK);
    EQ(r.out.norm_x, 1000);
    EQ(r.out.dx, 0);
    EQ(r.out.dy, 0);
    EQ(r.st.motion.x_remainder, 6000000);
    /* (13840-13000)*10000/12000 = 700 <= exit: neutral, fraction dropped. */
    set_pair(&r, 9u, 13840, 12000, T0 + 35000);
    EQ(live(&r, T0 + 60000), RM_STATUS_OK);
    EQ(r.out.norm_x, 0);
    EQ(r.out.dx, 0);
    EQ(r.st.motion.x_remainder, 0);
    /* Inactive axis at 1000 is not > enter 1000: stays neutral. */
    set_pair(&r, 10u, 14200, 12000, T0 + 55000);
    EQ(live(&r, T0 + 80000), RM_STATUS_OK);
    EQ(r.out.norm_x, 0);
    EQ(r.out.dx, 0);
}

static void test_axis_age_strict(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 3u, 19000, 12000, T0);
    EQ(live(&r, T0 + 60000), RM_STATUS_BASELINE);
    /* Age exactly 100000 us is fresh: 40 ms -> 5000*300*40 = 60e6 -> 6. */
    EQ(live(&r, T0 + 100000), RM_STATUS_OK);
    EQ(r.out.eval.axis_age_us, 100000);
    EQ(r.out.dx, 6);
    /* 100001 us is stale even though floor ms (100) would pass the axes core. */
    EQ(live(&r, T0 + 100001), RM_STATUS_AXIS_NOT_FRESH);
    EQ(r.out.eval.axis, RT_CLASS_STALE);
    EQ(r.out.eval.axis_age_us, 100001);
    EQ(r.out.axes_result, RM_NOT_RUN);
    expect_neutral(&r, __LINE__);
    expect_reset(&r, __LINE__);
    /* A new fresh pair needs a new baseline: no movement for the stale gap. */
    set_pair(&r, 4u, 19000, 12000, T0 + 110000);
    EQ(live(&r, T0 + 115000), RM_STATUS_BASELINE);
    expect_neutral(&r, __LINE__);
}

static void test_digital_stale(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 1u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    r.ax.published_us = T0 + 20000;
    set_digital(&r, T0, true); /* 20000 us old: fresh */
    EQ(run(&r, T0 + 20000), RM_STATUS_OK);
    EQ(r.out.dx, 3);
    r.ax.published_us = T0 + 40001;
    set_digital(&r, T0 + 20000, true); /* 20001 us old: stale */
    EQ(run(&r, T0 + 40001), RM_STATUS_DIGITAL_NOT_FRESH);
    EQ(r.out.eval.digital, RT_CLASS_STALE);
    expect_neutral(&r, __LINE__);
    expect_reset(&r, __LINE__);
    /* Absent digital mailbox. */
    EQ(rm_step(&r.st, &r.prof, &r.ax, true, &r.dg, false, T0 + 40001, &r.out),
       RM_STATUS_DIGITAL_NOT_FRESH);
    EQ(r.out.eval.digital, RT_CLASS_ABSENT);
    /* Absent axis mailbox with fresh enabled digital. */
    set_digital(&r, T0 + 40001, true);
    EQ(rm_step(&r.st, &r.prof, &r.ax, false, &r.dg, true, T0 + 40001, &r.out),
       RM_STATUS_AXIS_NOT_FRESH);
    EQ(r.out.eval.axis, RT_CLASS_ABSENT);
}

/* Real input_pipeline: ENABLE held from boot never enables movement until it
 * is released and pressed again. Pipeline timings here are the existing
 * runtime design values, used as a fixture. */
static void test_boot_held_enable(void)
{
    const input_pipeline_config cfg = {
        .button = {.press_ms = 10u, .release_ms = 10u, .maximum_gap_ms = 20u},
        .encoder = {.transitions_per_step = 4u, .invert = 0u},
    };
    const uint8_t enable_bit = (uint8_t)(1u << INPUT_PIPELINE_BIT_ENABLE);
    input_pipeline p;
    input_pipeline_status pst;
    rig_t r;
    int64_t ms;

    rig_init(&r);
    EQ(input_pipeline_init(&p, &cfg), INPUT_PIPELINE_OK);
    set_pair(&r, 1u, 25000, 12000, T0 - 3000);
    for (ms = 1000; ms < 1050; ++ms) { /* held from boot */
        pst = input_pipeline_step(&p, ms, true, enable_bit);
        rt_digital_fill_from_pipeline(&r.dg, &p, pst, true, ms * 1000);
        r.ax.published_us = ms * 1000;
        EQ(run(&r, ms * 1000), RM_STATUS_DISABLED);
        expect_neutral(&r, __LINE__);
    }
    EQ(r.dg.movement_enable, 0);
    EQ(r.dg.armed_mask & enable_bit, 0); /* held from boot: never armed */
    EQ(r.dg.raw_mask & enable_bit, enable_bit);
    for (; ms < 1070; ++ms) { /* release: arms */
        pst = input_pipeline_step(&p, ms, true, 0u);
        rt_digital_fill_from_pipeline(&r.dg, &p, pst, true, ms * 1000);
        r.ax.published_us = ms * 1000;
        EQ(run(&r, ms * 1000), RM_STATUS_DISABLED);
    }
    set_pair(&r, 2u, 25000, 12000, 1068000);
    for (; ms < 1095; ++ms) { /* deliberate press */
        pst = input_pipeline_step(&p, ms, true, enable_bit);
        rt_digital_fill_from_pipeline(&r.dg, &p, pst, true, ms * 1000);
        r.ax.published_us = ms * 1000;
        (void)run(&r, ms * 1000);
    }
    EQ(r.dg.movement_enable, 1);
    /* The step at which enable first became true was a BASELINE; the last
     * step (1 ms after the previous) is OK with 10000*300*1 = 3e6 -> 0. */
    EQ(r.out.status, RM_STATUS_OK);
    EQ(r.out.norm_x, 10000);
    EQ(r.out.elapsed_ms, 1);
}

static void test_release_clears_fraction(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 1u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    /* 13 ms: 5000*300*13 = 19.5e6 -> 1, remainder 9.5e6. */
    EQ(live(&r, T0 + 13000), RM_STATUS_OK);
    EQ(r.out.dx, 1);
    EQ(r.st.motion.x_remainder, 9500000);
    /* ENABLE released while deflected. */
    r.ax.published_us = T0 + 14000;
    set_digital(&r, T0 + 14000, false);
    EQ(run(&r, T0 + 14000), RM_STATUS_DISABLED);
    expect_neutral(&r, __LINE__);
    expect_reset(&r, __LINE__);
    EQ(live(&r, T0 + 15000), RM_STATUS_BASELINE);
    /* 1 ms: 1.5e6 -> 0. With the old fraction it would have been 11e6 -> 1. */
    EQ(live(&r, T0 + 16000), RM_STATUS_OK);
    EQ(r.out.dx, 0);
    EQ(r.out.elapsed_ms, 1);
    EQ(r.st.motion.x_remainder, 1500000);
}

static void test_held_pair_and_duplicate_time(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 9u, 19000, 12000, T0);
    EQ(live(&r, T0 + 5000), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 25000), RM_STATUS_OK);
    EQ(r.out.dx, 3);
    /* Same (held) pair, later consumer time: new elapsed time only. */
    EQ(live(&r, T0 + 45000), RM_STATUS_OK);
    EQ(r.out.dx, 3);
    EQ(r.out.sequence, 9);
    /* Same consumer timestamp again: no duplicate movement, state unchanged. */
    EQ(live(&r, T0 + 45000), RM_STATUS_DUPLICATE_TIME);
    expect_neutral(&r, __LINE__);
    EQ(r.st.have_baseline, 1);
    EQ(r.st.last_us, T0 + 45000);
    EQ(r.st.axes.x_direction, 1);
    EQ(live(&r, T0 + 65000), RM_STATUS_OK);
    EQ(r.out.dx, 3);
    /* Held pair becomes stale: neutral and reset. */
    EQ(live(&r, T0 + 100001), RM_STATUS_AXIS_NOT_FRESH);
    expect_neutral(&r, __LINE__);
    expect_reset(&r, __LINE__);
}

static void test_sub_ms_progression(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 1u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 500), RM_STATUS_SUB_MS);
    EQ(r.out.dx, 0);
    EQ(r.out.norm_x, 5000); /* normalized shown, no movement */
    EQ(r.st.residue_us, 500);
    EQ(live(&r, T0 + 1000), RM_STATUS_OK);
    EQ(r.out.elapsed_ms, 1);
    EQ(r.out.dx, 0);
    EQ(r.st.motion.x_remainder, 1500000);
    EQ(r.st.residue_us, 0);
    EQ(live(&r, T0 + 1000), RM_STATUS_DUPLICATE_TIME);
    EQ(r.st.motion.x_remainder, 1500000);
    /* 6 ms more: 9e6 + 1.5e6 = 10.5e6 -> 1 (7 ms total * 0.15 = 1.05). */
    EQ(live(&r, T0 + 7000), RM_STATUS_OK);
    EQ(r.out.elapsed_ms, 6);
    EQ(r.out.dx, 1);
    EQ(r.st.motion.x_remainder, 500000);
    EQ(live(&r, T0 + 7400), RM_STATUS_SUB_MS);
    EQ(live(&r, T0 + 7999), RM_STATUS_SUB_MS);
    EQ(r.st.residue_us, 999);
    EQ(live(&r, T0 + 8000), RM_STATUS_OK);
    EQ(r.out.elapsed_ms, 1);
    EQ(r.st.residue_us, 0);
    EQ(r.st.motion.x_remainder, 2000000);
}

static void test_backward_clock(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 1u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 13000), RM_STATUS_OK);
    EQ(r.out.dx, 1);
    EQ(live(&r, T0 + 12000), RM_STATUS_CLOCK_BACKWARD);
    expect_neutral(&r, __LINE__);
    EQ(r.st.have_baseline, 1);
    EQ(r.st.last_us, T0 + 12000);
    EQ(r.st.motion.x_remainder, 0);
    EQ(r.st.axes.x_direction, 0);
    /* Elapsed counted from the new baseline only: 1 ms -> 0, fraction 1.5e6. */
    EQ(live(&r, T0 + 13000), RM_STATUS_OK);
    EQ(r.out.elapsed_ms, 1);
    EQ(r.out.dx, 0);
    EQ(r.st.motion.x_remainder, 1500000);
}

static void test_sequence_discontinuity(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 10u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 13000), RM_STATUS_OK);
    EQ(r.st.motion.x_remainder, 9500000);
    /* Owner restart: lower sequence, newer pair. */
    set_pair(&r, 5u, 19000, 12000, T0 + 10000);
    EQ(live(&r, T0 + 14000), RM_STATUS_SEQUENCE_DISCONTINUITY);
    expect_neutral(&r, __LINE__);
    EQ(r.st.motion.x_remainder, 0);
    EQ(r.st.last_sequence, 5);
    EQ(r.st.last_us, T0 + 14000);
    set_pair(&r, 6u, 19000, 12000, T0 + 12000);
    EQ(live(&r, T0 + 34000), RM_STATUS_OK);
    EQ(r.out.elapsed_ms, 20);
    EQ(r.out.dx, 3);
    /* Same sequence, different pair time: inconsistent epoch. */
    set_pair(&r, 6u, 19000, 12000, T0 + 30000);
    EQ(live(&r, T0 + 40000), RM_STATUS_SEQUENCE_DISCONTINUITY);
    expect_neutral(&r, __LINE__);
    /* Higher sequence whose pair is not newer: rejected as well. */
    EQ(live(&r, T0 + 60000), RM_STATUS_OK);
    set_pair(&r, 7u, 19000, 12000, T0 + 30000);
    EQ(live(&r, T0 + 80000), RM_STATUS_SEQUENCE_DISCONTINUITY);
    expect_neutral(&r, __LINE__);
}

static void test_large_interval_no_catchup(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 1u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    /* Exactly 100 ms accepted: 5000*300*100 = 150e6 -> 15. */
    set_pair(&r, 2u, 19000, 12000, T0 + 97000);
    EQ(live(&r, T0 + 100000), RM_STATUS_OK);
    EQ(r.out.elapsed_ms, 100);
    EQ(r.out.dx, 15);
    /* 100.001 ms gap: reset, re-baseline, neutral. */
    set_pair(&r, 3u, 19000, 12000, T0 + 197000);
    EQ(live(&r, T0 + 200001), RM_STATUS_INTERVAL_EXCEEDED);
    expect_neutral(&r, __LINE__);
    EQ(r.st.last_us, T0 + 200001);
    /* Next step moves only for its own 20 ms. */
    EQ(live(&r, T0 + 220001), RM_STATUS_OK);
    EQ(r.out.elapsed_ms, 20);
    EQ(r.out.dx, 3);
}

static void test_negative_time(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 1u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 13000), RM_STATUS_OK);
    EQ(run(&r, -1), RM_STATUS_CLOCK_INVALID);
    EQ(r.out.eval.axis, RT_CLASS_CLOCK_INVALID);
    expect_neutral(&r, __LINE__);
    expect_reset(&r, __LINE__);
    EQ(run(&r, INT64_MIN), RM_STATUS_CLOCK_INVALID);
    expect_reset(&r, __LINE__);
    EQ(live(&r, T0 + 14000), RM_STATUS_BASELINE);
    expect_neutral(&r, __LINE__);
}

static void test_saturation(void)
{
    rig_t r;
    rig_init(&r);
    /* Raw extremes clamp to +/-10000; inversion applies to normalized values
     * so INT16_MIN is never negated. */
    r.prof.invert_x = true;
    r.prof.invert_y = true;
    set_pair(&r, 1u, INT16_MIN, INT16_MAX, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    set_pair(&r, 2u, INT16_MIN, INT16_MAX, T0 + 97000);
    EQ(live(&r, T0 + 100000), RM_STATUS_OK);
    EQ(r.out.norm_x, 10000);
    EQ(r.out.norm_y, -10000);
    /* 10000*300*100 = 300e6 -> 30 == limit, not clipped. */
    EQ(r.out.dx, 30);
    EQ(r.out.dy, -30);

    /* Clipping fixture: limit 5, 20 ms -> quotient 6 clipped, no backlog. */
    rig_init(&r);
    r.prof.motion.max_delta_per_update = 5u;
    set_pair(&r, 1u, INT16_MAX, INT16_MIN, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 20000), RM_STATUS_OK);
    EQ(r.out.dx, 5);
    EQ(r.out.dy, -5);
    EQ(r.st.motion.x_remainder, 0);
    EQ(live(&r, T0 + 40000), RM_STATUS_OK);
    EQ(r.out.dx, 5);
    EQ(r.out.dy, -5);
}

static void test_swap_and_sign(void)
{
    rig_t r;
    /* Raw channel A0 (x) 19000 -> 5000; A1 (y) 4500 -> -7500. */
    rig_init(&r);
    r.prof.swap_axes = true;
    r.prof.invert_x = true;
    set_pair(&r, 1u, 19000, 4500, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 20000), RM_STATUS_OK);
    EQ(r.out.norm_x, 7500);  /* -(A1) */
    EQ(r.out.norm_y, 5000);  /* +(A0) */
    EQ(r.out.dx, 4);         /* 7500*300*20 = 45e6 -> 4 */
    EQ(r.out.dy, 3);
    EQ(r.st.motion.x_remainder, 5000000);

    /* No swap, invert y only: independent of the x sign. */
    rig_init(&r);
    r.prof.invert_y = true;
    set_pair(&r, 1u, 19000, 4500, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 20000), RM_STATUS_OK);
    EQ(r.out.norm_x, 5000);
    EQ(r.out.norm_y, 7500);
    EQ(r.out.dx, 3);
    EQ(r.out.dy, 4);

    /* Swap without inversion; speeds belong to OUTPUT axes. */
    rig_init(&r);
    r.prof.swap_axes = true;
    r.prof.motion.x_max_counts_per_second = 600u;
    set_pair(&r, 1u, 19000, 4500, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 20000), RM_STATUS_OK);
    EQ(r.out.norm_x, -7500);
    EQ(r.out.norm_y, 5000);
    EQ(r.out.dx, -9); /* -7500*600*20 = -90e6 */
    EQ(r.out.dy, 3);
}

static void test_preview_classify(void)
{
    rm_output_t pv;
    rt_eval_t ev;
    int64_t age = 0;

    memset(&pv, 0, sizeof pv);
    memset(&ev, 0, sizeof ev);
    pv.now_us = T0;
    ev.combined_enable = true;
    EQ(rm_preview_classify(&pv, true, T0 + 40000, &ev, &age), RM_PV_CURRENT);
    EQ(age, 40000);
    EQ(rm_preview_classify(&pv, true, T0 + 40001, &ev, &age), RM_PV_OLD);
    EQ(age, 40001);
    EQ(rm_preview_classify(&pv, true, T0 - 1, &ev, &age), RM_PV_FUTURE);
    EQ(age, -1);
    EQ(rm_preview_classify(&pv, true, -1, &ev, &age), RM_PV_FUTURE);
    EQ(rm_preview_classify(&pv, false, T0, &ev, &age), RM_PV_ABSENT);
    EQ(age, -1);
    ev.combined_enable = false;
    EQ(rm_preview_classify(&pv, true, T0 + 10, &ev, &age), RM_PV_INPUT_NOT_CURRENT);
    EQ(rm_preview_classify(&pv, true, T0 + 10, NULL, &age), RM_PV_INPUT_NOT_CURRENT);
}

static void test_invalid_arguments(void)
{
    rig_t r;
    rig_init(&r);
    set_pair(&r, 1u, 19000, 12000, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(rm_step(&r.st, &r.prof, &r.ax, true, &r.dg, true, T0 + 20000, NULL),
       RM_STATUS_INVALID_ARGUMENT);
    EQ(r.st.have_baseline, 0);
    r.out.dx = 77;
    EQ(rm_step(&r.st, NULL, &r.ax, true, &r.dg, true, T0 + 20000, &r.out),
       RM_STATUS_INVALID_ARGUMENT);
    EQ(r.out.dx, 0);
    EQ(rm_step(&r.st, &r.prof, NULL, true, &r.dg, true, T0 + 20000, &r.out),
       RM_STATUS_INVALID_ARGUMENT);
    /* Corrupt residue is rejected and repaired by reset. */
    EQ(live(&r, T0 + 20000), RM_STATUS_BASELINE);
    r.st.residue_us = 1000u;
    EQ(live(&r, T0 + 40000), RM_STATUS_INVALID_ARGUMENT);
    expect_reset(&r, __LINE__);
    EQ(live(&r, T0 + 60000), RM_STATUS_BASELINE);
}

/* Software wiring check using measured profile constants; injected samples
 * are synthetic and do NOT count as a physical preview trial. */
static void test_compiled_profile(void)
{
    rig_t r;
    rig_init(&r);
    r.prof = (rm_profile_t)MOTION_PROFILE_INITIALIZER;
    EQ(rm_profile_check(&r.prof), RM_STATUS_OK);
    set_pair(&r, 1u, 13195, 13846, T0 - 3000);
    EQ(live(&r, T0), RM_STATUS_BASELINE);
    EQ(live(&r, T0 + 20000), RM_STATUS_OK);
    EQ(r.out.norm_x, 0); EQ(r.out.norm_y, 0);
    EQ(r.out.dx, 0); EQ(r.out.dy, 0);
    /* Right full travel maps to positive output X. */
    set_pair(&r, 2u, 13195, 26458, T0 + 21000);
    EQ(live(&r, T0 + 40000), RM_STATUS_OK);
    EQ(r.out.norm_x, 10000); EQ(r.out.norm_y, 0);
    EQ(r.out.dx, 6); EQ(r.out.dy, 0);
    /* Down full sweep maps to positive output Y. */
    set_pair(&r, 3u, 12, 13846, T0 + 41000);
    EQ(live(&r, T0 + 60000), RM_STATUS_OK);
    EQ(r.out.norm_x, 0); EQ(r.out.norm_y, 10000);
    EQ(r.out.dx, 0); EQ(r.out.dy, 6);
    set_digital(&r, T0 + 80000, false);
    r.ax.published_us = T0 + 80000;
    EQ(run(&r, T0 + 80000), RM_STATUS_DISABLED);
    expect_neutral(&r, __LINE__);
}
int main(void)
{
    test_compiled_profile();
    test_unavailable_profile();
    test_malformed_config();
    test_first_step_numeric();
    test_axis_age_strict();
    test_digital_stale();
    test_boot_held_enable();
    test_release_clears_fraction();
    test_held_pair_and_duplicate_time();
    test_sub_ms_progression();
    test_backward_clock();
    test_sequence_discontinuity();
    test_large_interval_no_catchup();
    test_negative_time();
    test_saturation();
    test_swap_and_sign();
    test_preview_classify();
    test_invalid_arguments();
    printf("controller_motion_runtime: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
