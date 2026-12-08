#include "controller_axes.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
/* Synthetic fixtures only; not measurements, physical calibration or controller
 * production tuning. X and Y deliberately differ so a swapped axis is caught. */
static const controller_axes_config fixture = {
    {-1000, 0, 2000, 500, 1000},  /* negative span 1000, positive span 2000 */
    {-3000, 500, 1500, 1500, 2500}, /* negative span 3500, positive span 1000 */
    100
};
/* Extreme asymmetric int16 endpoints: one side spans a single count. */
static const controller_axes_config extreme = {
    {INT16_MIN, INT16_MIN + 1, INT16_MAX, 0, 1},
    {INT16_MIN, INT16_MAX - 1, INT16_MAX, 0, 1},
    100
};
static controller_axes_state state;
static controller_axes_output output;

static void expect(const controller_axes_config *c, int16_t x, int16_t y, uint32_t age,
                   bool pair_valid, bool enabled, controller_axes_status want,
                   int16_t want_x, int16_t want_y)
{
    output.x = 1234; output.y = -1234; /* poison: every path must write output */
    CHECK(controller_axes_update(c, &state, x, y, age, pair_valid, enabled, &output) == want);
    CHECK(output.x == want_x && output.y == want_y);
    if (want != CONTROLLER_AXES_OK) CHECK(state.x_direction == 0 && state.y_direction == 0);
}

static void sample(int16_t x, int16_t y, int16_t want_x, int16_t want_y)
{
    expect(&fixture, x, y, 0, true, true, CONTROLLER_AXES_OK, want_x, want_y);
}

static void normalization(void)
{
    controller_axes_reset(&state);
    sample(0, 500, 0, 0);                     /* both centres */
    sample(-1000, -3000, -10000, -10000);     /* calibrated minima */
    sample(2000, 1500, 10000, 10000);         /* calibrated maxima */
    sample(-1001, 1501, -10000, 10000);       /* one count beyond clamps */
    sample(INT16_MIN, INT16_MIN, -10000, -10000);
    sample(INT16_MAX, INT16_MAX, 10000, 10000);
    sample(-500, -1250, -5000, -5000);        /* half of each negative span */
    sample(1000, 1000, 5000, 5000);           /* half of each positive span */
    sample(333, -503, 1665, -2865);           /* truncation toward zero, not floor */
    sample(0, 500, 0, 0);
    CHECK(state.x_direction == 0 && state.y_direction == 0);
}

static void extreme_endpoints(void)
{
    /* Fresh state for each value so only the static transfer is checked. */
    static const struct { int16_t x, y, want_x, want_y; } v[] = {
        {INT16_MIN, INT16_MIN, -10000, -10000},
        {INT16_MAX, INT16_MAX, 10000, 10000},
        {INT16_MIN + 1, INT16_MAX - 1, 0, 0},    /* centres */
        {INT16_MIN + 2, INT16_MAX - 2, 0, 0},    /* one count truncates to zero */
        {INT16_MIN + 8, INT16_MAX, 0, 10000},    /* x magnitude 1 equals entry */
        {INT16_MIN + 15, 0, 2, -4999},           /* above entry; y truncates */
        {0, -1, 5000, -5000},
    };
    size_t i;
    for (i = 0; i < sizeof v / sizeof v[0]; ++i) {
        controller_axes_reset(&state);
        expect(&extreme, v[i].x, v[i].y, 0, true, true, CONTROLLER_AXES_OK,
               v[i].want_x, v[i].want_y);
    }
}

static void hysteresis(void)
{
    /* x: entry 1000 at raw 200/-100, exit 500 at raw 100/-50.
     * y: entry 2500 at raw 750/-375, exit 1500 at raw 650/-25. */
    controller_axes_reset(&state);
    sample(200, -375, 0, 0);         /* entry equality stays neutral */
    sample(201, -376, 1005, -2502);  /* above entry activates */
    sample(101, -26, 505, -1502);    /* just above exit stays active */
    sample(100, -25, 0, 0);          /* exit equality releases */
    sample(150, -200, 0, 0);         /* band from inactive stays neutral */
    sample(400, -1250, 2000, -5000);
    sample(-75, 700, 0, 0);          /* reversal into band is neutral */
    CHECK(state.x_direction == 0 && state.y_direction == 0);
    sample(150, -200, 0, 0);         /* original direction band: hysteresis dropped */
    sample(400, -1250, 2000, -5000);
    sample(-101, 751, -1010, 2510);  /* direct reversal past entry */
    sample(-75, 700, -750, 2000);    /* new direction now holds in band */
    sample(-75, 500, -750, 0);       /* y centre releases y only */
    CHECK(state.x_direction == -1 && state.y_direction == 0);
    sample(-75, 700, -750, 0);       /* y must re-cross entry independently */
    sample(0, 700, 0, 0);            /* x centre releases */
}

static void ramp_never_invents_values(void)
{
    /* Stateful upward ramp through both hysteresis bands: output is either
     * neutral or exactly the normalized value (same spans, minimal dead zone). */
    int32_t raw;
    controller_axes_output gated, ungated;
    controller_axes_state fresh;
    controller_axes_config c = fixture;
    c.x.exit_deadzone = 0; c.x.enter_deadzone = 1;
    c.y.exit_deadzone = 0; c.y.enter_deadzone = 1;
    controller_axes_reset(&state);
    for (raw = INT16_MIN; raw <= INT16_MAX; raw += 7) {
        controller_axes_reset(&fresh);
        CHECK(controller_axes_update(&c, &fresh, (int16_t)raw, (int16_t)raw, 0, true, true,
                                     &ungated) == CONTROLLER_AXES_OK);
        CHECK(controller_axes_update(&fixture, &state, (int16_t)raw, (int16_t)raw, 0, true,
                                     true, &gated) == CONTROLLER_AXES_OK);
        CHECK(gated.x == 0 || gated.x == ungated.x);
        CHECK(gated.y == 0 || gated.y == ungated.y);
    }
}

static void neutral_gates(void)
{
    controller_axes_config c = fixture;
    controller_axes_reset(&state);
    sample(1000, 1000, 5000, 5000);
    expect(&fixture, 1000, 1000, 100, true, true, CONTROLLER_AXES_OK, 5000, 5000);
    expect(&fixture, 1000, 1000, 101, true, true, CONTROLLER_AXES_STALE, 0, 0);
    sample(150, 700, 0, 0); /* stale recovery does not retain hysteresis */
    sample(1000, 1000, 5000, 5000);
    expect(&fixture, 1000, 1000, UINT32_MAX, true, true, CONTROLLER_AXES_STALE, 0, 0);
    sample(1000, 1000, 5000, 5000);
    expect(&fixture, 1000, 1000, 0, true, false, CONTROLLER_AXES_DISABLED, 0, 0);
    sample(150, 700, 0, 0);
    sample(1000, 1000, 5000, 5000);
    expect(&fixture, 1000, 1000, 0, false, true, CONTROLLER_AXES_INVALID_PAIR, 0, 0);
    sample(150, 700, 0, 0);
    /* Precedence: disabled, then invalid pair, then stale. */
    expect(&fixture, 1000, 1000, 101, false, false, CONTROLLER_AXES_DISABLED, 0, 0);
    expect(&fixture, 1000, 1000, 101, false, true, CONTROLLER_AXES_INVALID_PAIR, 0, 0);
    /* Largest maximum age: equality is still fresh. */
    c.maximum_age_ms = UINT32_MAX;
    expect(&c, 1000, 1000, UINT32_MAX, true, true, CONTROLLER_AXES_OK, 5000, 5000);
    /* Explicit reset. */
    controller_axes_reset(NULL);
    sample(150, 700, 750, 2000);
    controller_axes_reset(&state);
    CHECK(state.x_direction == 0 && state.y_direction == 0);
    sample(150, 700, 0, 0);
}

static void config_change_needs_reset(void)
{
    /* The core cannot detect a configuration swap; state carries over. This
     * pins the behaviour that makes caller reset mandatory (README). */
    controller_axes_config c = fixture;
    c.x.exit_deadzone = 800; c.x.enter_deadzone = 900;
    controller_axes_reset(&state);
    sample(201, 500, 1005, 0);
    expect(&c, 170, 500, 0, true, true, CONTROLLER_AXES_OK, 850, 0); /* carried */
    controller_axes_reset(&state);
    expect(&c, 170, 500, 0, true, true, CONTROLLER_AXES_OK, 0, 0);
}

static void bad_config(controller_axes_config config, bool enabled)
{
    state.x_direction = 1; state.y_direction = -1;
    expect(&config, 1000, 1000, 0, true, enabled, CONTROLLER_AXES_INVALID_ARGUMENT, 0, 0);
}

static void invalid_inputs(void)
{
    controller_axes_config c = fixture;
    c.x.minimum = c.x.centre; bad_config(c, true);
    c = fixture; c.x.minimum = 1; bad_config(c, true);
    c = fixture; c.x.maximum = c.x.centre; bad_config(c, true);
    c = fixture; c.y.minimum = c.y.centre; bad_config(c, true);
    c = fixture; c.y.maximum = 0; bad_config(c, true);
    c = fixture; c.y.enter_deadzone = c.y.exit_deadzone; bad_config(c, true);
    c = fixture; c.x.exit_deadzone = 1001; bad_config(c, true);
    c = fixture; c.y.enter_deadzone = 10000; bad_config(c, true);
    c = fixture; c.x.enter_deadzone = UINT16_MAX; bad_config(c, true);
    c = fixture; c.maximum_age_ms = 0; bad_config(c, true);
    c = fixture; c.maximum_age_ms = 0; bad_config(c, false); /* validated before gates */

    /* Tightest valid configuration is accepted. */
    c.x.minimum = INT16_MIN; c.x.centre = INT16_MIN + 1; c.x.maximum = INT16_MIN + 2;
    c.x.exit_deadzone = 0; c.x.enter_deadzone = 9999;
    c.y = c.x; c.maximum_age_ms = 1;
    controller_axes_reset(&state);
    expect(&c, INT16_MAX, INT16_MIN, 1, true, true, CONTROLLER_AXES_OK, 10000, -10000);

    state.x_direction = 2; state.y_direction = 0;
    expect(&fixture, 1000, 1000, 0, true, true, CONTROLLER_AXES_INVALID_ARGUMENT, 0, 0);
    state.x_direction = 0; state.y_direction = -2;
    expect(&fixture, 1000, 1000, 0, true, true, CONTROLLER_AXES_INVALID_ARGUMENT, 0, 0);
    state.x_direction = INT8_MIN; state.y_direction = INT8_MAX;
    expect(&fixture, 1000, 1000, 0, true, false, CONTROLLER_AXES_INVALID_ARGUMENT, 0, 0);

    /* Null arguments clear every other supplied object. */
    state.x_direction = 1; state.y_direction = 1;
    expect(NULL, 1000, 1000, 0, true, true, CONTROLLER_AXES_INVALID_ARGUMENT, 0, 0);
    output.x = 1; output.y = 1;
    CHECK(controller_axes_update(&fixture, NULL, 1000, 1000, 0, true, true, &output) ==
          CONTROLLER_AXES_INVALID_ARGUMENT);
    CHECK(output.x == 0 && output.y == 0);
    state.x_direction = -1; state.y_direction = 1;
    CHECK(controller_axes_update(&fixture, &state, 1000, 1000, 0, true, true, NULL) ==
          CONTROLLER_AXES_INVALID_ARGUMENT);
    CHECK(state.x_direction == 0 && state.y_direction == 0);
    CHECK(controller_axes_update(NULL, NULL, 0, 0, 0, true, true, NULL) ==
          CONTROLLER_AXES_INVALID_ARGUMENT);
}

/* Independent 64-bit reference of the fresh-state transfer. */
static int32_t reference(const controller_axis_config *a, int32_t raw)
{
    int64_t delta = (int64_t)raw - a->centre;
    int64_t span = delta < 0 ? (int64_t)a->centre - a->minimum : (int64_t)a->maximum - a->centre;
    int64_t magnitude = (delta < 0 ? -delta : delta) * 10000 / span;
    if (magnitude > 10000) magnitude = 10000;
    if (magnitude <= a->enter_deadzone) return 0;
    return (int32_t)(delta < 0 ? -magnitude : magnitude);
}

static void range_sweep(const controller_axes_config *c)
{
    int32_t raw;
    int16_t previous_x = -10000, previous_y = -10000;
    for (raw = INT16_MIN; raw <= INT16_MAX; ++raw) {
        controller_axes_reset(&state);
        CHECK(controller_axes_update(c, &state, (int16_t)raw, (int16_t)raw,
              0, true, true, &output) == CONTROLLER_AXES_OK);
        CHECK(output.x == reference(&c->x, raw) && output.y == reference(&c->y, raw));
        CHECK(output.x >= previous_x && output.x >= -10000 && output.x <= 10000);
        CHECK(output.y >= previous_y && output.y >= -10000 && output.y <= 10000);
        CHECK(raw > c->x.minimum || output.x == -10000);
        CHECK(raw < c->x.maximum || output.x == 10000);
        CHECK(raw > c->y.minimum || output.y == -10000);
        CHECK(raw < c->y.maximum || output.y == 10000);
        CHECK(raw != c->x.centre || output.x == 0);
        CHECK(raw != c->y.centre || output.y == 0);
        if (raw == INT16_MIN) CHECK(output.x == -10000 && output.y == -10000);
        previous_x = output.x;
        previous_y = output.y;
    }
    CHECK(previous_x == 10000 && previous_y == 10000);
}

int main(void)
{
    normalization(); extreme_endpoints(); hysteresis(); ramp_never_invents_values();
    neutral_gates(); config_change_needs_reset(); invalid_inputs();
    range_sweep(&fixture); range_sweep(&extreme);
    puts("PASS: 7 boundary groups and 2 exhaustive int16 sweeps (fixture, extreme; "
         "131072 inputs per axis); native synthetic only, not HID or physical calibration");
    return 0;
}
