/* runtime_snapshot.c - see runtime_snapshot.h. */
#include "runtime_snapshot.h"

#include <stddef.h>
#include <string.h>

bool rt_age_us(int64_t now_us, int64_t then_us, int64_t *age_us)
{
    if (age_us != NULL) {
        *age_us = -1;
    }
    /* Sign and order first: both nonnegative and then <= now, so the
     * difference is in [0, INT64_MAX] and cannot overflow. */
    if (age_us == NULL || now_us < 0 || then_us < 0 || then_us > now_us) {
        return false;
    }
    *age_us = now_us - then_us;
    return true;
}

void rt_sat_inc_u32(uint32_t *counter)
{
    if (*counter != UINT32_MAX) {
        *counter += 1u;
    }
}

static bool axis_pair_consistent(const rt_axis_snapshot_t *s)
{
    if (!s->pair_valid) {
        /* No invented sample: an invalid pair carries no codes or times. */
        return s->sequence == 0u && s->x_code == 0 && s->y_code == 0 &&
               s->x_start_us == 0 && s->x_done_us == 0 && s->y_start_us == 0 &&
               s->y_done_us == 0;
    }
    return s->sequence != 0u && s->x_start_us >= 0 && s->x_start_us < s->x_done_us &&
           s->x_done_us <= s->y_start_us && s->y_start_us < s->y_done_us &&
           s->y_done_us <= s->published_us;
}

static bool engine_running(uint8_t state)
{
    return state == JOYSTICK_ACQ_STATE_IDLE || state == JOYSTICK_ACQ_STATE_START ||
           state == JOYSTICK_ACQ_STATE_VERIFY || state == JOYSTICK_ACQ_STATE_POLL ||
           state == JOYSTICK_ACQ_STATE_RESULT;
}

rt_class_t rt_classify_axis(const rt_axis_snapshot_t *s, bool present, int64_t now_us,
                            int64_t *age_us, int64_t *heartbeat_age_us)
{
    int64_t hb = -1;
    int64_t age = -1;
    rt_class_t c;

    if (!present || s == NULL || s->magic != RT_AXIS_MAGIC) {
        c = RT_CLASS_ABSENT;
    } else if (now_us < 0) {
        c = RT_CLASS_CLOCK_INVALID;
    } else if (s->owner_state == RT_OWNER_INIT_FAILED) {
        c = RT_CLASS_INIT_FAILED;
    } else if ((s->owner_state != RT_OWNER_RUNNING && s->owner_state != RT_OWNER_FAULTED) ||
               s->published_us < 0 || !axis_pair_consistent(s)) {
        c = RT_CLASS_MALFORMED;
    } else if (s->owner_state == RT_OWNER_FAULTED || !engine_running(s->engine_state) ||
               s->engine_fault != JOYSTICK_ACQ_FAULT_NONE ||
               s->adapter_fault != 0u || s->bus_status != ADS1115_BUS_OK ||
               s->sdk_err != 0) {
        c = RT_CLASS_FAULT;
    } else if (!rt_age_us(now_us, s->published_us, &hb)) {
        c = RT_CLASS_FUTURE; /* pair times <= published_us, checked above */
    } else if (hb > RT_AXIS_HEARTBEAT_LIMIT_US) {
        c = RT_CLASS_OWNER_SILENT;
    } else if (!s->pair_valid) {
        c = RT_CLASS_NO_SAMPLE;
    } else {
        (void)rt_age_us(now_us, s->x_start_us, &age); /* x_start <= published <= now */
        c = (age > RT_AXIS_STALE_LIMIT_US) ? RT_CLASS_STALE : RT_CLASS_FRESH;
    }
    if (age_us != NULL) {
        *age_us = age;
    }
    if (heartbeat_age_us != NULL) {
        *heartbeat_age_us = hb;
    }
    return c;
}

rt_class_t rt_classify_digital(const rt_digital_snapshot_t *s, bool present, int64_t now_us,
                               int64_t *age_us)
{
    int64_t age = -1;
    rt_class_t c;

    if (!present || s == NULL || s->magic != RT_DIGITAL_MAGIC) {
        c = RT_CLASS_ABSENT;
    } else if (now_us < 0) {
        c = RT_CLASS_CLOCK_INVALID;
    } else if (s->owner_state == RT_OWNER_INIT_FAILED) {
        c = RT_CLASS_INIT_FAILED;
    } else if (s->owner_state != RT_OWNER_RUNNING || s->sample_us < 0) {
        c = RT_CLASS_MALFORMED;
    } else if (!s->gpio_valid || (s->step_status != INPUT_PIPELINE_OK &&
                                  s->step_status != INPUT_PIPELINE_RESTARTED)) {
        c = RT_CLASS_FAULT; /* sample discarded by adapter or pipeline */
    } else if (!rt_age_us(now_us, s->sample_us, &age)) {
        c = RT_CLASS_FUTURE;
    } else {
        c = (age > RT_DIGITAL_MAX_AGE_US) ? RT_CLASS_STALE : RT_CLASS_FRESH;
    }
    if (age_us != NULL) {
        *age_us = age;
    }
    return c;
}

void rt_evaluate(const rt_axis_snapshot_t *axis, bool axis_present,
                 const rt_digital_snapshot_t *digital, bool digital_present,
                 int64_t now_us, rt_eval_t *out)
{
    if (out == NULL) {
        return;
    }
    out->axis = rt_classify_axis(axis, axis_present, now_us, &out->axis_age_us,
                                 &out->axis_heartbeat_age_us);
    out->digital = rt_classify_digital(digital, digital_present, now_us, &out->digital_age_us);
    out->digital_enable = out->digital == RT_CLASS_FRESH && digital->movement_enable;
    out->combined_enable = out->axis == RT_CLASS_FRESH && out->digital_enable;
}

const char *rt_class_name(rt_class_t c)
{
    switch (c) {
    case RT_CLASS_ABSENT: return "ABSENT";
    case RT_CLASS_CLOCK_INVALID: return "CLOCK_INVALID";
    case RT_CLASS_INIT_FAILED: return "INIT_FAILED";
    case RT_CLASS_MALFORMED: return "MALFORMED";
    case RT_CLASS_FAULT: return "FAULT";
    case RT_CLASS_FUTURE: return "FUTURE";
    case RT_CLASS_OWNER_SILENT: return "OWNER_SILENT";
    case RT_CLASS_NO_SAMPLE: return "NO_SAMPLE";
    case RT_CLASS_STALE: return "STALE";
    case RT_CLASS_FRESH: return "FRESH";
    default: return "UNKNOWN";
    }
}

void rt_axis_fill_from_engine(rt_axis_snapshot_t *s, const joystick_acq_t *acq,
                              const joystick_acq_pair_t *pair, int64_t published_us)
{
    s->magic = RT_AXIS_MAGIC;
    s->owner_state = RT_OWNER_RUNNING;
    rt_sat_inc_u32(&s->publish_count);
    s->published_us = published_us;

    s->engine_state = (uint8_t)acq->state;
    s->engine_fault = (uint8_t)acq->fault;
    s->driver_status = (int32_t)acq->fault_driver_status;
    s->fault_config_raw = acq->fault_config_raw;
    s->skipped_periods = acq->skipped_periods;

    /* Copy the engine's own complete pair; timestamps are never refreshed
     * here. A fault/stop forces invalid immediately. */
    if (pair != NULL && pair->valid && engine_running(s->engine_state)) {
        s->pair_valid = true;
        s->sequence = pair->sequence;
        s->x_code = pair->x_code;
        s->y_code = pair->y_code;
        s->x_start_us = pair->x_start_us;
        s->x_done_us = pair->x_done_us;
        s->y_start_us = pair->y_start_us;
        s->y_done_us = pair->y_done_us;
    } else {
        s->pair_valid = false;
        s->sequence = 0u;
        s->x_code = 0;
        s->y_code = 0;
        s->x_start_us = 0;
        s->x_done_us = 0;
        s->y_start_us = 0;
        s->y_done_us = 0;
    }
}

void rt_axis_mark_init_failed(rt_axis_snapshot_t *s, uint8_t stage, int32_t result,
                              int64_t published_us)
{
    s->magic = RT_AXIS_MAGIC;
    s->owner_state = RT_OWNER_INIT_FAILED;
    s->init_stage = stage;
    s->init_result = result;
    rt_sat_inc_u32(&s->publish_count);
    s->published_us = published_us;
    s->pair_valid = false;
    s->sequence = 0u;
    s->x_code = 0;
    s->y_code = 0;
    s->x_start_us = 0;
    s->x_done_us = 0;
    s->y_start_us = 0;
    s->y_done_us = 0;
}

void rt_digital_fill_from_pipeline(rt_digital_snapshot_t *s, const input_pipeline *p,
                                   input_pipeline_status step_status, bool gpio_valid,
                                   int64_t sample_us)
{
    s->magic = RT_DIGITAL_MAGIC;
    s->owner_state = RT_OWNER_RUNNING;
    rt_sat_inc_u32(&s->publish_count);
    s->sample_us = sample_us;
    s->gpio_valid = gpio_valid;
    s->step_status = (int32_t)step_status;
    /* Only the pipeline's diagnostic fields, never its core objects. */
    s->raw_mask = p->raw_mask;
    s->stable_mask = p->stable_mask;
    s->armed_mask = p->armed_mask;
    s->movement_enable = p->movement_enable;
    s->last_elapsed_ms = p->last_elapsed_ms;
    s->max_elapsed_ms = p->max_elapsed_ms;
    memcpy(s->press_count, p->press_count, sizeof s->press_count);
    memcpy(s->release_count, p->release_count, sizeof s->release_count);
    s->encoder_total = p->encoder_total;
    s->encoder_invalid_count = p->encoder_invalid_count;
    s->gap_fault_count = p->gap_fault_count;
    s->time_fault_count = p->time_fault_count;
    s->input_invalid_count = p->input_invalid_count;
    s->core_error_count = p->core_error_count;
}

void rt_digital_mark_init_failed(rt_digital_snapshot_t *s, uint8_t stage, int32_t result,
                                 int64_t sample_us)
{
    s->magic = RT_DIGITAL_MAGIC;
    s->owner_state = RT_OWNER_INIT_FAILED;
    s->init_stage = stage;
    s->init_result = result;
    rt_sat_inc_u32(&s->publish_count);
    s->sample_us = sample_us;
    s->gpio_valid = false;
    s->movement_enable = false;
}
