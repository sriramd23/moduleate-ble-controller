/*
 * test_input_pipeline.c - INPUT-INTEGRATION-17OCT native glue-policy tests.
 *
 * Synthetic traces only (software-test evidence origin; no physical claim).
 * Drives the application's input_pipeline.c with the REAL shared
 * controller_button / controller_encoder cores; core behaviour itself is
 * covered by tests/controller_native and is not re-modelled here.
 * Configuration mirrors the application: press/release 10 ms, gap 20 ms,
 * encoder 4 transitions per step, invert 0.
 */
#include "input_pipeline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

#define L 0x01u
#define R 0x02u
#define M 0x04u
#define E 0x08u
#define A 0x10u
#define B 0x20u

static const input_pipeline_config cfg = {{10u, 10u, 20u}, {4u, 0u}};
static input_pipeline p;
static int64_t now;

static void start(void)
{
    CHECK(input_pipeline_init(&p, &cfg) == INPUT_PIPELINE_OK);
    now = 1000;
}

static input_pipeline_status at(int64_t t, unsigned mask)
{
    now = t;
    return input_pipeline_step(&p, t, true, (uint8_t)mask);
}

/* n consecutive 1 ms samples of the same mask; each must be accepted. */
static void hold(unsigned mask, int n)
{
    for (int i = 0; i < n; ++i) {
        input_pipeline_status s = at(now + 1, mask);
        CHECK(s == INPUT_PIPELINE_OK);
    }
}

/* Literal A,B levels (1 = active). */
static input_pipeline_status ab(int a, int b)
{
    return at(now + 1, (a ? A : 0u) | (b ? B : 0u));
}

/* All four buttons released long enough to arm. */
static void arm_all(void)
{
    CHECK(at(now, 0u) == INPUT_PIPELINE_RESTARTED);
    hold(0u, 10);
    CHECK(p.armed_mask == 0x0Fu && p.stable_mask == 0u);
}

static void counters_zero(void)
{
    for (int i = 0; i < 4; ++i) {
        CHECK(p.press_count[i] == 0u && p.release_count[i] == 0u);
    }
}

static void test_init_and_arguments(void)
{
    input_pipeline_config bad = cfg;
    input_pipeline zero;
    memset(&zero, 0, sizeof(zero));
    CHECK(input_pipeline_step(&zero, 0, true, 0u) == INPUT_PIPELINE_INVALID_ARGUMENT);
    CHECK(input_pipeline_step(NULL, 0, true, 0u) == INPUT_PIPELINE_INVALID_ARGUMENT);
    CHECK(input_pipeline_init(NULL, &cfg) == INPUT_PIPELINE_INVALID_ARGUMENT);
    CHECK(input_pipeline_init(&p, NULL) == INPUT_PIPELINE_INVALID_ARGUMENT);
    bad.button.press_ms = 0u;
    CHECK(input_pipeline_init(&p, &bad) == INPUT_PIPELINE_INVALID_ARGUMENT);
    CHECK(input_pipeline_step(&p, 0, true, 0u) == INPUT_PIPELINE_INVALID_ARGUMENT);
    bad = cfg;
    bad.button.maximum_gap_ms = UINT32_MAX;
    CHECK(input_pipeline_init(&p, &bad) == INPUT_PIPELINE_INVALID_ARGUMENT);
    bad = cfg;
    bad.encoder.transitions_per_step = 3u;
    CHECK(input_pipeline_init(&p, &bad) == INPUT_PIPELINE_INVALID_ARGUMENT);
}

/* A button held at boot never produces a press until released and re-armed. */
static void test_boot_held(void)
{
    start();
    CHECK(at(now, L) == INPUT_PIPELINE_RESTARTED);
    CHECK(p.last_elapsed_ms == 0u);
    hold(L, 200);
    CHECK((p.armed_mask & L) == 0u && (p.stable_mask & L) == 0u);
    CHECK(p.armed_mask == (R | M | E)); /* others released since boot */
    hold(0u, 10);                       /* first release sample + 9 ms */
    CHECK((p.armed_mask & L) == 0u);
    hold(0u, 1);                        /* 10 ms of release: arms, no edge */
    CHECK((p.armed_mask & L) != 0u);
    counters_zero();
    hold(L, 10);
    CHECK(p.press_count[0] == 0u);
    hold(L, 1);
    CHECK(p.press_count[0] == 1u && (p.stable_mask & L) != 0u);
}

/* Short pulses are rejected; a 10 ms press and release commit once each. */
static void test_debounce_press_release(void)
{
    start();
    arm_all();
    hold(M, 5);
    hold(0u, 1); /* bounce back: candidate cancelled */
    hold(M, 10);
    CHECK(p.press_count[2] == 0u);
    hold(M, 1);
    CHECK(p.press_count[2] == 1u && p.stable_mask == M);
    hold(0u, 3);
    hold(M, 1); /* release candidate cancelled */
    hold(0u, 10);
    CHECK(p.release_count[2] == 0u && p.stable_mask == M);
    hold(0u, 1);
    CHECK(p.release_count[2] == 1u && p.stable_mask == 0u);
    CHECK(p.press_count[2] == 1u);
}

/* Movement enable stops on the first raw release, before debounce release. */
static void test_enable_raw_release(void)
{
    start();
    arm_all();
    hold(E, 10);
    CHECK(!p.movement_enable);
    hold(E, 1);
    CHECK(p.movement_enable && p.stable_mask == E);
    hold(0u, 1);
    CHECK(!p.movement_enable);
    CHECK(p.stable_mask == E && p.release_count[3] == 0u); /* still debounced pressed */
    hold(E, 1);
    CHECK(p.movement_enable);
    hold(0u, 11);
    CHECK(!p.movement_enable && p.release_count[3] == 1u);
    /* Other buttons never drive movement enable. */
    hold(L | R | M, 11);
    CHECK(!p.movement_enable && p.stable_mask == (L | R | M));
}

/* Gap > 20 ms: everything reset, no synthetic release, encoder partial lost,
 * rearm required. Exactly 20 ms is accepted. */
static void test_gap_fault(void)
{
    start();
    arm_all();
    hold(L | E, 11);
    CHECK(p.movement_enable && p.press_count[0] == 1u && p.press_count[3] == 1u);
    CHECK(at(now + 20, L | E) == INPUT_PIPELINE_OK && p.last_elapsed_ms == 20u);
    CHECK(p.movement_enable);
    /* Encoder: baseline was 00; advance two CW transitions (partial +2). */
    CHECK(at(now + 1, L | E | B) == INPUT_PIPELINE_OK);
    CHECK(at(now, L | E | A | B) == INPUT_PIPELINE_OK); /* same ms: elapsed 0 */
    CHECK(p.encoder.partial == 2 && p.encoder_total == 0 && p.movement_enable);

    CHECK(at(now + 21, L | E | A | B) == INPUT_PIPELINE_GAP_FAULT);
    CHECK(p.gap_fault_count == 1u && p.max_elapsed_ms == 21u);
    CHECK(!p.movement_enable && p.stable_mask == 0u && p.armed_mask == 0u);
    CHECK(p.release_count[0] == 0u && p.release_count[3] == 0u);
    for (int i = 0; i < 4; ++i) {
        CHECK(p.buttons[i].phase == CONTROLLER_BUTTON_PHASE_UNARMED);
    }
    CHECK(p.encoder.phase == CONTROLLER_ENCODER_PHASE_NO_BASELINE);

    /* Restart: elapsed 0, new encoder baseline at 11; completing the old
     * cycle (10, 00) is only partial progress from the new baseline. */
    CHECK(at(now + 1, L | E | A | B) == INPUT_PIPELINE_RESTARTED);
    CHECK(p.last_elapsed_ms == 0u);
    CHECK(at(now + 1, L | E | A) == INPUT_PIPELINE_OK);
    CHECK(at(now + 1, L | E) == INPUT_PIPELINE_OK);
    CHECK(p.encoder_total == 0 && p.encoder.partial == 2);
    /* Held buttons stay unarmed until released for 10 ms. */
    hold(L | E, 50);
    CHECK(!p.movement_enable && p.armed_mask == (R | M) && p.press_count[0] == 1u);
    hold(0u, 11);
    hold(E, 11);
    CHECK(p.movement_enable && p.press_count[3] == 2u);
    CHECK(p.release_count[3] == 0u);
}

/* Negative or reversed time is a fault with the same reset policy. */
static void test_time_fault(void)
{
    start();
    arm_all();
    hold(E, 11);
    CHECK(p.movement_enable);
    CHECK(at(now - 1, E) == INPUT_PIPELINE_TIME_FAULT);
    CHECK(!p.movement_enable && p.armed_mask == 0u && p.time_fault_count == 1u);
    CHECK(p.release_count[3] == 0u);
    CHECK(input_pipeline_step(&p, -5, true, 0u) == INPUT_PIPELINE_TIME_FAULT);
    CHECK(p.time_fault_count == 2u);
    CHECK(at(now, E) == INPUT_PIPELINE_RESTARTED);
    hold(E, 30);
    CHECK(!p.movement_enable && (p.armed_mask & E) == 0u);
}

/* A >32-bit time gap must not alias a short interval during narrowing. */
static void test_wide_gap(void)
{
    start();
    arm_all();
    hold(E, 11);
    CHECK(p.movement_enable);
    CHECK(at(now + (int64_t)UINT32_MAX + 2, E) == INPUT_PIPELINE_GAP_FAULT);
    CHECK(!p.movement_enable && p.armed_mask == 0u);
    CHECK(p.gap_fault_count == 1u && p.release_count[3] == 0u);
}

/* Literal Gray cycles: CW (positive with invert 0) is
 * 00 -> 01 -> 11 -> 10 -> 00; CCW is the reverse. */
static void test_encoder_cycles(void)
{
    start();
    CHECK(at(now, 0u) == INPUT_PIPELINE_RESTARTED); /* baseline A=0 B=0 */
    for (int cycle = 1; cycle <= 3; ++cycle) {
        CHECK(ab(0, 1) == INPUT_PIPELINE_OK);
        CHECK(ab(1, 1) == INPUT_PIPELINE_OK);
        CHECK(ab(1, 0) == INPUT_PIPELINE_OK);
        CHECK(p.encoder_total == cycle - 1);
        CHECK(ab(0, 0) == INPUT_PIPELINE_OK);
        CHECK(p.encoder_total == cycle);
    }
    for (int cycle = 1; cycle <= 5; ++cycle) {
        CHECK(ab(1, 0) == INPUT_PIPELINE_OK);
        CHECK(ab(1, 1) == INPUT_PIPELINE_OK);
        CHECK(ab(0, 1) == INPUT_PIPELINE_OK);
        CHECK(p.encoder_total == 3 - (cycle - 1));
        CHECK(ab(0, 0) == INPUT_PIPELINE_OK);
        CHECK(p.encoder_total == 3 - cycle);
    }
    CHECK(p.encoder_total == -2);
    /* Encoder runs regardless of movement enable (released throughout). */
    CHECK(!p.movement_enable);
    /* Diagonal 00 -> 11 is counted, never a step. */
    CHECK(ab(1, 1) == INPUT_PIPELINE_OK);
    CHECK(p.encoder_invalid_count == 1u && p.encoder_total == -2);
    counters_zero();
}

/* Two buttons changing in the same sample commit independently. */
static void test_simultaneous(void)
{
    start();
    arm_all();
    hold(L | R, 10);
    CHECK(p.press_count[0] == 0u && p.press_count[1] == 0u);
    hold(L | R, 1);
    CHECK(p.press_count[0] == 1u && p.press_count[1] == 1u && p.stable_mask == (L | R));
    hold(R, 11); /* left released, right still held */
    CHECK(p.release_count[0] == 1u && p.release_count[1] == 0u && p.stable_mask == R);
    hold(0u, 11);
    CHECK(p.release_count[1] == 1u && p.stable_mask == 0u);
}

/* An invalid sample resets all states with no synthetic edge. */
static void test_invalid_input(void)
{
    start();
    arm_all();
    hold(E | M, 11);
    CHECK(at(now + 1, E | M | B) == INPUT_PIPELINE_OK); /* encoder 00 -> 01 */
    CHECK(p.movement_enable && p.encoder.partial == 1);
    now += 1;
    CHECK(input_pipeline_step(&p, now, false, (uint8_t)(E | M | B)) ==
          INPUT_PIPELINE_INPUT_INVALID);
    CHECK(p.input_invalid_count == 1u && !p.movement_enable);
    CHECK(p.stable_mask == 0u && p.armed_mask == 0u && p.raw_mask == 0u);
    CHECK(p.release_count[2] == 0u && p.release_count[3] == 0u);
    CHECK(p.encoder.phase == CONTROLLER_ENCODER_PHASE_NO_BASELINE);
    CHECK(at(now + 1, E | M | B) == INPUT_PIPELINE_RESTARTED);
    hold(E | M | B, 30);
    CHECK(!p.movement_enable && p.press_count[3] == 1u);
}

int main(void)
{
    test_init_and_arguments();
    test_boot_held();
    test_debounce_press_release();
    test_enable_raw_release();
    test_gap_fault();
    test_time_fault();
    test_wide_gap();
    test_encoder_cycles();
    test_simultaneous();
    test_invalid_input();
    printf("input_pipeline: all tests passed\n");
    return 0;
}
