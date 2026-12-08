/* br_policy.c - see br_policy.h. Pure C17; one owner per object. */
#include "br_policy.h"

#include <string.h>

static void sat_inc(uint32_t *c)
{
    if (*c != UINT32_MAX) {
        (*c)++;
    }
}

/* ------------------------------ producer ------------------------------ */

void br_producer_init(br_producer_t *p)
{
    memset(p, 0, sizeof(*p));
    p->next_seq = 1u;
}

static void producer_baseline(br_producer_t *p, const input_pipeline *pl)
{
    p->have_prev = true;
    p->prev_stable = pl->stable_mask;
    memcpy(p->prev_press, pl->press_count, sizeof(p->prev_press));
    memcpy(p->prev_release, pl->release_count, sizeof(p->prev_release));
    p->prev_encoder = pl->encoder_total;
}

/* Assigns the next sequence; false when exhausted (no reuse, no wrap). */
static bool producer_seal(br_producer_t *p, br_batch_t *out, int64_t sample_us, uint32_t epoch)
{
    if (p->exhausted) {
        return false;
    }
    out->seq = p->next_seq;
    out->epoch = epoch;
    out->sample_us = sample_us;
    if (p->next_seq == UINT32_MAX) {
        p->exhausted = true;
        p->next_seq = 0u;
    } else {
        p->next_seq++;
    }
    return true;
}

bool br_producer_step(br_producer_t *p, const input_pipeline *pl, input_pipeline_status pst,
                      int64_t sample_us, uint32_t epoch, br_batch_t *out)
{
    unsigned i;
    int64_t d;

    memset(out, 0, sizeof(*out));
    if (pst != INPUT_PIPELINE_OK && pst != INPUT_PIPELINE_RESTARTED) {
        /* Fault/reset: report once, never synthesize releases. */
        bool was = p->have_prev;
        p->have_prev = false;
        if (!was || epoch == 0u) {
            return false;
        }
        out->flags = BR_BATCH_FAULT;
        return producer_seal(p, out, sample_us, epoch);
    }
    if (!p->have_prev || pst == INPUT_PIPELINE_RESTARTED) {
        producer_baseline(p, pl); /* restarted pipeline: stable mask is 0 */
        return false;
    }
    for (i = 0u; i < INPUT_PIPELINE_BUTTON_COUNT; i++) {
        bool was = (p->prev_stable & (1u << i)) != 0u;
        bool now = (pl->stable_mask & (1u << i)) != 0u;
        uint32_t dp = pl->press_count[i] - p->prev_press[i];
        uint32_t dr = pl->release_count[i] - p->prev_release[i];
        bool ok = (was == now) ? (dp == 0u && dr == 0u)
                               : (now ? (dp == 1u && dr == 0u) : (dr == 1u && dp == 0u));
        if (!ok) {
            goto anomaly; /* saturated or skipped counter: loss */
        }
        if (was != now) {
            out->edges[out->count].kind = (uint8_t)BR_EDGE_BUTTON;
            out->edges[out->count].index = (uint8_t)i;
            out->edges[out->count].value = (int8_t)(now ? 1 : 0);
            out->count++;
        }
    }
    d = (int64_t)pl->encoder_total - (int64_t)p->prev_encoder;
    if (d < -1 || d > 1 || pl->encoder_total == INT32_MAX || pl->encoder_total == INT32_MIN) {
        goto anomaly;
    }
    if (d != 0) {
        out->edges[out->count].kind = (uint8_t)BR_EDGE_ENCODER;
        out->edges[out->count].index = 0u;
        out->edges[out->count].value = (int8_t)d;
        out->count++;
    }
    producer_baseline(p, pl);
    if (out->count == 0u || epoch == 0u) {
        return false;
    }
    return producer_seal(p, out, sample_us, epoch);

anomaly:
    memset(out, 0, sizeof(*out));
    p->have_prev = false;
    if (epoch == 0u) {
        return false;
    }
    out->flags = BR_BATCH_FAULT;
    return producer_seal(p, out, sample_us, epoch);
}

void br_producer_fill_latest(const br_producer_t *p, br_digital_latest_t *latest,
                             uint32_t epoch_seen)
{
    latest->last_seq = p->exhausted ? UINT32_MAX : p->next_seq - 1u;
    latest->epoch_seen = epoch_seen;
    latest->seq_exhausted = p->exhausted;
}

/* ------------------------------- chord -------------------------------- */

void br_chord_reset(br_chord_t *c)
{
    if (c->state != BR_CHORD_IDLE) {
        sat_inc(&c->reset_count);
    }
    c->state = BR_CHORD_IDLE;
    c->have_last = false;
    c->start_us = 0;
    c->last_us = 0;
}

bool br_chord_step(br_chord_t *c, const br_digital_latest_t *dl, bool present,
                   int64_t now_us, bool eligible)
{
    int64_t age;
    uint8_t mask;

    if (!eligible || dl == NULL ||
        rt_classify_digital(&dl->snap, present, now_us, &age) != RT_CLASS_FRESH) {
        br_chord_reset(c);
        return false;
    }
    if (c->have_last && dl->snap.sample_us == c->last_us) {
        return false; /* same producer sample observed twice: no new evidence */
    }
    if (c->have_last && (dl->snap.sample_us < c->last_us ||
                         dl->snap.sample_us - c->last_us > BR_CHORD_MAX_GAP_US)) {
        br_chord_reset(c);
    }
    mask = (uint8_t)(dl->snap.stable_mask & BR_MASK_CONTROLS);
    switch (c->state) {
    case BR_CHORD_IDLE:
        if (mask == BR_CHORD_MASK) {
            c->state = BR_CHORD_HOLDING;
            c->start_us = dl->snap.sample_us;
        }
        break;
    case BR_CHORD_HOLDING:
        if (mask != BR_CHORD_MASK) {
            br_chord_reset(c);
        } else if (dl->snap.sample_us - c->start_us >= BR_CHORD_HOLD_US) {
            c->state = BR_CHORD_WAIT_RELEASE;
        }
        break;
    default: /* WAIT_RELEASE: partial release allowed, nothing else */
        if (mask == 0u) {
            c->state = BR_CHORD_IDLE;
            c->have_last = false;
            sat_inc(&c->fire_count);
            return true;
        }
        if ((mask & (BR_MASK_CONTROLS ^ BR_CHORD_MASK)) != 0u) {
            br_chord_reset(c);
        }
        break;
    }
    if (c->state != BR_CHORD_IDLE) {
        c->have_last = true;
        c->last_us = dl->snap.sample_us;
    } else {
        c->have_last = false;
    }
    return false;
}

/* ------------------------------ session ------------------------------- */

uint8_t br_session_phase(const br_session_t *s)
{
    return s->owner.phase;
}

static void clear_rearm(br_session_t *s)
{
    s->released_seen = false;
    s->released_seq = 0u;
    s->buttons = 0u;
    s->enable_down = false;
}

void br_session_new_epoch(br_session_t *s)
{
    if (s->epoch == UINT32_MAX) {
        s->latched = true; /* no wrap: an old epoch could alias */
    } else {
        s->epoch++;
    }
    clear_rearm(s);
    rm_init(&s->motion);
    s->motion_running = false;
}

static void fault(br_session_t *s, br_fault_t why)
{
    s->last_fault = why;
    sat_inc(&s->fault_count[why]);
    if (s->owner.phase != CONTROLLER_OWNER_PHASE_DISCONNECTED) {
        /* OK in every connected phase (P7); result recorded for the log. */
        s->last_owner_st = controller_owner_fault(&s->owner);
    }
    br_chord_reset(&s->chord);
    br_session_new_epoch(s);
}

/* Latched input: fault once (and whenever somehow ACTIVE) so a latched
 * producer cannot cause a neutral report every iteration. Rearm is
 * impossible while latched (released_seen is never set). */
static void latch_fault(br_session_t *s)
{
    if (s->owner.phase == CONTROLLER_OWNER_PHASE_ACTIVE || s->last_fault != BR_FAULT_LATCHED) {
        fault(s, BR_FAULT_LATCHED);
    }
}

/* Phase bookkeeping after any owner-changing call. */
static void track_phase(br_session_t *s)
{
    uint8_t ph = s->owner.phase;
    if (ph == s->last_phase) {
        return;
    }
    /* Only an acknowledged neutral report enters AWAITING_REARM (P8); the
     * bridge completes synchronously, so IN_FLIGHT is never observed here. */
    if (ph == CONTROLLER_OWNER_PHASE_AWAITING_REARM) {
        sat_inc(&s->neutral_ack);
        br_session_new_epoch(s); /* nothing before the ack may rearm */
    }
    s->last_phase = ph;
}

controller_owner_status br_session_init(br_session_t *s, ctrl_tx_fn tx, void *ctx)
{
    controller_owner_status st;
    if (s == NULL) {
        return CONTROLLER_OWNER_INVALID_ARGUMENT;
    }
    memset(s, 0, sizeof(*s));
    rm_init(&s->motion);
    s->epoch = 1u;
    s->expected_seq = 1u;
    s->last_rm = RM_STATUS_BASELINE;
    st = controller_owner_init(&s->owner, (uint8_t)BR_OWNER_QUEUE);
    if (st == CONTROLLER_OWNER_OK) {
        st = ctrl_owner_bridge_init(&s->bridge, &s->owner, tx, ctx); /* NULL tx fails */
    }
    s->last_phase = s->owner.phase;
    s->last_owner_st = st;
    return st;
}

controller_owner_status br_session_apply_link(br_session_t *s, const ctrl_ble_transition *t)
{
    bool was = s->bridge.ready;
    uint32_t gen = s->bridge.generation;
    controller_owner_status st = ctrl_owner_bridge_apply(&s->bridge, t);
    s->last_owner_st = st;
    if (st != CONTROLLER_OWNER_OK) {
        fault(s, BR_FAULT_OWNER_REJECT);
    } else if (was && (!s->bridge.ready || t->link_reset || s->bridge.generation != gen)) {
        fault(s, BR_FAULT_LINK); /* owner already disconnected/reset by the bridge */
    } else if (!was && s->bridge.ready) {
        br_session_new_epoch(s); /* fresh link: neutral then rearm */
    }
    track_phase(s);
    return st;
}

static void push_status(br_session_t *s, controller_owner_status st)
{
    s->last_owner_st = st;
    if (st == CONTROLLER_OWNER_QUEUE_OVERFLOW) {
        fault(s, BR_FAULT_OVERFLOW); /* owner already NEUTRAL_REQUIRED (P6) */
    } else if (st != CONTROLLER_OWNER_OK) {
        fault(s, BR_FAULT_OWNER_REJECT);
    }
}

static uint8_t report_bit(uint8_t index)
{
    switch (index) {
    case INPUT_PIPELINE_BIT_LEFT:   return (uint8_t)CONTROLLER_REPORT_BUTTON_LEFT;
    case INPUT_PIPELINE_BIT_RIGHT:  return (uint8_t)CONTROLLER_REPORT_BUTTON_RIGHT;
    case INPUT_PIPELINE_BIT_MIDDLE: return (uint8_t)CONTROLLER_REPORT_BUTTON_MIDDLE;
    default:                        return 0u;
    }
}

static void edge_awaiting(br_session_t *s, const br_batch_t *b, const br_edge_t *e)
{
    if (e->kind != BR_EDGE_BUTTON || e->value != 1 || b->seq <= s->released_seq) {
        return; /* releases/encoder irrelevant; older than released observation */
    }
    if (e->index == INPUT_PIPELINE_BIT_ENABLE && s->released_seen) {
        controller_owner_status st = ctrl_owner_bridge_rearm(&s->bridge);
        s->last_owner_st = st;
        if (st == CONTROLLER_OWNER_OK) {
            sat_inc(&s->rearm_count);
            s->buttons = 0u;
            s->enable_down = true;
            rm_init(&s->motion);
            s->motion_running = false;
        }
        s->released_seen = false;
        return;
    }
    s->released_seen = false; /* any other press: release everything again */
}

static void edge_active(br_session_t *s, const br_edge_t *e)
{
    if (e->kind == BR_EDGE_ENCODER) {
        push_status(s, controller_owner_push_wheel(&s->owner, e->value));
        return;
    }
    if (e->index == INPUT_PIPELINE_BIT_ENABLE) {
        s->enable_down = e->value != 0;
        rm_init(&s->motion);
        s->motion_running = false;
        if (!s->enable_down) {
            /* Clear the mailbox now so a queued discrete report cannot carry
             * motion taken before the release. */
            push_status(s, controller_owner_post_motion(&s->owner, 0, 0));
        }
        return;
    }
    {
        uint8_t bit = report_bit(e->index);
        bool pressed = e->value != 0;
        if (bit == 0u) {
            fault(s, BR_FAULT_INPUT);
            return;
        }
        push_status(s, controller_owner_push_button(&s->owner, bit, pressed));
        if (s->last_owner_st == CONTROLLER_OWNER_OK) {
            s->buttons = (uint8_t)(pressed ? (s->buttons | bit) : (s->buttons & ~bit));
        }
    }
}

void br_session_on_batch(br_session_t *s, const br_batch_t *b, int64_t now_us)
{
    int64_t age;
    unsigned i;

    sat_inc(&s->batches_rx);
    if (b->seq != s->expected_seq || b->seq == 0u) {
        fault(s, BR_FAULT_GAP);
    }
    if (b->seq == UINT32_MAX || b->seq == 0u) {
        s->latched = true;
        s->expected_seq = 0u;
    } else {
        s->expected_seq = b->seq + 1u;
    }
    if (s->latched) {
        latch_fault(s);
        track_phase(s);
        return;
    }
    if (b->epoch != s->epoch) {
        sat_inc(&s->batches_old_epoch); /* intentionally discarded, no fault */
        if ((b->flags & BR_BATCH_FAULT) != 0u) {
            br_chord_reset(&s->chord);
        }
        return;
    }
    if (!rt_age_us(now_us, b->sample_us, &age) || age > BR_EVENT_MAX_AGE_US) {
        fault(s, BR_FAULT_STALE_EVENT);
        return;
    }
    if ((b->flags & BR_BATCH_FAULT) != 0u || b->count > BR_BATCH_EDGES_MAX) {
        fault(s, BR_FAULT_INPUT);
        return;
    }
    for (i = 0u; i < b->count; i++) {
        uint8_t ph = s->owner.phase;
        uint32_t ep = s->epoch;
        const br_edge_t *e = &b->edges[i];
        if (!((e->kind == BR_EDGE_BUTTON && e->index < INPUT_PIPELINE_BUTTON_COUNT &&
               (e->value == 0 || e->value == 1)) ||
              (e->kind == BR_EDGE_ENCODER && e->index == 0u &&
               (e->value == -1 || e->value == 1)))) {
            fault(s, BR_FAULT_INPUT);
            return;
        }
        if (ph == CONTROLLER_OWNER_PHASE_AWAITING_REARM) {
            edge_awaiting(s, b, &b->edges[i]);
        } else if (ph == CONTROLLER_OWNER_PHASE_ACTIVE) {
            edge_active(s, &b->edges[i]);
        } else {
            sat_inc(&s->batches_ignored);
            break;
        }
        track_phase(s);
        if (s->epoch != ep) {
            break; /* a fault started a new epoch: rest of batch is old */
        }
    }
}

void br_session_on_latest(br_session_t *s, const rm_profile_t *profile,
                          const br_digital_latest_t *dl, bool dl_present,
                          const rt_axis_snapshot_t *ax, bool ax_present, int64_t now_us)
{
    int64_t age, hb;
    rt_class_t dc = rt_classify_digital(dl_present ? &dl->snap : NULL, dl_present, now_us, &age);
    rt_class_t ac = rt_classify_axis(ax_present ? ax : NULL, ax_present, now_us, &age, &hb);
    uint8_t ph;
    bool gate;

    if (dl_present && (dl->dropped_batches == UINT32_MAX || dl->seq_exhausted)) {
        s->latched = true;
    }
    if (s->latched) {
        latch_fault(s);
    } else if (dl_present && dl->dropped_batches != s->dropped_seen) {
        s->dropped_seen = dl->dropped_batches;
        fault(s, BR_FAULT_DROPPED);
    }
    ph = s->owner.phase;
    if (ph == CONTROLLER_OWNER_PHASE_ACTIVE && (dc != RT_CLASS_FRESH || ac != RT_CLASS_FRESH)) {
        fault(s, BR_FAULT_NOT_FRESH);
        ph = s->owner.phase;
    }
    if (ph == CONTROLLER_OWNER_PHASE_AWAITING_REARM && !s->latched) {
        bool released = dc == RT_CLASS_FRESH && ac == RT_CLASS_FRESH &&
                        dl->epoch_seen == s->epoch &&
                        (dl->snap.stable_mask & BR_MASK_CONTROLS) == 0u &&
                        (dl->snap.raw_mask & BR_MASK_CONTROLS) == 0u;
        if (released && !s->released_seen) {
            s->released_seen = true;
            s->released_seq = dl->last_seq;
        } else if (dc != RT_CLASS_FRESH || ac != RT_CLASS_FRESH ||
                   dl->epoch_seen != s->epoch ||
                   ((dl->snap.raw_mask | dl->snap.stable_mask) &
                    (BR_MASK_CONTROLS ^ BR_MASK_ENABLE)) != 0u) {
            /* Preserve a previously observed release during ENABLE debounce.
             * The newer debounced press batch is still required to arm. */
            s->released_seen = false;
        }
    }

    gate = ph == CONTROLLER_OWNER_PHASE_ACTIVE && s->bridge.ready && s->enable_down &&
           dl_present && dl->snap.movement_enable &&
           (dl->snap.raw_mask & BR_MASK_ENABLE) != 0u;
    s->last_dx = 0;
    s->last_dy = 0;
    if (!gate) {
        if (s->motion_running) {
            rm_init(&s->motion);
            s->motion_running = false;
        }
        if (ph == CONTROLLER_OWNER_PHASE_ACTIVE) {
            push_status(s, controller_owner_post_motion(&s->owner, 0, 0));
        }
        return;
    }
    {
        rm_output_t out;
        s->motion_running = true;
        s->last_rm = rm_step(&s->motion, profile, ax, ax_present, &dl->snap, dl_present,
                             now_us, &out);
        if (s->last_rm == RM_STATUS_OK) {
            s->last_dx = out.dx;
            s->last_dy = out.dy;
        }
        /* (0,0) empties the mailbox (P2); otherwise latest-only overwrite. */
        push_status(s, controller_owner_post_motion(&s->owner, s->last_dx, s->last_dy));
    }
}

void br_session_service(br_session_t *s)
{
    unsigned i;
    /* Observe NEUTRAL_REQUIRED even when the prior iteration was already
     * AWAITING_REARM; every newly submitted neutral starts a fresh epoch. */
    track_phase(s);
    for (i = 0u; i < BR_SERVICE_MAX; i++) {
        controller_owner_status st = ctrl_owner_bridge_service(&s->bridge);
        s->last_owner_st = st;
        if (st == CONTROLLER_OWNER_OK) {
            sat_inc(&s->tx_ok);
            track_phase(s);
            continue;
        }
        if (st == CONTROLLER_OWNER_SUBMIT_FAILED) {
            /* Owner applied P7; the report is never resubmitted. */
            fault(s, BR_FAULT_SUBMIT);
        } else if (st != CONTROLLER_OWNER_NOTHING_TO_SEND &&
                   st != CONTROLLER_OWNER_NOT_CONNECTED && st != CONTROLLER_OWNER_GATED) {
            fault(s, BR_FAULT_OWNER_REJECT);
        }
        track_phase(s);
        return;
    }
}

const char *br_fault_name(br_fault_t f)
{
    static const char *const names[BR_FAULT_COUNT] = {
        "NONE", "INPUT", "GAP", "DROPPED", "STALE_EVENT", "NOT_FRESH",
        "OVERFLOW", "OWNER_REJECT", "SUBMIT", "LINK", "LATCHED"};
    return ((unsigned)f < (unsigned)BR_FAULT_COUNT) ? names[f] : "UNKNOWN";
}

const char *br_owner_status_name(controller_owner_status st)
{
    static const char *const names[] = {
        "OK", "INVALID_ARGUMENT", "NOT_CONNECTED", "GATED", "INVALID_EVENT", "QUEUE_OVERFLOW",
        "BUSY", "NOTHING_TO_SEND", "STALE_COMPLETION", "SUBMIT_FAILED", "REARM_REJECTED",
        "TOKEN_EXHAUSTED"};
    return ((unsigned)st < sizeof(names) / sizeof(names[0])) ? names[st] : "UNKNOWN";
}

uint8_t br_init_classify(int config_status, int nvs_rc, int ble_status, int bridge_status)
{
    if (config_status != 0) {
        return (uint8_t)BR_INIT_CONFIG;
    }
    if (nvs_rc != 0) {
        return (uint8_t)BR_INIT_NVS; /* no erase, no retry */
    }
    if (ble_status != 0) {
        return (uint8_t)BR_INIT_BLE;
    }
    if (bridge_status != 0) {
        return (uint8_t)BR_INIT_BRIDGE;
    }
    return (uint8_t)BR_INIT_OK;
}
