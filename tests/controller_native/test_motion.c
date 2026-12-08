#include "controller_motion.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
/* Synthetic parameters only; not measured speed, interval cap, calibration or
 * production tuning. X and Y rates differ so a swapped axis is caught.
 * Field order: x counts/s, y counts/s, max delta per update, max interval ms. */
static const controller_motion_config unit_rate = {1000, 250, 1000, 1000}; /* x: 1 count/ms at full */
static const controller_motion_config clip5 = {1000, 1000, 5, 1000};
static const controller_motion_config widest = {65535, 65535, 32767, UINT32_MAX};
static const controller_motion_config slow_wide = {1, 1, 32767, UINT32_MAX};
static controller_motion_state state;
static controller_motion_output output;

static void expect(const controller_motion_config *c, int16_t x, int16_t y,
                   controller_axes_status upstream, uint32_t elapsed, bool enabled, bool ready,
                   controller_motion_status want, int16_t want_x, int16_t want_y)
{
    controller_axes_output axes;
    axes.x = x; axes.y = y;
    output.x = 1234; output.y = -1234; /* poison: every path must write output */
    CHECK(controller_motion_update(c, &state, &axes, upstream, elapsed, enabled, ready, &output) ==
          want);
    CHECK(output.x == want_x && output.y == want_y);
    if (want != CONTROLLER_MOTION_OK)
        CHECK(state.x_remainder == 0 && state.y_remainder == 0 &&
              state.x_direction == 0 && state.y_direction == 0);
}

static void step(const controller_motion_config *c, int16_t x, int16_t y, uint32_t elapsed,
                 int16_t want_x, int16_t want_y)
{
    expect(c, x, y, CONTROLLER_AXES_OK, elapsed, true, true, CONTROLLER_MOTION_OK, want_x, want_y);
}

static void remainders(int32_t x, int32_t y)
{
    CHECK(state.x_remainder == x && state.y_remainder == y);
}

static void directions(int x, int y)
{
    CHECK(state.x_direction == x && state.y_direction == y);
}

static void exact_fractions(void)
{
    /* x: 5000*1000*t; y: 10000*250*t numerator units, 10000000 per count. */
    controller_motion_reset(&state);
    step(&unit_rate, 5000, 10000, 1, 0, 0); remainders(5000000, 2500000); directions(1, 1);
    step(&unit_rate, 5000, 10000, 1, 1, 0); remainders(0, 5000000);
    step(&unit_rate, 5000, 10000, 2, 1, 1); remainders(0, 0);
    step(&unit_rate, 5000, 10000, 3, 1, 0); remainders(5000000, 7500000);
    /* Negative mirror: truncation toward zero, not floor (first step is 0, not -1). */
    controller_motion_reset(&state);
    step(&unit_rate, -5000, -10000, 1, 0, 0); remainders(-5000000, -2500000); directions(-1, -1);
    step(&unit_rate, -5000, -10000, 1, -1, 0); remainders(0, -5000000);
    step(&unit_rate, -5000, -10000, 2, -1, -1); remainders(0, 0);
    step(&unit_rate, -5000, -10000, 3, -1, 0); remainders(-5000000, -7500000);
}

static void smallest_inputs(void)
{
    /* x: 1*1000*1000 = 1000000 per step, a count every 10 steps.
     * y: -1*250*1000 = -250000 per step, a count after 40 steps. */
    int i;
    controller_motion_reset(&state);
    for (i = 1; i <= 40; ++i) {
        step(&unit_rate, 1, -1, 1000, (int16_t)(i % 10 == 0 ? 1 : 0), (int16_t)(i == 40 ? -1 : 0));
        remainders((i % 10) * 1000000, -(i % 40) * 250000);
    }
    /* 1*1*1000 = 1000 per step: exactly 10000 steps per count, never early. */
    controller_motion_reset(&state);
    for (i = 1; i < 10000; ++i) {
        step(&slow_wide, 1, -1, 1000, 0, 0);
        remainders(i * 1000, -i * 1000);
    }
    step(&slow_wide, 1, -1, 1000, 1, -1);
    remainders(0, 0); directions(1, -1);
}

static void asymmetry(void)
{
    controller_motion_reset(&state);
    step(&unit_rate, 10000, 10000, 4, 4, 1);    /* 4e7 and 1e7 */
    step(&unit_rate, -10000, -10000, 4, -4, -1);
    step(&unit_rate, 10000, -10000, 4, 4, -1);
    remainders(0, 0); directions(1, -1);
}

static void reversal(void)
{
    controller_motion_reset(&state);
    step(&unit_rate, 5000, -5000, 1, 0, 0); remainders(5000000, -1250000);
    /* Without clearing, x would cancel to 0 here and emit nothing next step. */
    step(&unit_rate, -5000, 5000, 1, 0, 0); remainders(-5000000, 1250000); directions(-1, 1);
    step(&unit_rate, -5000, 5000, 1, -1, 0); remainders(0, 2500000);
    /* Largest legal carried fraction is dropped by a reversal. */
    state.x_remainder = 9999999; state.x_direction = 1;
    state.y_remainder = 0; state.y_direction = 0;
    step(&unit_rate, -1, 0, 1, 0, 0); remainders(-1000, 0); directions(-1, 0);
}

static void neutral_per_axis(void)
{
    controller_motion_reset(&state);
    step(&unit_rate, 5000, 10000, 1, 0, 0); remainders(5000000, 2500000);
    step(&unit_rate, 0, 10000, 1, 0, 0); remainders(0, 5000000); directions(0, 1);
    step(&unit_rate, 5000, 10000, 1, 0, 0); remainders(5000000, 7500000); /* x restarted */
    step(&unit_rate, 5000, 0, 1, 1, 0); remainders(0, 0); directions(1, 0);
}

static void prime(void)
{
    controller_motion_reset(&state);
    step(&unit_rate, 5000, 10000, 1, 0, 0); remainders(5000000, 2500000);
}

static void after_gate(void)
{
    /* With a retained remainder x would emit 1 here. */
    step(&unit_rate, 5000, 10000, 1, 0, 0); remainders(5000000, 2500000);
}

static void gate(controller_axes_status upstream, uint32_t elapsed, bool enabled, bool ready,
                 controller_motion_status want)
{
    prime();
    expect(&unit_rate, 5000, 10000, upstream, elapsed, enabled, ready, want, 0, 0);
    after_gate();
}

static void gates(void)
{
    controller_motion_config c = unit_rate;
    gate(CONTROLLER_AXES_OK, 1, false, true, CONTROLLER_MOTION_DISABLED);
    gate(CONTROLLER_AXES_OK, 1, true, false, CONTROLLER_MOTION_TRANSPORT_NOT_READY);
    gate(CONTROLLER_AXES_DISABLED, 1, true, true, CONTROLLER_MOTION_UPSTREAM_NOT_OK);
    gate(CONTROLLER_AXES_STALE, 1, true, true, CONTROLLER_MOTION_UPSTREAM_NOT_OK);
    gate(CONTROLLER_AXES_INVALID_PAIR, 1, true, true, CONTROLLER_MOTION_UPSTREAM_NOT_OK);
    gate(CONTROLLER_AXES_INVALID_ARGUMENT, 1, true, true, CONTROLLER_MOTION_UPSTREAM_NOT_OK);
    gate(CONTROLLER_AXES_OK, 0, true, true, CONTROLLER_MOTION_INTERVAL_ZERO);
    gate(CONTROLLER_AXES_OK, 1001, true, true, CONTROLLER_MOTION_INTERVAL_EXCEEDED);
    gate(CONTROLLER_AXES_OK, UINT32_MAX, true, true, CONTROLLER_MOTION_INTERVAL_EXCEEDED);
    /* Interval equality is accepted: 5000*1000*1000 + 5e6 = 5005000000 -> 500 r 5e6;
     * 10000*250*1000 + 2.5e6 = 2502500000 -> 250 r 2.5e6. */
    prime();
    step(&unit_rate, 5000, 10000, 1000, 500, 250); remainders(5000000, 2500000);
    /* Precedence: disabled, transport, upstream, zero interval, exceeded. */
    gate(CONTROLLER_AXES_STALE, 0, false, false, CONTROLLER_MOTION_DISABLED);
    gate(CONTROLLER_AXES_STALE, 0, true, false, CONTROLLER_MOTION_TRANSPORT_NOT_READY);
    gate(CONTROLLER_AXES_STALE, 0, true, true, CONTROLLER_MOTION_UPSTREAM_NOT_OK);
    gate(CONTROLLER_AXES_STALE, 1001, true, true, CONTROLLER_MOTION_UPSTREAM_NOT_OK);
    /* Invalid arguments precede every gate. */
    prime();
    expect(&unit_rate, 5000, 10000, (controller_axes_status)5, 0, false, false,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
    prime();
    expect(&unit_rate, 10001, 0, CONTROLLER_AXES_STALE, 0, false, false,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
    prime();
    c.maximum_interval_ms = 0;
    expect(&c, 0, 0, CONTROLLER_AXES_STALE, 0, false, false,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
    after_gate();
}

static void bad_config(controller_motion_config config)
{
    prime();
    expect(&config, 5000, 10000, CONTROLLER_AXES_OK, 1, true, true,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
}

static void bad_state(int32_t x_remainder, int8_t x_direction, int32_t y_remainder,
                      int8_t y_direction)
{
    state.x_remainder = x_remainder; state.x_direction = x_direction;
    state.y_remainder = y_remainder; state.y_direction = y_direction;
    expect(&unit_rate, 5000, 10000, CONTROLLER_AXES_OK, 1, true, true,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
}

static void bad_axes(int16_t x, int16_t y)
{
    prime();
    expect(&unit_rate, x, y, CONTROLLER_AXES_OK, 1, true, true,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
}

static void invalid_arguments(void)
{
    controller_motion_config c;
    controller_axes_output axes;
    c = unit_rate; c.x_max_counts_per_second = 0; bad_config(c);
    c = unit_rate; c.y_max_counts_per_second = 0; bad_config(c);
    c = unit_rate; c.max_delta_per_update = 0; bad_config(c);
    c = unit_rate; c.max_delta_per_update = 32768; bad_config(c);
    c = unit_rate; c.max_delta_per_update = UINT16_MAX; bad_config(c);
    c = unit_rate; c.maximum_interval_ms = 0; bad_config(c);
    /* Tightest legal configuration: x 10000*1*1 = 10000 -> 0 r 10000;
     * y -10000*65535*1 = -655350000 -> -65, clipped to -1 with remainder dropped. */
    c.x_max_counts_per_second = 1; c.y_max_counts_per_second = 65535;
    c.max_delta_per_update = 1; c.maximum_interval_ms = 1;
    controller_motion_reset(&state);
    step(&c, 10000, -10000, 1, 0, -1); remainders(10000, 0); directions(1, -1);
    expect(&c, 10000, -10000, CONTROLLER_AXES_OK, 2, true, true,
           CONTROLLER_MOTION_INTERVAL_EXCEEDED, 0, 0);

    /* Unknown upstream enumerators. */
    prime();
    expect(&unit_rate, 0, 0, (controller_axes_status)5, 1, true, true,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
    prime();
    expect(&unit_rate, 0, 0, (controller_axes_status)99, 1, true, true,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);

    /* Normalized input outside -10000..10000. */
    bad_axes(10001, 0); bad_axes(0, -10001); bad_axes(INT16_MAX, 0); bad_axes(0, INT16_MIN);
    controller_motion_reset(&state);
    step(&unit_rate, 10000, -10000, 1, 1, 0); remainders(0, -2500000);

    /* Stored state validity: range, direction and remainder sign. */
    bad_state(10000000, 1, 0, 0);
    bad_state(0, 0, -10000000, -1);
    bad_state(INT32_MAX, 1, 0, 0);
    bad_state(0, 0, INT32_MIN, -1);
    bad_state(0, 2, 0, 0);
    bad_state(0, 0, 0, -2);
    bad_state(0, INT8_MIN, 0, INT8_MAX);
    bad_state(1, 0, 0, 0);
    bad_state(0, 0, -1, 0);
    bad_state(-1, 1, 0, 0);
    bad_state(0, 0, 1, -1);
    /* Largest legal stored remainders: 1*1*1 + 9999999 = 10000000 -> exactly 1. */
    state.x_remainder = 9999999; state.x_direction = 1;
    state.y_remainder = -9999999; state.y_direction = -1;
    step(&slow_wide, 1, -1, 1, 1, -1); remainders(0, 0); directions(1, -1);

    /* NULL arguments clear every other supplied object. */
    prime();
    expect(NULL, 5000, 10000, CONTROLLER_AXES_OK, 1, true, true,
           CONTROLLER_MOTION_INVALID_ARGUMENT, 0, 0);
    axes.x = 5000; axes.y = 10000;
    output.x = 1; output.y = 1;
    CHECK(controller_motion_update(&unit_rate, NULL, &axes, CONTROLLER_AXES_OK, 1, true, true,
                                   &output) == CONTROLLER_MOTION_INVALID_ARGUMENT);
    CHECK(output.x == 0 && output.y == 0);
    prime();
    output.x = 1; output.y = 1;
    CHECK(controller_motion_update(&unit_rate, &state, NULL, CONTROLLER_AXES_OK, 1, true, true,
                                   &output) == CONTROLLER_MOTION_INVALID_ARGUMENT);
    CHECK(output.x == 0 && output.y == 0);
    remainders(0, 0); directions(0, 0);
    prime();
    CHECK(controller_motion_update(&unit_rate, &state, &axes, CONTROLLER_AXES_OK, 1, true, true,
                                   NULL) == CONTROLLER_MOTION_INVALID_ARGUMENT);
    remainders(0, 0); directions(0, 0);
    CHECK(controller_motion_update(NULL, NULL, NULL, CONTROLLER_AXES_OK, 1, true, true, NULL) ==
          CONTROLLER_MOTION_INVALID_ARGUMENT);
    controller_motion_reset(NULL);
}

static void clamping_without_backlog(void)
{
    /* clip5: 7500*1000*t per step, limit 5 counts. */
    controller_motion_reset(&state);
    step(&clip5, 7500, -7500, 1, 0, 0); remainders(7500000, -7500000);
    step(&clip5, 7500, -7500, 6, 5, -5); remainders(2500000, -2500000); /* 52.5e6: equality */
    step(&clip5, 7500, -7500, 8, 5, -5); remainders(0, 0);              /* 62.5e6: clipped */
    directions(1, -1);
    step(&clip5, 7500, -7500, 1, 0, 0); remainders(7500000, -7500000); /* nothing kept */
    step(&clip5, 10000, -10000, 1000, 5, -5); remainders(0, 0);        /* 1000 counts due */
    step(&clip5, 10000, -10000, 1, 1, -1); remainders(0, 0);           /* no backlog replay */
    /* Per-axis: x clips at 6e7 while y reverses and accumulates 6e6. */
    step(&clip5, 10000, 1000, 6, 5, 0); remainders(0, 6000000); directions(1, 1);
}

static void extremes(void)
{
    /* Maximum legal speed and interval with the largest stored remainders:
     * 10000*65535*4294967295 + 9999999 = 2814706816788249999 < INT64_MAX. */
    state.x_remainder = 9999999; state.x_direction = 1;
    state.y_remainder = -9999999; state.y_direction = -1;
    step(&widest, 10000, -10000, UINT32_MAX, 32767, -32767);
    remainders(0, 0); directions(1, -1);
    /* 10000*65535*500 = 327675000000 -> 32767 r 5e6 (equality, kept), then
     * 327680000000 -> 32768 (clipped, dropped). */
    controller_motion_reset(&state);
    step(&widest, 10000, -10000, 500, 32767, -32767); remainders(5000000, -5000000);
    step(&widest, 10000, -10000, 500, 32767, -32767); remainders(0, 0);
    /* 1*1*4294967295 = 4294967295 -> 429 r 4967295, unclipped. */
    controller_motion_reset(&state);
    step(&slow_wide, 1, -1, UINT32_MAX, 429, -429); remainders(4967295, -4967295);
}

static uint32_t lcg;
static uint32_t next_random(void)
{
    lcg = lcg * 1664525u + 1013904223u;
    return lcg >> 8;
}

#define CONSERVATION_STEPS 5000
static int16_t conserved[2][CONSERVATION_STEPS][2];

static void conservation(int sign, int run)
{
    /* Never clips: 10000*65535*400 + 9999999 < 32768*10000000. Cumulative
     * output must equal the truncated cumulative numerator at every step and
     * the remainder its truncated residue (independent of the stepwise code). */
    static const controller_motion_config wide = {65535, 40000, 32767, 400};
    int64_t total_x = 0, total_y = 0, emitted_x = 0, emitted_y = 0;
    int i;
    lcg = 12345u;
    controller_motion_reset(&state);
    for (i = 0; i < CONSERVATION_STEPS; ++i) {
        int16_t x = (int16_t)(sign * (int32_t)(1u + next_random() % 10000u));
        int16_t y = (int16_t)(-sign * (int32_t)(1u + next_random() % 10000u));
        uint32_t elapsed = 1u + next_random() % 400u;
        controller_axes_output axes;
        axes.x = x; axes.y = y;
        total_x += (int64_t)x * 65535 * (int64_t)elapsed;
        total_y += (int64_t)y * 40000 * (int64_t)elapsed;
        CHECK(controller_motion_update(&wide, &state, &axes, CONTROLLER_AXES_OK, elapsed, true,
                                       true, &output) == CONTROLLER_MOTION_OK);
        emitted_x += output.x;
        emitted_y += output.y;
        CHECK(emitted_x == total_x / 10000000 && emitted_y == total_y / 10000000);
        CHECK(state.x_remainder == total_x % 10000000 && state.y_remainder == total_y % 10000000);
        conserved[run][i][0] = output.x;
        conserved[run][i][1] = output.y;
    }
    CHECK(emitted_x * sign > 0 && emitted_y * sign < 0);
}

static void negative_symmetry(void)
{
    int i;
    conservation(1, 0);
    conservation(-1, 1);
    for (i = 0; i < CONSERVATION_STEPS; ++i)
        CHECK(conserved[1][i][0] == -conserved[0][i][0] &&
              conserved[1][i][1] == -conserved[0][i][1]);
}

/* Independent magnitude-based reference for one axis using unsigned arithmetic. */
typedef struct { int32_t remainder; int8_t direction; } reference_axis;

static int16_t reference_step(reference_axis *a, int32_t value, uint32_t counts_per_second,
                              uint32_t elapsed, uint32_t limit)
{
    uint64_t carried = 0, magnitude, counts;
    int8_t sign = (int8_t)(value > 0 ? 1 : (value < 0 ? -1 : 0));
    if (sign == 0) { a->remainder = 0; a->direction = 0; return 0; }
    if (a->direction == sign)
        carried = (uint64_t)(a->remainder < 0 ? -(int64_t)a->remainder : (int64_t)a->remainder);
    magnitude = (uint64_t)(value < 0 ? -value : value) * counts_per_second * elapsed + carried;
    counts = magnitude / 10000000u;
    a->direction = sign;
    if (counts > limit) { a->remainder = 0; return (int16_t)(sign * (int32_t)limit); }
    a->remainder = (int32_t)(magnitude % 10000000u) * sign;
    return (int16_t)(sign * (int32_t)counts);
}

static int16_t random_input(void)
{
    uint32_t kind = next_random() % 7u;
    if (kind == 0u) return 0;
    if (kind == 1u) return (int16_t)(next_random() % 2u == 0u ? 10000 : -10000);
    return (int16_t)((int32_t)(next_random() % 20001u) - 10000);
}

static void reference_property(const controller_motion_config *c, uint32_t seed, uint32_t max_elapsed)
{
    /* Mixed signs, zeros, reversals and clipping against the reference. */
    reference_axis rx = {0, 0}, ry = {0, 0};
    int i;
    lcg = seed;
    controller_motion_reset(&state);
    for (i = 0; i < 20000; ++i) {
        controller_axes_output axes;
        uint32_t elapsed = 1u + next_random() % max_elapsed;
        int16_t want_x, want_y;
        axes.x = random_input();
        axes.y = random_input();
        want_x = reference_step(&rx, axes.x, c->x_max_counts_per_second, elapsed,
                                c->max_delta_per_update);
        want_y = reference_step(&ry, axes.y, c->y_max_counts_per_second, elapsed,
                                c->max_delta_per_update);
        CHECK(controller_motion_update(c, &state, &axes, CONTROLLER_AXES_OK, elapsed, true, true,
                                       &output) == CONTROLLER_MOTION_OK);
        CHECK(output.x == want_x && output.y == want_y);
        CHECK(state.x_remainder == rx.remainder && state.x_direction == rx.direction);
        CHECK(state.y_remainder == ry.remainder && state.y_direction == ry.direction);
        CHECK(output.x <= c->max_delta_per_update && output.x >= -c->max_delta_per_update);
        CHECK(output.y <= c->max_delta_per_update && output.y >= -c->max_delta_per_update);
        CHECK(axes.x != 0 || (output.x == 0 && state.x_remainder == 0));
        CHECK(axes.y != 0 || (output.y == 0 && state.y_remainder == 0));
        CHECK((int32_t)output.x * axes.x >= 0 && (int32_t)output.y * axes.y >= 0);
    }
}

int main(void)
{
    static const controller_motion_config mixed = {65535, 1000, 50, 2000};
    static const controller_motion_config fractional = {3, 7, 32767, 100000};
    exact_fractions(); smallest_inputs(); asymmetry(); reversal(); neutral_per_axis();
    gates(); invalid_arguments(); clamping_without_backlog(); extremes(); negative_symmetry();
    reference_property(&mixed, 1u, 2000u);
    reference_property(&fractional, 2u, 100000u);
    reference_property(&widest, 3u, UINT32_MAX);
    puts("PASS: 10 motion groups, 2x5000-step conservation/symmetry and 3x20000-step "
         "reference properties; native synthetic only, not HID, BLE or physical tuning");
    return 0;
}
