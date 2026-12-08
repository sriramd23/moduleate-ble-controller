#include "controller_encoder.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
/* Synthetic configurations only; no physical detent or direction claim.
 * Field order: transitions per step, invert. */
static const controller_encoder_config tps1 = {1, 0};
static const controller_encoder_config tps1_inv = {1, 1};
static const controller_encoder_config tps2 = {2, 0};
static const controller_encoder_config tps4 = {4, 0};
static const controller_encoder_config tps4_inv = {4, 1};
static controller_encoder_state state;
static controller_encoder_output output;

static void expect(const controller_encoder_config *c, int ab, int want, int steps)
{
    output.steps = 99; /* poison: every path must write output */
    CHECK(controller_encoder_update(c, &state, (uint8_t)ab, true, true, &output) ==
          (controller_encoder_status)want);
    CHECK(output.steps == steps);
}

static void expect_partial(int partial, int last_ab)
{
    CHECK(state.phase == CONTROLLER_ENCODER_PHASE_TRACKING);
    CHECK(state.partial == partial && state.last_ab == last_ab);
}

static void expect_reset(void)
{
    CHECK(state.phase == CONTROLLER_ENCODER_PHASE_NO_BASELINE);
    CHECK(state.last_ab == 0 && state.partial == 0);
}

static void baseline(const controller_encoder_config *c, int ab)
{
    controller_encoder_reset(&state);
    expect(c, ab, CONTROLLER_ENCODER_BASELINE, 0);
    expect_partial(0, ab);
}

/* All 16 (from, to) pairs at one transition per step, both directions. */
static void all_pairs(void)
{
    /* Independent literal table: rows from 00,01,10,11; columns to the same.
     * 9 = diagonal. Positive cycle 00 -> 01 -> 11 -> 10 -> 00. */
    static const int table[4][4] = {
        /* to:  00  01  10  11 */
        /*00*/ { 0, +1, -1,  9},
        /*01*/ {-1,  0,  9, +1},
        /*10*/ {+1,  9,  0, -1},
        /*11*/ { 9, -1, +1,  0},
    };
    int from, to, inverted, valid_pairs = 0, diagonal_pairs = 0;
    for (inverted = 0; inverted < 2; ++inverted) {
        const controller_encoder_config *c = inverted ? &tps1_inv : &tps1;
        for (from = 0; from < 4; ++from) {
            for (to = 0; to < 4; ++to) {
                int e = table[from][to];
                baseline(c, from);
                if (e == 9) {
                    expect(c, to, CONTROLLER_ENCODER_INVALID_TRANSITION, 0);
                    ++diagonal_pairs;
                } else {
                    expect(c, to, CONTROLLER_ENCODER_OK, inverted ? -e : e);
                    ++valid_pairs;
                }
                expect_partial(0, to);
            }
        }
    }
    CHECK(valid_pairs == 24 && diagonal_pairs == 8);
}

static void full_cycles(void)
{
    int lap;
    /* Two transitions per step: steps at 11 and at 00. */
    baseline(&tps2, 0);
    for (lap = 0; lap < 3; ++lap) {
        expect(&tps2, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(1, 1);
        expect(&tps2, 3, CONTROLLER_ENCODER_OK, 1); expect_partial(0, 3);
        expect(&tps2, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(1, 2);
        expect(&tps2, 0, CONTROLLER_ENCODER_OK, 1); expect_partial(0, 0);
    }
    for (lap = 0; lap < 3; ++lap) {
        expect(&tps2, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(-1, 2);
        expect(&tps2, 3, CONTROLLER_ENCODER_OK, -1); expect_partial(0, 3);
        expect(&tps2, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(-1, 1);
        expect(&tps2, 0, CONTROLLER_ENCODER_OK, -1); expect_partial(0, 0);
    }
    /* Four transitions per step: one step per full cycle, each direction. */
    baseline(&tps4, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(1, 1);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0); expect_partial(2, 3);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(3, 2);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, 1); expect_partial(0, 0);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(-1, 2);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0); expect_partial(-2, 3);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(-3, 1);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, -1); expect_partial(0, 0);
    /* Inversion flips the emitted sign and partial sign. */
    baseline(&tps4_inv, 0);
    expect(&tps4_inv, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(-1, 1);
    expect(&tps4_inv, 3, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4_inv, 2, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4_inv, 0, CONTROLLER_ENCODER_OK, -1); expect_partial(0, 0);
    /* Baseline in mid-cycle: steps count from the baseline, not from 00. */
    baseline(&tps4, 3);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(3, 1);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 1); expect_partial(0, 3);
}

static void same_state_and_bounce(void)
{
    int i;
    baseline(&tps4, 0);
    for (i = 0; i < 5; ++i) { expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0); expect_partial(0, 0); }
    /* Bounce between two adjacent codes never commits a step. */
    for (i = 0; i < 20; ++i) {
        expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(1, 1);
        expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0); expect_partial(0, 0);
    }
    /* Bounce just before completion commits exactly once. */
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(3, 2);
    for (i = 0; i < 10; ++i) {
        expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0); expect_partial(2, 3);
        expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(3, 2);
    }
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, 1); expect_partial(0, 0);
    /* Bounce across the commit point: step back then forward again. */
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(-1, 2);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0); expect_partial(0, 0);
}

static void reversal(void)
{
    /* Reversal cancels partial progress transition by transition. */
    baseline(&tps4, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0); expect_partial(2, 3);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(1, 1);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0); expect_partial(0, 0);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(-1, 2);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0); expect_partial(-2, 3);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(-3, 1);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, -1); expect_partial(0, 0);
    /* Three forward then three back: no step either way. */
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(3, 2);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0); expect_partial(0, 0);
}

static void invalid_and_resync(void)
{
    baseline(&tps4, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0); expect_partial(2, 3);
    /* 11 -> 00 is diagonal: partial cleared, 00 is the new baseline. */
    expect(&tps4, 0, CONTROLLER_ENCODER_INVALID_TRANSITION, 0); expect_partial(0, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0); expect_partial(1, 1);
    /* 01 -> 10 diagonal, then resynchronized counting from 10. */
    expect(&tps4, 2, CONTROLLER_ENCODER_INVALID_TRANSITION, 0); expect_partial(0, 2);
    expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0); expect_partial(3, 3);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 1);
    /* Repeated diagonals never move. */
    expect(&tps4, 1, CONTROLLER_ENCODER_INVALID_TRANSITION, 0);
    expect(&tps4, 2, CONTROLLER_ENCODER_INVALID_TRANSITION, 0);
    expect_partial(0, 2);
}

static void gates(void)
{
    /* Disable resets; the next valid sample is a baseline without movement. */
    baseline(&tps4, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0); expect_partial(3, 2);
    output.steps = 99;
    CHECK(controller_encoder_update(&tps4, &state, 0, true, false, &output) ==
          CONTROLLER_ENCODER_DISABLED);
    CHECK(output.steps == 0); expect_reset();
    expect(&tps4, 0, CONTROLLER_ENCODER_BASELINE, 0); expect_partial(0, 0);
    /* Invalid sample resets likewise, even with an otherwise completing code. */
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 3, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 2, CONTROLLER_ENCODER_OK, 0);
    output.steps = 99;
    CHECK(controller_encoder_update(&tps4, &state, 0, false, true, &output) ==
          CONTROLLER_ENCODER_INPUT_INVALID);
    CHECK(output.steps == 0); expect_reset();
    expect(&tps4, 0, CONTROLLER_ENCODER_BASELINE, 0);
    /* Precedence: disabled before invalid input. */
    CHECK(controller_encoder_update(&tps4, &state, 0, false, false, &output) ==
          CONTROLLER_ENCODER_DISABLED);
    /* Out-of-range code is an argument error and resets. */
    baseline(&tps4, 0);
    expect(&tps4, 1, CONTROLLER_ENCODER_OK, 0);
    expect(&tps4, 4, CONTROLLER_ENCODER_INVALID_ARGUMENT, 0); expect_reset();
    baseline(&tps4, 0);
    expect(&tps4, 255, CONTROLLER_ENCODER_INVALID_ARGUMENT, 0); expect_reset();
    /* Argument errors precede disabled/invalid gates. */
    CHECK(controller_encoder_update(&tps4, &state, 7, false, false, &output) ==
          CONTROLLER_ENCODER_INVALID_ARGUMENT);
}

static void validation(void)
{
    static const controller_encoder_config bad[] = {
        {0, 0}, {3, 0}, {5, 0}, {8, 0}, {255, 0}, {1, 2}, {4, 255}};
    controller_encoder_state s;
    size_t i;
    CHECK(controller_encoder_config_valid(&tps1) && controller_encoder_config_valid(&tps2) &&
          controller_encoder_config_valid(&tps4) && controller_encoder_config_valid(&tps4_inv));
    CHECK(!controller_encoder_config_valid(NULL));
    for (i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        CHECK(!controller_encoder_config_valid(&bad[i]));
        baseline(&tps4, 0);
        expect(&bad[i], 1, CONTROLLER_ENCODER_INVALID_ARGUMENT, 0); expect_reset();
    }
    /* NULL arguments: output and state still cleared when non-NULL. */
    baseline(&tps4, 0);
    output.steps = 99;
    CHECK(controller_encoder_update(NULL, &state, 0, true, true, &output) ==
          CONTROLLER_ENCODER_INVALID_ARGUMENT);
    CHECK(output.steps == 0); expect_reset();
    baseline(&tps4, 0);
    CHECK(controller_encoder_update(&tps4, &state, 0, true, true, NULL) ==
          CONTROLLER_ENCODER_INVALID_ARGUMENT);
    expect_reset();
    output.steps = 99;
    CHECK(controller_encoder_update(&tps4, NULL, 0, true, true, &output) ==
          CONTROLLER_ENCODER_INVALID_ARGUMENT);
    CHECK(output.steps == 0);
    controller_encoder_reset(NULL);
    /* Corrupt state is rejected and reset; zero-filled state is not usable. */
    {
        static const controller_encoder_state corrupt[] = {
            {0, 0, 0}, {3, 0, 0}, {255, 0, 0},
            {CONTROLLER_ENCODER_PHASE_NO_BASELINE, 1, 0},
            {CONTROLLER_ENCODER_PHASE_NO_BASELINE, 0, 1},
            {CONTROLLER_ENCODER_PHASE_TRACKING, 4, 0},
            {CONTROLLER_ENCODER_PHASE_TRACKING, 0, 4},
            {CONTROLLER_ENCODER_PHASE_TRACKING, 0, -4},
            {CONTROLLER_ENCODER_PHASE_TRACKING, 0, 127},
            {CONTROLLER_ENCODER_PHASE_TRACKING, 0, -128}};
        for (i = 0; i < sizeof corrupt / sizeof corrupt[0]; ++i) {
            state = corrupt[i];
            expect(&tps4, 0, CONTROLLER_ENCODER_INVALID_ARGUMENT, 0); expect_reset();
        }
        /* Partial legal under one config is illegal under a smaller one. */
        state.phase = CONTROLLER_ENCODER_PHASE_TRACKING; state.last_ab = 0; state.partial = 2;
        expect(&tps4, 0, CONTROLLER_ENCODER_OK, 0);
        expect(&tps2, 0, CONTROLLER_ENCODER_INVALID_ARGUMENT, 0); expect_reset();
        state.phase = CONTROLLER_ENCODER_PHASE_TRACKING; state.last_ab = 0; state.partial = -1;
        expect(&tps1, 0, CONTROLLER_ENCODER_INVALID_ARGUMENT, 0); expect_reset();
    }
    s.phase = 0; s.last_ab = 0; s.partial = 0;
    controller_encoder_reset(&s);
    CHECK(s.phase == CONTROLLER_ENCODER_PHASE_NO_BASELINE && s.last_ab == 0 && s.partial == 0);
}

int main(void)
{
    all_pairs();
    full_cycles();
    same_state_and_bounce();
    reversal();
    invalid_and_resync();
    gates();
    validation();
    printf("controller_encoder native tests passed (synthetic; no physical detent evidence)\n");
    return 0;
}
