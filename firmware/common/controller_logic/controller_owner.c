#include "controller_owner.h"
#include <stddef.h>
#include <string.h>

static void saturating_increment(uint32_t *counter)
{
    if (*counter != UINT32_MAX) ++*counter;
}

static bool single_button(unsigned button)
{
    return button == CONTROLLER_REPORT_BUTTON_LEFT || button == CONTROLLER_REPORT_BUTTON_RIGHT ||
           button == CONTROLLER_REPORT_BUTTON_MIDDLE;
}

static bool event_valid(const controller_owner_event *e)
{
    if (e->kind == CONTROLLER_OWNER_EVENT_BUTTON)
        return single_button(e->button) && (e->value == 0 || e->value == 1);
    if (e->kind == CONTROLLER_OWNER_EVENT_WHEEL)
        return e->button == 0 && e->value != 0 && e->value >= -CONTROLLER_REPORT_WHEEL_MAX;
    return false;
}

static bool owner_valid(const controller_owner *o)
{
    int i;
    if (o == NULL) return false;
    if (o->phase < CONTROLLER_OWNER_PHASE_DISCONNECTED || o->phase > CONTROLLER_OWNER_PHASE_ACTIVE)
        return false;
    if (o->capacity == 0 || (unsigned)o->capacity > CONTROLLER_OWNER_QUEUE_MAX ||
        o->head >= o->capacity ||
        o->count > o->capacity)
        return false;
    if (((unsigned)o->acked_buttons | (unsigned)o->queued_buttons | (unsigned)o->flight_buttons) &
        ~CONTROLLER_REPORT_BUTTON_MASK)
        return false;
    if (o->motion_pending > 1 || o->abandoned > 1 || o->flight_has_event > 1 ||
        o->in_flight > CONTROLLER_OWNER_FLIGHT_ACTIVE)
        return false;
    if (o->motion_pending != 0 &&
        (o->motion_x < -CONTROLLER_REPORT_XY_MAX || o->motion_y < -CONTROLLER_REPORT_XY_MAX ||
         (o->motion_x == 0 && o->motion_y == 0)))
        return false;
    if (o->motion_pending == 0 && (o->motion_x != 0 || o->motion_y != 0)) return false;
    if (o->in_flight == CONTROLLER_OWNER_FLIGHT_NONE &&
        (o->abandoned != 0 || o->flight_has_event != 0 || o->flight_buttons != 0))
        return false;
    if (o->in_flight != CONTROLLER_OWNER_FLIGHT_NONE && o->token == 0) return false;
    /* A live (not abandoned) submission must match the phase. */
    if (o->in_flight != CONTROLLER_OWNER_FLIGHT_NONE && o->abandoned == 0) {
        if (o->in_flight == CONTROLLER_OWNER_FLIGHT_NEUTRAL &&
            o->phase != CONTROLLER_OWNER_PHASE_NEUTRAL_IN_FLIGHT)
            return false;
        if (o->in_flight == CONTROLLER_OWNER_FLIGHT_ACTIVE &&
            o->phase != CONTROLLER_OWNER_PHASE_ACTIVE)
            return false;
        if (o->flight_has_event != 0 && o->count == 0) return false;
    } else if (o->phase == CONTROLLER_OWNER_PHASE_NEUTRAL_IN_FLIGHT) {
        return false;
    }
    if (o->abandoned != 0 && o->flight_has_event != 0) return false;
    if (o->phase == CONTROLLER_OWNER_PHASE_DISCONNECTED && o->in_flight != 0) return false;
    /* Pending input exists only while ACTIVE. */
    if (o->phase != CONTROLLER_OWNER_PHASE_ACTIVE && (o->count != 0 || o->motion_pending != 0))
        return false;
    for (i = 0; i < o->count; ++i)
        if (!event_valid(&o->queue[(o->head + i) % o->capacity])) return false;
    return true;
}

/* P7: drop pending input; keep counters and the in-flight token. */
static void clear_pending(controller_owner *o)
{
    o->head = 0;
    o->count = 0;
    o->motion_pending = 0;
    o->motion_x = 0;
    o->motion_y = 0;
    o->queued_buttons = o->acked_buttons;
    if (o->in_flight != CONTROLLER_OWNER_FLIGHT_NONE) {
        o->abandoned = 1;
        o->flight_has_event = 0;
    }
}

static void require_neutral(controller_owner *o)
{
    clear_pending(o);
    if (o->phase != CONTROLLER_OWNER_PHASE_DISCONNECTED)
        o->phase = (uint8_t)CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED;
}

controller_owner_status controller_owner_init(controller_owner *owner, uint8_t capacity)
{
    if (owner == NULL) return CONTROLLER_OWNER_INVALID_ARGUMENT;
    memset(owner, 0, sizeof *owner);
    if (capacity == 0 || (unsigned)capacity > CONTROLLER_OWNER_QUEUE_MAX)
        return CONTROLLER_OWNER_INVALID_ARGUMENT; /* phase 0: unusable */
    owner->phase = (uint8_t)CONTROLLER_OWNER_PHASE_DISCONNECTED;
    owner->capacity = capacity;
    return CONTROLLER_OWNER_OK;
}

controller_owner_status controller_owner_set_link(controller_owner *owner, bool ready)
{
    if (!owner_valid(owner)) return CONTROLLER_OWNER_INVALID_ARGUMENT;
    if (!ready) {
        /* The link is gone: no completion is expected; any late one is stale. */
        clear_pending(owner);
        owner->in_flight = (uint8_t)CONTROLLER_OWNER_FLIGHT_NONE;
        owner->abandoned = 0;
        owner->flight_buttons = 0;
        owner->acked_buttons = 0;
        owner->queued_buttons = 0;
        owner->phase = (uint8_t)CONTROLLER_OWNER_PHASE_DISCONNECTED;
    } else if (owner->phase == CONTROLLER_OWNER_PHASE_DISCONNECTED) {
        owner->phase = (uint8_t)CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED;
    }
    return CONTROLLER_OWNER_OK;
}

controller_owner_status controller_owner_fault(controller_owner *owner)
{
    if (!owner_valid(owner)) return CONTROLLER_OWNER_INVALID_ARGUMENT;
    require_neutral(owner);
    return CONTROLLER_OWNER_OK;
}

static controller_owner_status input_gate(const controller_owner *owner)
{
    if (!owner_valid(owner)) return CONTROLLER_OWNER_INVALID_ARGUMENT;
    if (owner->phase == CONTROLLER_OWNER_PHASE_DISCONNECTED) return CONTROLLER_OWNER_NOT_CONNECTED;
    if (owner->phase != CONTROLLER_OWNER_PHASE_ACTIVE) return CONTROLLER_OWNER_GATED;
    return CONTROLLER_OWNER_OK;
}

static controller_owner_status append(controller_owner *o, uint8_t kind, uint8_t button,
                                      int8_t value)
{
    controller_owner_event *e;
    if (o->count == o->capacity) {
        saturating_increment(&o->overflow_count);
        require_neutral(o);
        return CONTROLLER_OWNER_QUEUE_OVERFLOW;
    }
    e = &o->queue[(o->head + o->count) % o->capacity];
    e->kind = kind;
    e->button = button;
    e->value = value;
    ++o->count;
    return CONTROLLER_OWNER_OK;
}

controller_owner_status controller_owner_push_button(controller_owner *owner, uint8_t button,
                                                     bool pressed)
{
    controller_owner_status status = input_gate(owner);
    bool queued_pressed;
    if (status != CONTROLLER_OWNER_OK) return status;
    if (!single_button(button)) return CONTROLLER_OWNER_INVALID_EVENT;
    queued_pressed = ((unsigned)owner->queued_buttons & (unsigned)button) != 0;
    if (queued_pressed == pressed) return CONTROLLER_OWNER_INVALID_EVENT; /* P5 */
    status = append(owner, (uint8_t)CONTROLLER_OWNER_EVENT_BUTTON, button,
                    (int8_t)(pressed ? 1 : 0));
    if (status == CONTROLLER_OWNER_OK)
        owner->queued_buttons = (uint8_t)(pressed ?
            ((unsigned)owner->queued_buttons | (unsigned)button) :
            ((unsigned)owner->queued_buttons & ~(unsigned)button));
    return status;
}

controller_owner_status controller_owner_push_wheel(controller_owner *owner, int8_t steps)
{
    controller_owner_status status = input_gate(owner);
    controller_owner_event *tail;
    int sum;
    if (status != CONTROLLER_OWNER_OK) return status;
    if (steps == 0 || steps < -CONTROLLER_REPORT_WHEEL_MAX) return CONTROLLER_OWNER_INVALID_EVENT;
    if (owner->count != 0) {
        tail = &owner->queue[(owner->head + owner->count - 1) % owner->capacity];
        sum = (int)tail->value + (int)steps;
        /* P4: never into the in-flight head entry (count == 1 while it is). */
        if (tail->kind == CONTROLLER_OWNER_EVENT_WHEEL && (tail->value > 0) == (steps > 0) &&
            sum >= -CONTROLLER_REPORT_WHEEL_MAX && sum <= CONTROLLER_REPORT_WHEEL_MAX &&
            !(owner->flight_has_event != 0 && owner->count == 1)) {
            tail->value = (int8_t)sum;
            return CONTROLLER_OWNER_OK;
        }
    }
    return append(owner, (uint8_t)CONTROLLER_OWNER_EVENT_WHEEL, 0, steps);
}

controller_owner_status controller_owner_post_motion(controller_owner *owner, int16_t x,
                                                     int16_t y)
{
    controller_owner_status status = input_gate(owner);
    if (status != CONTROLLER_OWNER_OK) return status;
    if (x < -CONTROLLER_REPORT_XY_MAX || y < -CONTROLLER_REPORT_XY_MAX)
        return CONTROLLER_OWNER_INVALID_EVENT;
    if (x == 0 && y == 0) {
        owner->motion_pending = 0;
    } else if (owner->motion_pending != 0) {
        saturating_increment(&owner->motion_overwrite_count); /* P2 */
    }
    owner->motion_pending = (uint8_t)(x != 0 || y != 0);
    owner->motion_x = x;
    owner->motion_y = y;
    return CONTROLLER_OWNER_OK;
}

static uint32_t next_token(controller_owner *o)
{
    ++o->token; /* prepare rejects exhaustion; never reuse a token */
    return o->token;
}

controller_owner_status controller_owner_prepare(controller_owner *owner,
                                                 controller_report *report, uint32_t *token)
{
    const controller_owner_event *head;
    unsigned buttons;
    if (report != NULL) memset(report, 0, sizeof *report);
    if (token != NULL) *token = 0;
    if (report == NULL || token == NULL || !owner_valid(owner))
        return CONTROLLER_OWNER_INVALID_ARGUMENT;
    if (owner->phase == CONTROLLER_OWNER_PHASE_DISCONNECTED) return CONTROLLER_OWNER_NOT_CONNECTED;
    if (owner->in_flight != CONTROLLER_OWNER_FLIGHT_NONE) return CONTROLLER_OWNER_BUSY;
    if (owner->token == UINT32_MAX) {
        require_neutral(owner);
        return CONTROLLER_OWNER_TOKEN_EXHAUSTED;
    }
    if (owner->phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED) {
        owner->phase = (uint8_t)CONTROLLER_OWNER_PHASE_NEUTRAL_IN_FLIGHT;
        owner->in_flight = (uint8_t)CONTROLLER_OWNER_FLIGHT_NEUTRAL;
        owner->flight_buttons = 0;
        *token = next_token(owner);
        return CONTROLLER_OWNER_OK; /* report already all zero */
    }
    if (owner->phase != CONTROLLER_OWNER_PHASE_ACTIVE ||
        (owner->count == 0 && owner->motion_pending == 0))
        return CONTROLLER_OWNER_NOTHING_TO_SEND;

    buttons = owner->acked_buttons;
    if (owner->count != 0) {
        head = &owner->queue[owner->head];
        if (head->kind == CONTROLLER_OWNER_EVENT_BUTTON)
            buttons = head->value != 0 ? (buttons | (unsigned)head->button) :
                                         (buttons & ~(unsigned)head->button);
        else
            report->wheel = head->value;
        owner->flight_has_event = 1;
    }
    report->buttons = (uint8_t)(buttons & CONTROLLER_REPORT_BUTTON_MASK);
    if (owner->motion_pending != 0) { /* taken now: never replayed (P2) */
        report->x = owner->motion_x;
        report->y = owner->motion_y;
        owner->motion_pending = 0;
        owner->motion_x = 0;
        owner->motion_y = 0;
    }
    owner->in_flight = (uint8_t)CONTROLLER_OWNER_FLIGHT_ACTIVE;
    owner->flight_buttons = report->buttons;
    *token = next_token(owner);
    return CONTROLLER_OWNER_OK;
}

controller_owner_status controller_owner_complete(controller_owner *owner, uint32_t token,
                                                  bool success)
{
    uint8_t kind;
    if (!owner_valid(owner)) return CONTROLLER_OWNER_INVALID_ARGUMENT;
    if (token == 0 || owner->in_flight == CONTROLLER_OWNER_FLIGHT_NONE || token != owner->token)
        return CONTROLLER_OWNER_STALE_COMPLETION;
    kind = owner->in_flight;
    owner->in_flight = (uint8_t)CONTROLLER_OWNER_FLIGHT_NONE;
    owner->flight_buttons = 0;
    if (owner->abandoned != 0) { /* P9: frees the slot only */
        owner->abandoned = 0;
        owner->flight_has_event = 0;
        return CONTROLLER_OWNER_STALE_COMPLETION;
    }
    if (!success) {
        saturating_increment(&owner->failed_submit_count);
        owner->flight_has_event = 0;
        require_neutral(owner);
        return CONTROLLER_OWNER_SUBMIT_FAILED;
    }
    if (kind == CONTROLLER_OWNER_FLIGHT_NEUTRAL) {
        owner->acked_buttons = 0;
        owner->queued_buttons = 0;
        owner->phase = (uint8_t)CONTROLLER_OWNER_PHASE_AWAITING_REARM;
        return CONTROLLER_OWNER_OK;
    }
    /* ACTIVE: the acknowledged mask is what that report carried. */
    {
        unsigned acked = owner->acked_buttons;
        if (owner->flight_has_event != 0) {
            const controller_owner_event *head = &owner->queue[owner->head];
            if (head->kind == CONTROLLER_OWNER_EVENT_BUTTON)
                acked = head->value != 0 ? (acked | (unsigned)head->button) :
                                           (acked & ~(unsigned)head->button);
            owner->head = (uint8_t)((owner->head + 1) % owner->capacity);
            --owner->count;
            owner->flight_has_event = 0;
        }
        owner->acked_buttons = (uint8_t)(acked & CONTROLLER_REPORT_BUTTON_MASK);
    }
    return CONTROLLER_OWNER_OK;
}

controller_owner_status controller_owner_rearm(controller_owner *owner)
{
    if (!owner_valid(owner)) return CONTROLLER_OWNER_INVALID_ARGUMENT;
    if (owner->phase == CONTROLLER_OWNER_PHASE_DISCONNECTED) return CONTROLLER_OWNER_NOT_CONNECTED;
    if (owner->phase != CONTROLLER_OWNER_PHASE_AWAITING_REARM) return CONTROLLER_OWNER_REARM_REJECTED;
    owner->phase = (uint8_t)CONTROLLER_OWNER_PHASE_ACTIVE;
    return CONTROLLER_OWNER_OK;
}
