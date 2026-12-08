#include "controller_encoder.h"
#include <stddef.h>

/* Position of each logical AB code on the design-choice positive cycle
 * 00(0) -> 01(1) -> 11(3) -> 10(2): code 0->0, 1->1, 2->3, 3->2. */
static const int cycle_position[4] = {0, 1, 3, 2};

void controller_encoder_reset(controller_encoder_state *state)
{
    if (state != NULL) {
        state->phase = (uint8_t)CONTROLLER_ENCODER_PHASE_NO_BASELINE;
        state->last_ab = 0u;
        state->partial = 0;
    }
}

bool controller_encoder_config_valid(const controller_encoder_config *config)
{
    if (config == NULL) return false;
    return (config->transitions_per_step == 1 || config->transitions_per_step == 2 ||
            config->transitions_per_step == 4) &&
           config->invert <= 1;
}

/* Config must already be valid. */
static bool state_valid(const controller_encoder_config *config,
                        const controller_encoder_state *state)
{
    int limit = (int)config->transitions_per_step;
    int partial = (int)state->partial;
    if (state->phase == CONTROLLER_ENCODER_PHASE_NO_BASELINE)
        return state->last_ab == 0 && state->partial == 0;
    if (state->phase != CONTROLLER_ENCODER_PHASE_TRACKING) return false;
    return state->last_ab <= 3 && partial > -limit && partial < limit;
}

static controller_encoder_status fail(controller_encoder_state *state,
                                      controller_encoder_status status)
{
    controller_encoder_reset(state);
    return status;
}

controller_encoder_status controller_encoder_update(
    const controller_encoder_config *config, controller_encoder_state *state,
    uint8_t ab, bool input_valid, bool enabled, controller_encoder_output *output)
{
    int delta;
    int direction;
    int partial;
    if (output != NULL) output->steps = 0;
    if (config == NULL || state == NULL || output == NULL ||
        !controller_encoder_config_valid(config) || !state_valid(config, state) || ab > 3)
        return fail(state, CONTROLLER_ENCODER_INVALID_ARGUMENT);
    if (!enabled) return fail(state, CONTROLLER_ENCODER_DISABLED);
    if (!input_valid) return fail(state, CONTROLLER_ENCODER_INPUT_INVALID);

    if (state->phase == CONTROLLER_ENCODER_PHASE_NO_BASELINE) {
        state->phase = (uint8_t)CONTROLLER_ENCODER_PHASE_TRACKING;
        state->last_ab = ab;
        state->partial = 0;
        return CONTROLLER_ENCODER_BASELINE;
    }
    /* Positions are 0..3, so delta is 0..3: 0 same, 1 forward, 3 backward,
     * 2 diagonal (both bits changed; direction unknowable). */
    delta = (cycle_position[ab] - cycle_position[state->last_ab] + 4) % 4;
    state->last_ab = ab;
    if (delta == 0) return CONTROLLER_ENCODER_OK;
    if (delta == 2) {
        state->partial = 0;
        return CONTROLLER_ENCODER_INVALID_TRANSITION;
    }
    direction = delta == 1 ? 1 : -1;
    if (config->invert != 0) direction = -direction;
    /* |partial| < 4 before and <= 4 after: no overflow of int8_t. */
    partial = (int)state->partial + direction;
    if (partial == (int)config->transitions_per_step ||
        partial == -(int)config->transitions_per_step) {
        output->steps = (int8_t)direction;
        partial = 0;
    }
    state->partial = (int8_t)partial;
    return CONTROLLER_ENCODER_OK;
}
