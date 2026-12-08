/*
 * joystick_acquisition.c - portable sequential X/Y acquisition engine.
 * See joystick_acquisition.h for contract, ownership and design choices.
 * No SDK include, no allocation, no waiting, no retry.
 */
#include "joystick_acquisition.h"

#include <stddef.h>

static void clear_partial(joystick_acq_t *acq)
{
    acq->axis = JOYSTICK_ACQ_AXIS_X;
    acq->chan_start_us = 0;
    acq->polls = 0u;
    acq->partial_x_code = 0;
    acq->partial_x_start_us = 0;
    acq->partial_x_done_us = 0;
}

static void clear_pair(joystick_acq_t *acq)
{
    acq->pair_present = false;
    acq->pair_x = 0;
    acq->pair_y = 0;
    acq->pair_x_start_us = 0;
    acq->pair_x_done_us = 0;
    acq->pair_y_start_us = 0;
    acq->pair_y_done_us = 0;
}

static void clear_fault_info(joystick_acq_t *acq)
{
    acq->fault = JOYSTICK_ACQ_FAULT_NONE;
    acq->fault_driver_status = ADS1115_OK;
    acq->fault_config_raw = 0u;
    acq->fault_axis = JOYSTICK_ACQ_AXIS_X;
}

/* Latch a fault: validity is cleared immediately; partial data discarded. */
static joystick_acq_step_t enter_fault(joystick_acq_t *acq, joystick_acq_fault_t fault,
                                       ads1115_status_t driver_status)
{
    acq->state = JOYSTICK_ACQ_STATE_FAULT;
    acq->fault = fault;
    acq->fault_driver_status = driver_status;
    acq->fault_axis = acq->axis;
    clear_partial(acq);
    clear_pair(acq);
    return JOYSTICK_ACQ_STEP_FAULTED;
}

/* Read the engine clock with sticky negative/reversed/source detection.
 * Returns false after latching a fault. */
static bool read_clock(joystick_acq_t *acq, int64_t *now)
{
    int64_t value = 0;

    if (!acq->now_us(acq->clock_ctx, &value)) {
        (void)enter_fault(acq, JOYSTICK_ACQ_FAULT_CLOCK_SOURCE, ADS1115_OK);
        return false;
    }
    if (value < 0) {
        (void)enter_fault(acq, JOYSTICK_ACQ_FAULT_CLOCK_NEGATIVE, ADS1115_OK);
        return false;
    }
    if (acq->clock_seen && value < acq->clock_last_us) {
        (void)enter_fault(acq, JOYSTICK_ACQ_FAULT_CLOCK_REVERSED, ADS1115_OK);
        return false;
    }
    acq->clock_seen = true;
    acq->clock_last_us = value;
    *now = value;
    return true;
}

static bool valid_dev(const ads1115_dev_t *dev)
{
    return dev != NULL && dev->bus.write != NULL && dev->bus.read != NULL &&
           dev->bus.now_us != NULL && dev->addr7 >= ADS1115_ADDR_GND &&
           dev->addr7 <= ADS1115_ADDR_SCL;
}

static void profile_config(ads1115_config_t *cfg, ads1115_channel_t channel)
{
    cfg->channel = channel;
    cfg->pga = ADS1115_PGA_4_096V;
    cfg->mode = ADS1115_MODE_SINGLE_SHOT;
    cfg->rate = ADS1115_DR_860SPS;
    cfg->comp_mode = ADS1115_COMP_MODE_TRADITIONAL;
    cfg->comp_pol = ADS1115_COMP_POL_ACTIVE_LOW;
    cfg->comp_lat = ADS1115_COMP_LAT_NONLATCHING;
    cfg->comp_que = ADS1115_COMP_QUE_DISABLE;
}

joystick_acq_result_t joystick_acq_init(joystick_acq_t *acq,
                                        const joystick_acq_config_t *cfg)
{
    joystick_acq_t fresh = {0};
    uint16_t encoded = 0u;
    uint32_t deadline = 0u;
    int i;

    if (acq == NULL || cfg == NULL) {
        return JOYSTICK_ACQ_ERR_ARG;
    }
    if (acq->state != JOYSTICK_ACQ_STATE_UNINIT) {
        return JOYSTICK_ACQ_ERR_STATE;
    }
    if (!valid_dev(cfg->dev) || cfg->now_us == NULL) {
        return JOYSTICK_ACQ_ERR_ARG;
    }
    if (cfg->period_us != JOYSTICK_ACQ_PERIOD_US ||
        cfg->stale_limit_us != JOYSTICK_ACQ_STALE_LIMIT_US) {
        return JOYSTICK_ACQ_ERR_UNSUPPORTED;
    }
    profile_config(&fresh.cfg[0], ADS1115_CH_AIN0);
    profile_config(&fresh.cfg[1], ADS1115_CH_AIN1);
    for (i = 0; i < 2; ++i) {
        if (ads1115_project_gain_check(&fresh.cfg[i]) != ADS1115_OK ||
            ads1115_encode_config(&fresh.cfg[i], &encoded) != ADS1115_OK) {
            return JOYSTICK_ACQ_ERR_UNSUPPORTED;
        }
    }
    if (ads1115_conversion_deadline_us(ADS1115_DR_860SPS, &deadline) != ADS1115_OK ||
        deadline == 0u || deadline > ADS1115_MAX_TIMEOUT_US) {
        return JOYSTICK_ACQ_ERR_UNSUPPORTED;
    }

    fresh.state = JOYSTICK_ACQ_STATE_STOPPED;
    fresh.dev = cfg->dev;
    fresh.now_us = cfg->now_us;
    fresh.clock_ctx = cfg->clock_ctx;
    fresh.period_us = cfg->period_us;
    fresh.stale_limit_us = cfg->stale_limit_us;
    fresh.channel_deadline_us = deadline;
    *acq = fresh;
    return JOYSTICK_ACQ_OK;
}

joystick_acq_result_t joystick_acq_restart(joystick_acq_t *acq)
{
    int64_t now = 0;

    if (acq == NULL) {
        return JOYSTICK_ACQ_ERR_ARG;
    }
    if (acq->state != JOYSTICK_ACQ_STATE_STOPPED && acq->state != JOYSTICK_ACQ_STATE_FAULT) {
        return JOYSTICK_ACQ_ERR_STATE;
    }
    if (acq->last_sequence == UINT32_MAX) {
        /* Identity space exhausted; a new pair could only reuse an identity. */
        return JOYSTICK_ACQ_ERR_STATE;
    }
    clear_fault_info(acq);
    clear_partial(acq);
    clear_pair(acq);
    acq->skipped_periods = 0u;
    if (!read_clock(acq, &now)) {
        return JOYSTICK_ACQ_OK; /* state FAULT, recorded */
    }
    acq->next_start_us = now;
    acq->state = JOYSTICK_ACQ_STATE_IDLE;
    return JOYSTICK_ACQ_OK;
}

joystick_acq_result_t joystick_acq_abort(joystick_acq_t *acq)
{
    if (acq == NULL) {
        return JOYSTICK_ACQ_ERR_ARG;
    }
    if (acq->state == JOYSTICK_ACQ_STATE_UNINIT) {
        return JOYSTICK_ACQ_ERR_STATE;
    }
    clear_partial(acq);
    clear_pair(acq);
    clear_fault_info(acq);
    acq->state = JOYSTICK_ACQ_STATE_STOPPED;
    return JOYSTICK_ACQ_OK;
}

/* Advance next_start_us past now on the period grid, skipping missed periods
 * without backlog. Overflow-safe; false on representational exhaustion. */
static bool advance_schedule(joystick_acq_t *acq, int64_t now)
{
    const int64_t period = (int64_t)acq->period_us;
    int64_t late = now - acq->next_start_us; /* both >= 0, now >= next: no overflow */
    int64_t periods = late / period + 1;     /* >= 1, cannot overflow */
    int64_t skipped = periods - 1;

    if (periods > (INT64_MAX - acq->next_start_us) / period) {
        return false;
    }
    acq->next_start_us += periods * period;
    if (skipped > (int64_t)(UINT32_MAX - acq->skipped_periods)) {
        acq->skipped_periods = UINT32_MAX;
    } else {
        acq->skipped_periods += (uint32_t)skipped;
    }
    return true;
}

static joystick_acq_step_t publish(joystick_acq_t *acq, int16_t y_code, int64_t y_done)
{
    if (acq->last_sequence == UINT32_MAX) {
        return enter_fault(acq, JOYSTICK_ACQ_FAULT_SEQUENCE_EXHAUSTED, ADS1115_OK);
    }
    acq->last_sequence += 1u;
    acq->pair_present = true;
    acq->pair_x = acq->partial_x_code;
    acq->pair_y = y_code;
    acq->pair_x_start_us = acq->partial_x_start_us;
    acq->pair_x_done_us = acq->partial_x_done_us;
    acq->pair_y_start_us = acq->chan_start_us;
    acq->pair_y_done_us = y_done;
    clear_partial(acq);
    acq->state = JOYSTICK_ACQ_STATE_IDLE;
    return JOYSTICK_ACQ_STEP_PAIR_PUBLISHED;
}

joystick_acq_step_t joystick_acq_step(joystick_acq_t *acq)
{
    const ads1115_config_t *cfg;
    ads1115_status_t status;
    int64_t before = 0;
    int64_t after = 0;
    int64_t elapsed;
    uint16_t raw = 0u;
    bool ready = false;
    int16_t code = 0;
    joystick_acq_state_t group;

    if (acq == NULL) {
        return JOYSTICK_ACQ_STEP_ERR_ARG;
    }
    switch (acq->state) {
    case JOYSTICK_ACQ_STATE_FAULT:
        return JOYSTICK_ACQ_STEP_FAULTED;
    case JOYSTICK_ACQ_STATE_UNINIT:
    case JOYSTICK_ACQ_STATE_STOPPED:
        return JOYSTICK_ACQ_STEP_STOPPED;
    case JOYSTICK_ACQ_STATE_IDLE:
    case JOYSTICK_ACQ_STATE_START:
    case JOYSTICK_ACQ_STATE_VERIFY:
    case JOYSTICK_ACQ_STATE_POLL:
    case JOYSTICK_ACQ_STATE_RESULT:
        break;
    default:
        return enter_fault(acq, JOYSTICK_ACQ_FAULT_DRIVER, ADS1115_ERR_ARG);
    }

    /* Clock check BEFORE the group. */
    if (!read_clock(acq, &before)) {
        return JOYSTICK_ACQ_STEP_FAULTED;
    }

    if (acq->state == JOYSTICK_ACQ_STATE_IDLE) {
        if (before < acq->next_start_us) {
            return JOYSTICK_ACQ_STEP_NOT_DUE;
        }
        if (acq->last_sequence == UINT32_MAX) {
            /* No identity left for this pair: fail before any bus activity. */
            return enter_fault(acq, JOYSTICK_ACQ_FAULT_SEQUENCE_EXHAUSTED, ADS1115_OK);
        }
        if (!advance_schedule(acq, before)) {
            return enter_fault(acq, JOYSTICK_ACQ_FAULT_SCHEDULE_EXHAUSTED, ADS1115_OK);
        }
        clear_partial(acq);
        acq->state = JOYSTICK_ACQ_STATE_START; /* X start group in this call */
    }

    group = acq->state;
    if (group == JOYSTICK_ACQ_STATE_START) {
        /* Channel deadline starts at this pre-start clock read. */
        acq->chan_start_us = before;
        acq->polls = 0u;
    } else if (before - acq->chan_start_us >= (int64_t)acq->channel_deadline_us) {
        /* No new group at/after expiry. */
        return enter_fault(acq, JOYSTICK_ACQ_FAULT_DEADLINE, ADS1115_ERR_TIMEOUT);
    }

    cfg = &acq->cfg[acq->axis];
    switch (group) {
    case JOYSTICK_ACQ_STATE_START:
        status = ads1115_start_single_shot(acq->dev, cfg);
        break;
    case JOYSTICK_ACQ_STATE_VERIFY:
        status = ads1115_verify_config(acq->dev, cfg, &raw);
        break;
    case JOYSTICK_ACQ_STATE_POLL:
        status = ads1115_conversion_ready(acq->dev, &ready);
        break;
    default: /* JOYSTICK_ACQ_STATE_RESULT */
        status = ads1115_read_conversion(acq->dev, &code);
        break;
    }
    if (status == ADS1115_ERR_CONFIG_MISMATCH) {
        joystick_acq_step_t r = enter_fault(acq, JOYSTICK_ACQ_FAULT_CONFIG_MISMATCH, status);
        acq->fault_config_raw = raw;
        return r;
    }
    if (status != ADS1115_OK) {
        return enter_fault(acq, JOYSTICK_ACQ_FAULT_DRIVER, status);
    }

    /* Clock check AFTER the group; equality expires. */
    if (!read_clock(acq, &after)) {
        return JOYSTICK_ACQ_STEP_FAULTED;
    }
    elapsed = after - acq->chan_start_us;
    if (elapsed >= (int64_t)acq->channel_deadline_us) {
        return enter_fault(acq, JOYSTICK_ACQ_FAULT_DEADLINE, ADS1115_ERR_TIMEOUT);
    }

    switch (group) {
    case JOYSTICK_ACQ_STATE_START:
        acq->state = JOYSTICK_ACQ_STATE_VERIFY;
        return JOYSTICK_ACQ_STEP_WORKING;
    case JOYSTICK_ACQ_STATE_VERIFY:
        acq->state = JOYSTICK_ACQ_STATE_POLL;
        return JOYSTICK_ACQ_STEP_WORKING;
    case JOYSTICK_ACQ_STATE_POLL:
        acq->polls += 1u;
        if (ready) {
            acq->state = JOYSTICK_ACQ_STATE_RESULT;
            return JOYSTICK_ACQ_STEP_WORKING;
        }
        if (acq->polls >= JOYSTICK_ACQ_MAX_READY_POLLS) {
            return enter_fault(acq, elapsed == 0 ? JOYSTICK_ACQ_FAULT_CLOCK_FROZEN
                                                 : JOYSTICK_ACQ_FAULT_POLL_LIMIT,
                               elapsed == 0 ? ADS1115_ERR_CLOCK : ADS1115_ERR_POLL_LIMIT);
        }
        return JOYSTICK_ACQ_STEP_WORKING;
    default: /* RESULT */
        if (elapsed == 0) {
            /* A real conversion cannot complete in zero time; also guarantees
             * distinct X/Y timestamps. */
            return enter_fault(acq, JOYSTICK_ACQ_FAULT_CLOCK_FROZEN, ADS1115_ERR_CLOCK);
        }
        if (acq->axis == JOYSTICK_ACQ_AXIS_X) {
            acq->partial_x_code = code;
            acq->partial_x_start_us = acq->chan_start_us;
            acq->partial_x_done_us = after;
            acq->axis = JOYSTICK_ACQ_AXIS_Y;
            acq->state = JOYSTICK_ACQ_STATE_START;
            return JOYSTICK_ACQ_STEP_WORKING;
        }
        return publish(acq, code, after);
    }
}

bool joystick_acq_next_due_us(const joystick_acq_t *acq, int64_t *due_us)
{
    if (due_us != NULL) {
        *due_us = 0;
    }
    if (acq == NULL || due_us == NULL) {
        return false;
    }
    switch (acq->state) {
    case JOYSTICK_ACQ_STATE_IDLE:
        *due_us = acq->next_start_us;
        return true;
    default:
        return false;
    }
}

joystick_acq_result_t joystick_acq_get_pair(joystick_acq_t *acq, int64_t now_us,
                                            joystick_acq_pair_t *out)
{
    joystick_acq_pair_t pair = {0};
    int64_t age;

    if (out != NULL) {
        *out = pair;
    }
    if (acq == NULL || out == NULL) {
        return JOYSTICK_ACQ_ERR_ARG;
    }
    if (acq->state == JOYSTICK_ACQ_STATE_UNINIT) {
        return JOYSTICK_ACQ_ERR_STATE;
    }
    if (acq->state == JOYSTICK_ACQ_STATE_FAULT || acq->state == JOYSTICK_ACQ_STATE_STOPPED ||
        !acq->pair_present) {
        return JOYSTICK_ACQ_OK;
    }
    if (now_us < 0) {
        (void)enter_fault(acq, JOYSTICK_ACQ_FAULT_CLOCK_NEGATIVE, ADS1115_OK);
        return JOYSTICK_ACQ_OK;
    }
    if (acq->clock_seen && now_us < acq->clock_last_us) {
        (void)enter_fault(acq, JOYSTICK_ACQ_FAULT_CLOCK_REVERSED, ADS1115_OK);
        return JOYSTICK_ACQ_OK;
    }
    acq->clock_seen = true;
    acq->clock_last_us = now_us;
    age = now_us - acq->pair_x_start_us; /* >= 0: x_start <= baseline <= now */
    if (age < 0 || age > (int64_t)acq->stale_limit_us) {
        return JOYSTICK_ACQ_OK; /* stale: invalid, all zero */
    }
    pair.valid = true;
    pair.sequence = acq->last_sequence;
    pair.x_code = acq->pair_x;
    pair.y_code = acq->pair_y;
    pair.x_start_us = acq->pair_x_start_us;
    pair.x_done_us = acq->pair_x_done_us;
    pair.y_start_us = acq->pair_y_start_us;
    pair.y_done_us = acq->pair_y_done_us;
    pair.age_us = age;
    *out = pair;
    return JOYSTICK_ACQ_OK;
}

const char *joystick_acq_fault_name(joystick_acq_fault_t fault)
{
    switch (fault) {
    case JOYSTICK_ACQ_FAULT_NONE: return "NONE";
    case JOYSTICK_ACQ_FAULT_CLOCK_SOURCE: return "CLOCK_SOURCE";
    case JOYSTICK_ACQ_FAULT_CLOCK_NEGATIVE: return "CLOCK_NEGATIVE";
    case JOYSTICK_ACQ_FAULT_CLOCK_REVERSED: return "CLOCK_REVERSED";
    case JOYSTICK_ACQ_FAULT_CLOCK_FROZEN: return "CLOCK_FROZEN";
    case JOYSTICK_ACQ_FAULT_POLL_LIMIT: return "POLL_LIMIT";
    case JOYSTICK_ACQ_FAULT_DEADLINE: return "DEADLINE";
    case JOYSTICK_ACQ_FAULT_DRIVER: return "DRIVER";
    case JOYSTICK_ACQ_FAULT_CONFIG_MISMATCH: return "CONFIG_MISMATCH";
    case JOYSTICK_ACQ_FAULT_SCHEDULE_EXHAUSTED: return "SCHEDULE_EXHAUSTED";
    case JOYSTICK_ACQ_FAULT_SEQUENCE_EXHAUSTED: return "SEQUENCE_EXHAUSTED";
    default: return "UNKNOWN";
    }
}
