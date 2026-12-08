/* input_pipeline.c - see input_pipeline.h. */
#include "input_pipeline.h"

#include <stddef.h>
#include <string.h>

#define PIPELINE_MAGIC 0x49505031u /* "IPP1" */

static void inc_sat(uint32_t *counter)
{
    if (*counter != UINT32_MAX) {
        *counter += 1u;
    }
}

static void add_steps_sat(int32_t *total, int8_t steps)
{
    if (steps > 0 && *total != INT32_MAX) {
        *total += 1;
    } else if (steps < 0 && *total != INT32_MIN) {
        *total -= 1;
    }
}

/* Clears the diagnostic view of the current sample and restarts the timeline.
 * Core states must already have been reset through the core APIs. */
static void neutralize(input_pipeline *p)
{
    p->have_time = false;
    p->last_ms = 0;
    p->raw_mask = 0u;
    p->stable_mask = 0u;
    p->armed_mask = 0u;
    p->movement_enable = false;
}

static void reset_cores(input_pipeline *p)
{
    for (uint32_t i = 0u; i < INPUT_PIPELINE_BUTTON_COUNT; ++i) {
        controller_button_reset(&p->buttons[i]);
    }
    controller_encoder_reset(&p->encoder);
}

input_pipeline_status input_pipeline_init(input_pipeline *pipeline,
                                          const input_pipeline_config *config)
{
    if (pipeline == NULL) {
        return INPUT_PIPELINE_INVALID_ARGUMENT;
    }
    memset(pipeline, 0, sizeof(*pipeline));
    if (config == NULL || config->button.press_ms == 0u ||
        config->button.release_ms == 0u || config->button.maximum_gap_ms == 0u ||
        config->button.maximum_gap_ms == UINT32_MAX ||
        !controller_encoder_config_valid(&config->encoder)) {
        return INPUT_PIPELINE_INVALID_ARGUMENT;
    }
    pipeline->config = *config;
    reset_cores(pipeline);
    neutralize(pipeline);
    pipeline->magic = PIPELINE_MAGIC;
    return INPUT_PIPELINE_OK;
}

input_pipeline_status input_pipeline_step(input_pipeline *pipeline, int64_t now_ms,
                                          bool sample_valid, uint8_t active_mask)
{
    input_pipeline *p = pipeline;
    controller_button_status bstatus[INPUT_PIPELINE_BUTTON_COUNT];
    controller_button_output bout[INPUT_PIPELINE_BUTTON_COUNT];
    controller_encoder_status estatus;
    controller_encoder_output eout;
    uint64_t elapsed = 0u;
    bool restarted;
    bool ok = true;

    if (p == NULL || p->magic != PIPELINE_MAGIC) {
        return INPUT_PIPELINE_INVALID_ARGUMENT;
    }

    /* Time first: a bad clock makes the sample unusable regardless of level. */
    if (now_ms < 0 || (p->have_time && now_ms < p->last_ms)) {
        reset_cores(p);
        neutralize(p);
        inc_sat(&p->time_fault_count);
        return INPUT_PIPELINE_TIME_FAULT;
    }
    restarted = !p->have_time;
    if (!restarted) {
        elapsed = (uint64_t)now_ms - (uint64_t)p->last_ms;
        p->last_elapsed_ms = elapsed;
        if (elapsed > p->max_elapsed_ms) {
            p->max_elapsed_ms = elapsed;
        }
        /* Detected in 64 bits before any narrowing to the core's uint32_t. */
        if (elapsed > (uint64_t)p->config.button.maximum_gap_ms) {
            reset_cores(p);
            neutralize(p);
            inc_sat(&p->gap_fault_count);
            return INPUT_PIPELINE_GAP_FAULT;
        }
    } else {
        p->last_elapsed_ms = 0u;
    }

    if (!sample_valid) {
        /* The cores reset themselves on input_valid == false. */
        for (uint32_t i = 0u; i < INPUT_PIPELINE_BUTTON_COUNT; ++i) {
            (void)controller_button_update(&p->config.button, &p->buttons[i], false,
                                           false, true, 0u, &bout[i]);
        }
        (void)controller_encoder_update(&p->config.encoder, &p->encoder, 0u, false, true,
                                        &eout);
        neutralize(p);
        inc_sat(&p->input_invalid_count);
        return INPUT_PIPELINE_INPUT_INVALID;
    }

    for (uint32_t i = 0u; i < INPUT_PIPELINE_BUTTON_COUNT; ++i) {
        bstatus[i] = controller_button_update(&p->config.button, &p->buttons[i],
                                              (active_mask & (1u << i)) != 0u, true, true,
                                              (uint32_t)elapsed, &bout[i]);
        if (bstatus[i] != CONTROLLER_BUTTON_OK &&
            bstatus[i] != CONTROLLER_BUTTON_WAITING_TO_ARM) {
            ok = false;
        }
    }
    estatus = controller_encoder_update(
        &p->config.encoder, &p->encoder,
        (uint8_t)((((active_mask >> INPUT_PIPELINE_BIT_ENC_A) & 1u) << 1) |
                  ((active_mask >> INPUT_PIPELINE_BIT_ENC_B) & 1u)),
        true, true, &eout);
    if (estatus != CONTROLLER_ENCODER_OK && estatus != CONTROLLER_ENCODER_BASELINE &&
        estatus != CONTROLLER_ENCODER_INVALID_TRANSITION) {
        ok = false;
    }
    if (!ok) {
        reset_cores(p);
        neutralize(p);
        inc_sat(&p->core_error_count);
        return INPUT_PIPELINE_CORE_ERROR;
    }

    /* Commit only after every core accepted the sample. */
    p->have_time = true;
    p->last_ms = now_ms;
    p->raw_mask = (uint8_t)(active_mask & INPUT_PIPELINE_INPUT_MASK);
    p->stable_mask = 0u;
    p->armed_mask = 0u;
    for (uint32_t i = 0u; i < INPUT_PIPELINE_BUTTON_COUNT; ++i) {
        if (bout[i].pressed) {
            p->stable_mask = (uint8_t)(p->stable_mask | (1u << i));
        }
        if (bout[i].armed) {
            p->armed_mask = (uint8_t)(p->armed_mask | (1u << i));
        }
        if (bout[i].pressed_edge) {
            inc_sat(&p->press_count[i]);
        }
        if (bout[i].released_edge) {
            inc_sat(&p->release_count[i]);
        }
    }
    /* Same raw sample as the update: a raw release stops movement at once. */
    p->movement_enable = controller_button_movement_enable(
        bstatus[INPUT_PIPELINE_BIT_ENABLE], &bout[INPUT_PIPELINE_BIT_ENABLE],
        (active_mask & (1u << INPUT_PIPELINE_BIT_ENABLE)) != 0u, true);
    if (estatus == CONTROLLER_ENCODER_INVALID_TRANSITION) {
        inc_sat(&p->encoder_invalid_count);
    } else {
        add_steps_sat(&p->encoder_total, eout.steps);
    }
    return restarted ? INPUT_PIPELINE_RESTARTED : INPUT_PIPELINE_OK;
}
