/*
 * controller_button.c - T13C single-button debounce primitive.
 * See controller_button.h and README.md ("T13C") for the contract.
 */
#include "controller_button.h"

#include <stddef.h>

static void neutral_output(controller_button_output *output)
{
    output->pressed = false;
    output->armed = false;
    output->pressed_edge = false;
    output->released_edge = false;
}

void controller_button_reset(controller_button_state *state)
{
    if (state == NULL) {
        return;
    }
    state->phase = CONTROLLER_BUTTON_PHASE_UNARMED;
    state->candidate = 0u;
    state->candidate_ms = 0u;
}

static bool config_valid(const controller_button_config *config)
{
    return config->press_ms != 0u && config->release_ms != 0u &&
           config->maximum_gap_ms != 0u;
}

/* Threshold the current candidate must reach; phase must already be valid. */
static uint32_t phase_threshold(const controller_button_config *config,
                                uint8_t phase)
{
    return phase == CONTROLLER_BUTTON_PHASE_ARMED_RELEASED ? config->press_ms
                                                           : config->release_ms;
}

/* Reads only fixed-width fields; config must already be valid. */
static bool state_valid(const controller_button_config *config,
                        const controller_button_state *state)
{
    if (state->phase != CONTROLLER_BUTTON_PHASE_UNARMED &&
        state->phase != CONTROLLER_BUTTON_PHASE_ARMED_RELEASED &&
        state->phase != CONTROLLER_BUTTON_PHASE_ARMED_PRESSED) {
        return false;
    }
    if (state->candidate > 1) {
        return false;
    }
    if (state->candidate == 0 && state->candidate_ms != 0u) {
        return false;
    }
    return state->candidate_ms < phase_threshold(config, state->phase);
}

static controller_button_status fail(controller_button_state *state,
                                     controller_button_output *output,
                                     controller_button_status status)
{
    controller_button_reset(state);
    if (output != NULL) {
        neutral_output(output);
    }
    return status;
}

controller_button_status controller_button_update(
    const controller_button_config *config, controller_button_state *state,
    bool pressed, bool input_valid, bool enabled, uint32_t elapsed_ms,
    controller_button_output *output)
{
    if (config == NULL || state == NULL || output == NULL ||
        !config_valid(config) || !state_valid(config, state)) {
        return fail(state, output, CONTROLLER_BUTTON_INVALID_ARGUMENT);
    }
    if (!enabled) {
        return fail(state, output, CONTROLLER_BUTTON_DISABLED);
    }
    if (!input_valid) {
        return fail(state, output, CONTROLLER_BUTTON_INPUT_INVALID);
    }
    if (elapsed_ms > config->maximum_gap_ms) {
        return fail(state, output, CONTROLLER_BUTTON_TIMING_FAULT);
    }

    const uint8_t phase = state->phase;
    /* Level the candidate is moving towards. UNARMED only arms on release. */
    const bool target_pressed = (phase == CONTROLLER_BUTTON_PHASE_ARMED_RELEASED);
    uint8_t next_phase = phase;
    uint8_t next_candidate = 0u;
    uint32_t next_ms = 0u;

    if (pressed == target_pressed) {
        if (state->candidate == 0) {
            /* First observation: the elapsed interval preceding this sample
             * does not establish that the new level was present. */
            next_candidate = 1u;
        } else {
            const uint32_t threshold = phase_threshold(config, phase);
            uint64_t sum = (uint64_t)state->candidate_ms + (uint64_t)elapsed_ms;
            if (sum > (uint64_t)threshold) {
                sum = (uint64_t)threshold; /* saturate at threshold */
            }
            if (sum == (uint64_t)threshold) {
                next_phase = (uint8_t)(target_pressed
                                           ? CONTROLLER_BUTTON_PHASE_ARMED_PRESSED
                                           : CONTROLLER_BUTTON_PHASE_ARMED_RELEASED);
            } else {
                next_candidate = 1u;
                next_ms = (uint32_t)sum; /* sum < threshold <= UINT32_MAX */
            }
        }
    }
    /* else: sample equals the stable level (or is pressed while UNARMED):
     * any candidate is cancelled; a held level makes no progress. */

    state->phase = next_phase;
    state->candidate = next_candidate;
    state->candidate_ms = next_ms;

    output->armed = (next_phase != CONTROLLER_BUTTON_PHASE_UNARMED);
    output->pressed = (next_phase == CONTROLLER_BUTTON_PHASE_ARMED_PRESSED);
    /* Arming (UNARMED -> ARMED_RELEASED) emits no edge. */
    output->pressed_edge = (phase == CONTROLLER_BUTTON_PHASE_ARMED_RELEASED &&
                            next_phase == CONTROLLER_BUTTON_PHASE_ARMED_PRESSED);
    output->released_edge = (phase == CONTROLLER_BUTTON_PHASE_ARMED_PRESSED &&
                             next_phase == CONTROLLER_BUTTON_PHASE_ARMED_RELEASED);

    return output->armed ? CONTROLLER_BUTTON_OK : CONTROLLER_BUTTON_WAITING_TO_ARM;
}

bool controller_button_movement_enable(controller_button_status status,
                                       const controller_button_output *output,
                                       bool raw_pressed, bool input_valid)
{
    return status == CONTROLLER_BUTTON_OK && output != NULL && output->armed &&
           output->pressed && input_valid && raw_pressed;
}
