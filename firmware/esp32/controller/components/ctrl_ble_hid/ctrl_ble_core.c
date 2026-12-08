/* ctrl_ble_core.c - see ctrl_ble_core.h. Pure C17, no SDK. */
#include "ctrl_ble_core.h"

#include <string.h>

/* DESIGN CHOICE (K8): byte-level layout matching controller_report_pack. */
const uint8_t ctrl_hid_report_map[CTRL_HID_REPORT_MAP_SIZE] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x02,       /* Usage (Mouse) */
    0xA1, 0x01,       /* Collection (Application) */
    0x85, 0x01,       /*   Report ID (1) */
    0x09, 0x01,       /*   Usage (Pointer) */
    0xA1, 0x00,       /*   Collection (Physical) */
    0x05, 0x09,       /*     Usage Page (Button) */
    0x19, 0x01,       /*     Usage Minimum (1) */
    0x29, 0x03,       /*     Usage Maximum (3) */
    0x15, 0x00,       /*     Logical Minimum (0) */
    0x25, 0x01,       /*     Logical Maximum (1) */
    0x95, 0x03,       /*     Report Count (3) */
    0x75, 0x01,       /*     Report Size (1) */
    0x81, 0x02,       /*     Input (Data,Var,Abs): byte0 bits0..2 */
    0x95, 0x01,       /*     Report Count (1) */
    0x75, 0x05,       /*     Report Size (5) */
    0x81, 0x03,       /*     Input (Const): byte0 bits3..7 */
    0x05, 0x01,       /*     Usage Page (Generic Desktop) */
    0x09, 0x30,       /*     Usage (X) */
    0x09, 0x31,       /*     Usage (Y) */
    0x16, 0x01, 0x80, /*     Logical Minimum (-32767) */
    0x26, 0xFF, 0x7F, /*     Logical Maximum (32767) */
    0x75, 0x10,       /*     Report Size (16) */
    0x95, 0x02,       /*     Report Count (2) */
    0x81, 0x06,       /*     Input (Data,Var,Rel): bytes1..4 LE */
    0x09, 0x38,       /*     Usage (Wheel) */
    0x15, 0x81,       /*     Logical Minimum (-127) */
    0x25, 0x7F,       /*     Logical Maximum (127) */
    0x75, 0x08,       /*     Report Size (8) */
    0x95, 0x01,       /*     Report Count (1) */
    0x81, 0x06,       /*     Input (Data,Var,Rel): byte5 */
    0xC0,             /*   End Collection */
    0xC0              /* End Collection */
};

/* bcdHID 0x0111 LE, bCountryCode 0, flags 0 (no remote wake, not normally
 * connectable: advertising only on explicit intent). */
const uint8_t ctrl_hid_information[CTRL_HID_INFO_SIZE] = {0x11, 0x01, 0x00, 0x00};
const uint8_t ctrl_hid_report_reference[2] = {CTRL_HID_REPORT_ID, 0x01};

/* ---------------- readiness ---------------- */

void ctrl_ble_readiness_init(ctrl_ble_readiness *r)
{
    if (r != NULL) {
        memset(r, 0, sizeof(*r));
    }
}

bool ctrl_ble_readiness_ready(const ctrl_ble_readiness *r)
{
    return r != NULL && r->connected && r->encrypted && r->subscribed && !r->suspended &&
           r->protocol_supported && r->intent && !r->desynced && !r->exhausted;
}

void ctrl_ble_transition_begin(const ctrl_ble_readiness *r, ctrl_ble_transition *t)
{
    if (t == NULL) {
        return;
    }
    t->was_ready = ctrl_ble_readiness_ready(r);
    t->ready = t->was_ready;
    t->link_reset = false;
    t->generation = (r != NULL) ? r->generation : 0u;
}

static ctrl_rd_status finish(const ctrl_ble_readiness *r, ctrl_ble_transition *t, bool before,
                             ctrl_rd_status status)
{
    bool now = ctrl_ble_readiness_ready(r);
    if (before && !now) {
        t->link_reset = true;
    }
    if (t->generation != r->generation) {
        t->link_reset = true;
        t->generation = r->generation;
    }
    t->ready = now;
    return status;
}

static void clear_link(ctrl_ble_readiness *r)
{
    r->connected = false;
    r->conn_handle = 0u;
    r->encrypted = false;
    r->subscribed = false;
    r->suspended = false;
    r->protocol_supported = false;
    r->desynced = false;
}

static bool matches(ctrl_ble_readiness *r, uint16_t handle)
{
    if (r->connected && r->conn_handle == handle) {
        return true;
    }
    if (r->ignored_event_count != UINT32_MAX) {
        r->ignored_event_count++;
    }
    return false;
}

ctrl_rd_status ctrl_ble_readiness_set_intent(ctrl_ble_readiness *r, bool intent, ctrl_ble_transition *t)
{
    bool before;
    if (r == NULL || t == NULL) {
        return CTRL_RD_INVALID_ARGUMENT;
    }
    before = ctrl_ble_readiness_ready(r);
    r->intent = intent;
    return finish(r, t, before, CTRL_RD_OK);
}

ctrl_rd_status ctrl_ble_readiness_on_connect(ctrl_ble_readiness *r, uint16_t handle,
                                             bool protocol_supported, ctrl_ble_transition *t)
{
    bool before;
    if (r == NULL || t == NULL) {
        return CTRL_RD_INVALID_ARGUMENT;
    }
    before = ctrl_ble_readiness_ready(r);
    if (r->connected && !r->desynced) {
        if (r->ignored_event_count != UINT32_MAX) {
            r->ignored_event_count++;
        }
        return finish(r, t, before, CTRL_RD_ALREADY_CONNECTED);
    }
    clear_link(r);
    if (r->generation == UINT32_MAX) {
        r->exhausted = true;
        return finish(r, t, before, CTRL_RD_GENERATION_EXHAUSTED);
    }
    r->generation++;
    r->connected = true;
    r->conn_handle = handle;
    r->protocol_supported = protocol_supported;
    return finish(r, t, before, CTRL_RD_OK);
}

ctrl_rd_status ctrl_ble_readiness_on_disconnect(ctrl_ble_readiness *r, uint16_t handle, ctrl_ble_transition *t)
{
    bool before;
    if (r == NULL || t == NULL) {
        return CTRL_RD_INVALID_ARGUMENT;
    }
    before = ctrl_ble_readiness_ready(r);
    if (!r->desynced && !matches(r, handle)) {
        return finish(r, t, before, CTRL_RD_IGNORED);
    }
    clear_link(r);
    return finish(r, t, before, CTRL_RD_OK);
}

/* Shared body for per-connection boolean gates. */
static ctrl_rd_status set_gate(ctrl_ble_readiness *r, uint16_t handle, bool *gate, bool value,
                               ctrl_ble_transition *t)
{
    bool before = ctrl_ble_readiness_ready(r);
    if (!matches(r, handle)) {
        return finish(r, t, before, CTRL_RD_IGNORED);
    }
    *gate = value;
    return finish(r, t, before, CTRL_RD_OK);
}

ctrl_rd_status ctrl_ble_readiness_on_encryption(ctrl_ble_readiness *r, uint16_t handle, bool encrypted, ctrl_ble_transition *t)
{
    return (r == NULL || t == NULL) ? CTRL_RD_INVALID_ARGUMENT
                                    : set_gate(r, handle, &r->encrypted, encrypted, t);
}

ctrl_rd_status ctrl_ble_readiness_on_subscribe(ctrl_ble_readiness *r, uint16_t handle, bool notify, ctrl_ble_transition *t)
{
    return (r == NULL || t == NULL) ? CTRL_RD_INVALID_ARGUMENT
                                    : set_gate(r, handle, &r->subscribed, notify, t);
}

ctrl_rd_status ctrl_ble_readiness_on_suspend(ctrl_ble_readiness *r, uint16_t handle, bool suspended, ctrl_ble_transition *t)
{
    return (r == NULL || t == NULL) ? CTRL_RD_INVALID_ARGUMENT
                                    : set_gate(r, handle, &r->suspended, suspended, t);
}

ctrl_rd_status ctrl_ble_readiness_on_protocol(ctrl_ble_readiness *r, uint16_t handle, bool supported, ctrl_ble_transition *t)
{
    return (r == NULL || t == NULL) ? CTRL_RD_INVALID_ARGUMENT
                                    : set_gate(r, handle, &r->protocol_supported, supported, t);
}

ctrl_rd_status ctrl_ble_readiness_on_host_reset(ctrl_ble_readiness *r, ctrl_ble_transition *t)
{
    bool before;
    if (r == NULL || t == NULL) {
        return CTRL_RD_INVALID_ARGUMENT;
    }
    before = ctrl_ble_readiness_ready(r);
    clear_link(r);
    return finish(r, t, before, CTRL_RD_OK);
}

ctrl_rd_status ctrl_ble_readiness_on_event_loss(ctrl_ble_readiness *r, ctrl_ble_transition *t)
{
    bool before;
    if (r == NULL || t == NULL) {
        return CTRL_RD_INVALID_ARGUMENT;
    }
    before = ctrl_ble_readiness_ready(r);
    if (r->connected) {
        r->desynced = true;
    }
    return finish(r, t, before, CTRL_RD_OK);
}

/* ---------------- owner bridge ---------------- */

controller_owner_status ctrl_owner_bridge_init(ctrl_owner_bridge *b, controller_owner *owner,
                                               ctrl_tx_fn tx, void *ctx)
{
    if (b == NULL || owner == NULL || tx == NULL) {
        return CONTROLLER_OWNER_INVALID_ARGUMENT;
    }
    memset(b, 0, sizeof(*b));
    b->owner = owner;
    b->tx = tx;
    b->ctx = ctx;
    return controller_owner_set_link(owner, false);
}

controller_owner_status ctrl_owner_bridge_apply(ctrl_owner_bridge *b, const ctrl_ble_transition *t)
{
    controller_owner_status st = CONTROLLER_OWNER_OK;
    if (b == NULL || b->owner == NULL || t == NULL) {
        return CONTROLLER_OWNER_INVALID_ARGUMENT;
    }
    if (b->ready && t->ready && !t->link_reset && t->generation == b->generation) {
        return CONTROLLER_OWNER_OK; /* unchanged ready link */
    }
    if (b->ready || t->link_reset) {
        b->ready = false;
        st = controller_owner_set_link(b->owner, false);
        if (st != CONTROLLER_OWNER_OK) {
            return st;
        }
    }
    if (t->ready) {
        st = controller_owner_set_link(b->owner, true);
        if (st == CONTROLLER_OWNER_OK) {
            b->ready = true;
            b->generation = t->generation;
        }
    }
    return st;
}

controller_owner_status ctrl_owner_bridge_service(ctrl_owner_bridge *b)
{
    controller_report report;
    uint8_t packed[CONTROLLER_REPORT_SIZE];
    uint32_t token = 0u;
    int rc = 0;
    controller_owner_status st;
    ctrl_tx_status tx;

    if (b == NULL || b->owner == NULL || b->tx == NULL) {
        return CONTROLLER_OWNER_INVALID_ARGUMENT;
    }
    if (!b->ready) {
        return CONTROLLER_OWNER_NOT_CONNECTED;
    }
    st = controller_owner_prepare(b->owner, &report, &token);
    if (st != CONTROLLER_OWNER_OK) {
        return st;
    }
    if (controller_report_pack(&report, packed, sizeof(packed)) != CONTROLLER_REPORT_OK) {
        tx = CTRL_TX_INVALID_REPORT;
    } else {
        tx = b->tx(b->ctx, packed, b->generation, &rc);
    }
    b->last_tx = tx;
    b->last_sdk_rc = rc;
    if (tx != CTRL_TX_OK && b->tx_fail_count != UINT32_MAX) {
        b->tx_fail_count++;
    }
    return controller_owner_complete(b->owner, token, tx == CTRL_TX_OK);
}

controller_owner_status ctrl_owner_bridge_rearm(ctrl_owner_bridge *b)
{
    if (b == NULL || b->owner == NULL) {
        return CONTROLLER_OWNER_INVALID_ARGUMENT;
    }
    if (!b->ready) {
        return CONTROLLER_OWNER_NOT_CONNECTED;
    }
    return controller_owner_rearm(b->owner);
}
