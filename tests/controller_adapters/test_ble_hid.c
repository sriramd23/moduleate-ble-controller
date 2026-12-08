/* Native tests that compile and drive the ACTUAL ctrl_ble_hid.c through FAKE
 * FreeRTOS/NimBLE shims (shim_ble/). Evidence origin: native_test. Host-task
 * progress is injected as deterministic single-thread steps (fake_ble.on_block
 * runs while the owner "waits"); no real concurrency, timing, SDK or host
 * behaviour is demonstrated. Production statics persist across steps, so the
 * sequence order below is significant. */
#include <stdio.h>
#include <string.h>
#include "fake_ble.h"
#include "ctrl_ble_hid.h"

static int failures;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

/* SYNTHETIC TEST IDENTITY: not an assigned or reviewed vendor/product ID. */
static ctrl_ble_config good_cfg(void)
{
    ctrl_ble_config c;
    memset(&c, 0, sizeof(c));
    c.device_name = "TEST-HID";
    c.power_source = CTRL_BLE_POWER_USB_ONLY_NO_BATTERY;
    c.pnp.vendor_id_source = CTRL_BLE_PNP_SOURCE_USB_IF;
    c.pnp.vendor_id = 0xA1B2u;
    c.pnp.product_id = 0xC3D4u;
    c.pnp.product_version = 0x0123u;
    c.pnp.identity_reviewed = true; /* test gate only */
    return c;
}

static const uint8_t report_zero[6] = {0};
static const uint8_t report_left[6] = {0x01u, 0, 0, 0, 0, 0};
static int g_posted; /* post_event calls == link epoch (starts at 0) */
static int rc;
static ctrl_ble_transition t;

static const struct ble_gatt_chr_def *find_chr(uint16_t uuid)
{
    for (const struct ble_gatt_svc_def *s = fake_ble.svcs; s != NULL && s->uuid != NULL; ++s) {
        for (const struct ble_gatt_chr_def *c = s->characteristics; c->uuid != NULL; ++c) {
            if (FAKE_UUID16(c->uuid) == uuid) return c;
        }
    }
    return NULL;
}

static uint16_t rpt(void) { return *find_chr(0x2A4D)->val_handle; }

static int gatt_access(ble_gatt_access_fn *fn, uint8_t op, const uint8_t *in, uint16_t in_len,
                  uint16_t cap, uint8_t *out, uint16_t *out_len)
{
    struct os_mbuf om;
    struct ble_gatt_access_ctxt ctxt;
    int r;
    memset(&om, 0, sizeof(om));
    om.cap = cap;
    if (in != NULL) { memcpy(om.data, in, in_len); om.len = in_len; }
    ctxt.op = op; ctxt.om = &om;
    r = fn(1u, 0u, &ctxt, NULL);
    if (out != NULL) { memcpy(out, om.data, om.len); *out_len = om.len; }
    return r;
}

static void gap(struct ble_gap_event *e) { (void)fake_ble.gap_cb(e, NULL); }
static void ev_connect(uint16_t h)
{
    struct ble_gap_event e; memset(&e, 0, sizeof(e));
    e.type = BLE_GAP_EVENT_CONNECT; e.connect.conn_handle = h;
    fake_ble.adv_active = 0; /* fake: a connection ends advertising */
    gap(&e); g_posted++;
}
static void ev_disconnect(uint16_t h)
{
    struct ble_gap_event e; memset(&e, 0, sizeof(e));
    e.type = BLE_GAP_EVENT_DISCONNECT; e.disconnect.conn.conn_handle = h;
    gap(&e); g_posted++;
}
static void ev_enc(uint16_t h)
{
    struct ble_gap_event e; memset(&e, 0, sizeof(e));
    e.type = BLE_GAP_EVENT_ENC_CHANGE; e.enc_change.conn_handle = h;
    fake_ble.conn_encrypted = true;
    gap(&e); g_posted++;
}
static void ev_sub(uint16_t h, uint16_t attr, unsigned cur)
{
    struct ble_gap_event e; memset(&e, 0, sizeof(e));
    e.type = BLE_GAP_EVENT_SUBSCRIBE; e.subscribe.conn_handle = h;
    e.subscribe.attr_handle = attr; e.subscribe.cur_notify = cur;
    gap(&e);
    if (attr == rpt()) g_posted++;
}
static void cp_write(uint8_t v)
{
    CHECK(gatt_access(find_chr(0x2A4C)->access_cb, BLE_GATT_ACCESS_OP_WRITE_CHR, &v, 1u, 8u, NULL, NULL) == 0);
    if (v <= 1u) g_posted++;
}
static void make_ready(uint16_t h)
{
    ev_connect(h); ev_enc(h); ev_sub(h, rpt(), 1u);
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && t.ready);
}

static void hook_run_host(void) { (void)fake_ble_run_host(); }
static void hook_handle_reuse(void) { ev_disconnect(1u); ev_connect(1u); (void)fake_ble_run_host(); }
static void hook_exhaust(void) { cp_write(1u); (void)fake_ble_run_host(); }

static void test_validation(void)
{
    ctrl_ble_config c = good_cfg();
    CHECK(ctrl_ble_hid_validate_config(NULL) == CTRL_BLE_INVALID_ARGUMENT);
    c.device_name = NULL; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_ARGUMENT);
    c.device_name = ""; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_ARGUMENT);
    c.device_name = "123456789012345678901"; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_ARGUMENT);
    c.device_name = "12345678901234567890"; CHECK(ctrl_ble_hid_validate_config(&c) == CTRL_BLE_OK);
    c = good_cfg(); c.power_source = CTRL_BLE_POWER_SOURCE_UNSET;
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_POWER_UNDECLARED);
    c.power_source = 2u; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_POWER_UNDECLARED);
    c = good_cfg(); c.pnp.vendor_id_source = 0u; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_IDENTITY);
    c.pnp.vendor_id_source = 3u; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_IDENTITY);
    c.pnp.vendor_id_source = 255u; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_IDENTITY);
    c = good_cfg(); c.pnp.product_version = 0x000Au; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_IDENTITY);
    c.pnp.product_version = 0xF000u; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_IDENTITY);
    c.pnp.product_version = 0x9999u; CHECK(ctrl_ble_hid_validate_config(&c) == CTRL_BLE_OK);
    c.pnp.product_version = 0x0000u; c.pnp.vendor_id_source = 1u; CHECK(ctrl_ble_hid_validate_config(&c) == CTRL_BLE_OK);
    c = good_cfg(); c.pnp.identity_reviewed = false; c.pnp.vendor_id_source = 7u;
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_INVALID_IDENTITY); /* invalid before review gate */
    c.pnp.vendor_id_source = 2u; CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_IDENTITY_UNREVIEWED);
    CHECK(ctrl_ble_hid_init(NULL, &rc) == CTRL_BLE_INVALID_ARGUMENT);
    /* No queue, semaphore, port or config side effect from any rejection. */
    CHECK(fake_ble.queue_creates == 0 && fake_ble.sem_creates == 0 && fake_ble.port_inits == 0);
    CHECK(fake_ble.add_svcs_calls == 0 && ble_hs_cfg.sync_cb == NULL && fake_ble.freertos_inits == 0);
    /* Before init. */
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_NOT_INITIALIZED);
    CHECK(ctrl_ble_hid_begin_pairing(1000u, &t, &rc) == CTRL_BLE_NOT_INITIALIZED);
    CHECK(ctrl_ble_hid_end_session(&t, &rc) == CTRL_BLE_NOT_INITIALIZED);
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_NOT_INITIALIZED);
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 0u, &rc) == CTRL_TX_NOT_READY);
    CHECK(ctrl_ble_hid_send(NULL, NULL, 0u, &rc) == CTRL_TX_INVALID_REPORT);
}

static int dummy_store_cb(void *ev, void *arg) { (void)ev; (void)arg; return 0; }

static void test_init_lifecycle(void)
{
    ctrl_ble_config c = good_cfg();
    fake_ble.port_init_rc = ESP_FAIL;
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_SDK_ERROR && rc == ESP_FAIL);
    CHECK(fake_ble.add_svcs_calls == 0 && fake_ble.freertos_inits == 0);
    fake_ble.port_init_rc = ESP_OK;
    fake_ble.add_svcs_rc = BLE_HS_ENOMEM;
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_SDK_ERROR && rc == BLE_HS_ENOMEM);
    CHECK(fake_ble.port_deinits == 1 && fake_ble.freertos_inits == 0 && fake_ble.store_inits == 0);
    fake_ble.add_svcs_rc = 0;
    ble_hs_cfg.store_status_cb = dummy_store_cb; /* must be cleared, never auto-delete */
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_OK && rc == 0);
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_ALREADY_INITIALIZED);
    CHECK(ble_hs_cfg.store_status_cb == NULL && ble_hs_cfg.sm_io_cap == BLE_HS_IO_NO_INPUT_OUTPUT);
    CHECK(ble_hs_cfg.sm_bonding == 1u && ble_hs_cfg.sm_mitm == 0u && ble_hs_cfg.sm_sc == 1u);
    CHECK(fake_ble.freertos_inits == 1 && fake_ble.store_inits == 1 && fake_ble.host_task != NULL);
    CHECK(fake_ble.adv_start_calls == 0 && fake_ble.unpair_calls == 0);
}

static void test_services(void)
{
    static const uint16_t svc_uuids[3] = {0x1812, 0x180F, 0x180A};
    const struct ble_gatt_svc_def *s = fake_ble.svcs;
    const struct ble_gatt_chr_def *c;
    uint8_t out[128];
    uint16_t n = 0;
    static const uint8_t pnp[7] = {0x02, 0xB2, 0xA1, 0xD4, 0xC3, 0x23, 0x01};

    CHECK(s != NULL);
    for (int i = 0; i < 3; ++i) {
        CHECK(s[i].type == BLE_GATT_SVC_TYPE_PRIMARY && FAKE_UUID16(s[i].uuid) == svc_uuids[i]);
    }
    CHECK(s[3].uuid == NULL);
    CHECK(find_chr(0x2A4E) == NULL && find_chr(0x2A33) == NULL && find_chr(0x2A22) == NULL); /* no boot/protocol mode */
    c = find_chr(0x2A4A); CHECK(c->flags == (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC));
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0, 128, out, &n) == 0 && n == CTRL_HID_INFO_SIZE &&
          memcmp(out, ctrl_hid_information, n) == 0);
    c = find_chr(0x2A4B); CHECK(c->flags == (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC));
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0, 128, out, &n) == 0 && n == CTRL_HID_REPORT_MAP_SIZE &&
          memcmp(out, ctrl_hid_report_map, n) == 0);
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0, 8, out, &n) == BLE_ATT_ERR_INSUFFICIENT_RES);
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_WRITE_CHR, out, 1, 128, NULL, NULL) == BLE_ATT_ERR_UNLIKELY);
    c = find_chr(0x2A4C); CHECK(c->flags == (BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC));
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_WRITE_CHR, out, 2, 128, NULL, NULL) == BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN);
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0, 128, NULL, NULL) == BLE_ATT_ERR_UNLIKELY);
    c = find_chr(0x2A4D);
    CHECK(c->flags == (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY |
                       BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC));
    CHECK(c->val_handle != NULL && *c->val_handle != 0u);
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0, 128, out, &n) == 0 && n == 6u &&
          memcmp(out, report_zero, 6) == 0);
    CHECK(c->descriptors != NULL && FAKE_UUID16(c->descriptors[0].uuid) == 0x2908 &&
          c->descriptors[0].att_flags == (BLE_ATT_F_READ | BLE_ATT_F_READ_ENC) && c->descriptors[1].uuid == NULL);
    CHECK(gatt_access(c->descriptors[0].access_cb, BLE_GATT_ACCESS_OP_READ_DSC, NULL, 0, 128, out, &n) == 0 &&
          n == 2u && out[0] == CTRL_HID_REPORT_ID && out[1] == 0x01u);
    /* Battery: fixed level 0 (BAS 1.1 section 3.1.1), encrypted CCCD. */
    c = find_chr(0x2A19);
    CHECK(c->flags == (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY |
                       BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC));
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0, 128, out, &n) == 0 && n == 1u && out[0] == 0u);
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_WRITE_CHR, out, 1, 128, NULL, NULL) == BLE_ATT_ERR_UNLIKELY);
    /* DIS PnP ID: source, LE vendor, LE product, LE BCD version. */
    c = find_chr(0x2A50); CHECK(c->flags == (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC));
    CHECK(gatt_access(c->access_cb, BLE_GATT_ACCESS_OP_READ_CHR, NULL, 0, 128, out, &n) == 0 && n == 7u &&
          memcmp(out, pnp, 7) == 0);
}

static void test_explicit_advertising(void)
{
    CHECK(ctrl_ble_hid_begin_pairing(1000u, &t, &rc) == CTRL_BLE_NOT_SYNCED && fake_ble.adv_start_calls == 0);
    ble_hs_cfg.sync_cb();
    CHECK(fake_ble.adv_start_calls == 0); /* sync never advertises */
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && !t.ready);
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 0u, &rc) == CTRL_TX_NOT_READY);
    CHECK(ctrl_ble_hid_begin_pairing(0u, &t, &rc) == CTRL_BLE_INVALID_ARGUMENT);
    CHECK(ctrl_ble_hid_begin_pairing(CTRL_BLE_PAIRING_MAX_MS + 1u, &t, &rc) == CTRL_BLE_INVALID_ARGUMENT);
    fake_ble.on_block = hook_run_host;
    CHECK(ctrl_ble_hid_begin_pairing(30000u, &t, &rc) == CTRL_BLE_OK && rc == 0);
    CHECK(fake_ble.adv_start_calls == 1 && fake_ble.adv_duration == 30000 && fake_ble.gap_cb != NULL);
    CHECK(ctrl_ble_hid_begin_pairing(30000u, &t, &rc) == CTRL_BLE_BUSY && fake_ble.adv_start_calls == 1);
    CHECK(ctrl_ble_hid_end_session(&t, &rc) == CTRL_BLE_OK && fake_ble.adv_active == 0);
    CHECK(ctrl_ble_hid_end_session(&t, &rc) == CTRL_BLE_OK); /* EALREADY tolerated */
    fake_ble.adv_stop_rc = BLE_HS_EBUSY;
    CHECK(ctrl_ble_hid_end_session(&t, &rc) == CTRL_BLE_SDK_ERROR && rc == BLE_HS_EBUSY);
    fake_ble.adv_stop_rc = 0;
    {
        struct ble_gap_event e; memset(&e, 0, sizeof(e));
        e.type = BLE_GAP_EVENT_ADV_COMPLETE; gap(&e);
        e.type = BLE_GAP_EVENT_CONNECT; e.connect.status = 13; gap(&e); /* failed connect */
    }
    CHECK(fake_ble.adv_start_calls == 1); /* no automatic re-advertising */
    CHECK(fake_ble_pending() == 0 && fake_ble.event_put_while_queued == 0);
}

static void test_link_and_send(void)
{
    CHECK(ctrl_ble_hid_begin_pairing(30000u, &t, &rc) == CTRL_BLE_OK);
    make_ready(1u);
    CHECK(t.generation == 1u);
    CHECK(ctrl_ble_hid_send(NULL, report_left, 1u, &rc) == CTRL_TX_OK && rc == 0);
    CHECK(fake_ble.notify_calls == 1 && fake_ble.notify_conn == 1u && fake_ble.notify_attr == rpt());
    CHECK(fake_ble.notify_len == 6u && memcmp(fake_ble.notify_data, report_left, 6) == 0);
    CHECK(fake_ble.mbufs_live == 0 && fake_ble.mbuf_double_free == 0);
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 2u, &rc) == CTRL_TX_STALE && fake_ble.notify_calls == 1);
    /* Battery CCCD subscription is not the report subscription. */
    ev_sub(1u, 0x0099u, 1u);
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && t.ready && !t.link_reset);
    /* Stale owner state: undrained event => owner-side STALE. */
    ev_sub(1u, rpt(), 1u);
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 1u, &rc) == CTRL_TX_STALE && fake_ble.notify_calls == 1);
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && t.ready);
    /* Disconnect + handle reuse on the host before the queued send runs. */
    fake_ble.on_block = hook_handle_reuse;
    CHECK(ctrl_ble_hid_send(NULL, report_left, 1u, &rc) == CTRL_TX_STALE && fake_ble.notify_calls == 1);
    CHECK(fake_ble.mbufs_live == 0);
    fake_ble.on_block = hook_run_host;
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && !t.ready && t.link_reset && t.generation == 2u);
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 1u, &rc) == CTRL_TX_NOT_READY);
    ev_enc(1u); ev_sub(1u, rpt(), 1u);
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && t.ready);
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 1u, &rc) == CTRL_TX_STALE); /* old generation */
    /* Notify failure: mbuf consumed by the SDK call, never freed twice. */
    fake_ble.notify_rc = BLE_HS_ENOTCONN;
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 2u, &rc) == CTRL_TX_SDK_ERROR && rc == BLE_HS_ENOTCONN);
    CHECK(fake_ble.notify_calls == 2 && fake_ble.mbufs_live == 0 && fake_ble.mbuf_double_free == 0);
    fake_ble.notify_rc = 0;
    fake_ble.mbuf_alloc_fail = true;
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 2u, &rc) == CTRL_TX_SDK_ERROR && rc == BLE_HS_ENOMEM);
    CHECK(fake_ble.notify_calls == 2);
    fake_ble.mbuf_alloc_fail = false;
    {
        struct ble_gap_event e; memset(&e, 0, sizeof(e));
        e.type = BLE_GAP_EVENT_NOTIFY_TX; e.notify_tx.status = 1; gap(&e); /* diagnostic only */
        e.type = BLE_GAP_EVENT_REPEAT_PAIRING;
        CHECK(fake_ble.gap_cb(&e, NULL) == BLE_GAP_REPEAT_PAIRING_IGNORE && fake_ble.unpair_calls == 0);
    }
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 2u, &rc) == CTRL_TX_OK); /* no event posted */
    CHECK(fake_ble.blocking_takes > 0 && fake_ble.sem_double_give == 0);
}

static void test_timeouts(void)
{
    int notifies = fake_ble.notify_calls;
    /* Queued, never started before the deadline: cancelled, slot retained. */
    fake_ble.on_block = NULL; fake_ble.force_timeout = true;
    CHECK(ctrl_ble_hid_send(NULL, report_left, 2u, &rc) == CTRL_TX_SDK_ERROR && rc == BLE_HS_ETIMEOUT);
    fake_ble.force_timeout = false;
    CHECK(ctrl_ble_hid_send(NULL, report_left, 2u, &rc) == CTRL_TX_STALE && fake_ble.event_puts > 0);
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_BUSY);
    CHECK(fake_ble_run_host() == 1 && fake_ble.notify_calls == notifies); /* cancelled: no notify */
    fake_ble.on_block = hook_run_host;
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 2u, &rc) == CTRL_TX_OK && fake_ble.notify_calls == notifies + 1);
    /* Host ran (submission happened) but the owner deadline expired first:
     * reported as timeout, never as success; the late completion is
     * discarded when the slot is next claimed, not returned as a result. */
    fake_ble.force_timeout = true;
    CHECK(ctrl_ble_hid_send(NULL, report_left, 2u, &rc) == CTRL_TX_SDK_ERROR && rc == BLE_HS_ETIMEOUT);
    CHECK(fake_ble.notify_calls == notifies + 2);
    fake_ble.force_timeout = false;
    fake_ble.notify_rc = BLE_HS_EBUSY;
    CHECK(ctrl_ble_hid_send(NULL, report_zero, 2u, &rc) == CTRL_TX_SDK_ERROR && rc == BLE_HS_EBUSY);
    fake_ble.notify_rc = 0;
    CHECK(fake_ble.event_put_while_queued == 0 && fake_ble.sem_double_give == 0 && fake_ble.mbufs_live == 0);
}

static void test_bonds(void)
{
    int lost_fill;
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_BUSY && fake_ble.unpair_calls == 0); /* connected */
    ev_disconnect(1u);
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && !t.ready);
    /* Undrained connect: owner model disconnected, epoch stale => BUSY. */
    ev_connect(2u);
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_BUSY && fake_ble.unpair_calls == 0);
    ev_disconnect(2u);
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK);
    /* Lost connect event: owner never learns of it, host-context link count
     * still refuses bond removal and advertising. */
    for (lost_fill = 0; lost_fill < 16; ++lost_fill) cp_write(1u); /* fills the 16-deep queue */
    ev_connect(3u); /* dropped: queue full */
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && !t.ready);
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_BUSY && fake_ble.unpair_calls == 0);
    CHECK(ctrl_ble_hid_begin_pairing(1000u, &t, &rc) == CTRL_BLE_BUSY && fake_ble.adv_start_calls == 2);
    ev_disconnect(3u);
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK);
    fake_ble.adv_active = 1;
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_BUSY && fake_ble.unpair_calls == 0);
    fake_ble.adv_active = 0;
    fake_ble.unpair_rc = BLE_HS_ENOENT;
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_NO_BONDS && rc == BLE_HS_ENOENT);
    fake_ble.unpair_rc = BLE_HS_EDISABLED;
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_SDK_ERROR && rc == BLE_HS_EDISABLED);
    fake_ble.unpair_rc = 0;
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_OK && rc == 0 && fake_ble.unpair_calls == 3);
    /* Host reset: not synced until a new sync. */
    ble_hs_cfg.reset_cb(1); g_posted++;
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK);
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_NOT_SYNCED);
    CHECK(ctrl_ble_hid_begin_pairing(1000u, &t, &rc) == CTRL_BLE_NOT_SYNCED);
    ble_hs_cfg.sync_cb();
}

static void test_stop_after_pending_pairing(void)
{
    fake_ble.on_block = NULL;
    fake_ble.force_timeout = true;
    CHECK(ctrl_ble_hid_begin_pairing(1000u, &t, &rc) == CTRL_BLE_SDK_ERROR);
    CHECK(ctrl_ble_hid_end_session(&t, &rc) == CTRL_BLE_BUSY && !t.ready);
    fake_ble.force_timeout = false;
    hook_run_host();
    CHECK(ctrl_ble_hid_end_session(&t, &rc) == CTRL_BLE_OK);
    CHECK(fake_ble.adv_active == 0);
    fake_ble.on_block = hook_run_host;
}

static void test_epoch_exhaustion(void)
{
    CHECK(ctrl_ble_hid_begin_pairing(30000u, &t, &rc) == CTRL_BLE_OK);
    make_ready(4u);
    CHECK(g_posted < (int)CTRL_BLE_EPOCH_LIMIT);
    while (g_posted < (int)CTRL_BLE_EPOCH_LIMIT) {
        cp_write(1u);
        (void)ctrl_ble_hid_poll(&t);
    }
    /* Epoch == limit is still a valid, distinct epoch. */
    CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_OK && t.ready);
    CHECK(ctrl_ble_hid_send(NULL, report_zero, t.generation, &rc) == CTRL_TX_OK);
    /* Next event while a send is queued: the epoch cannot advance, so it
     * would still equal the job epoch; the latched exhaustion rejects it. */
    {
        int notifies = fake_ble.notify_calls;
        uint32_t gen = t.generation;
        fake_ble.on_block = hook_exhaust;
        CHECK(ctrl_ble_hid_send(NULL, report_left, gen, &rc) == CTRL_TX_STALE && fake_ble.notify_calls == notifies);
        fake_ble.on_block = hook_run_host;
        CHECK(ctrl_ble_hid_send(NULL, report_left, gen, &rc) == CTRL_TX_NOT_READY);
        CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_EPOCH_EXHAUSTED && !t.ready && t.link_reset);
        cp_write(1u); cp_write(0u);
        CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_EPOCH_EXHAUSTED && !t.ready);
        ev_disconnect(4u); ev_connect(4u); ev_enc(4u); ev_sub(4u, rpt(), 1u);
        CHECK(ctrl_ble_hid_poll(&t) == CTRL_BLE_EPOCH_EXHAUSTED && !t.ready); /* permanent */
        CHECK(ctrl_ble_hid_send(NULL, report_left, t.generation, &rc) == CTRL_TX_NOT_READY);
        CHECK(fake_ble.notify_calls == notifies);
    }
    CHECK(ctrl_ble_hid_begin_pairing(1000u, &t, &rc) == CTRL_BLE_EPOCH_EXHAUSTED);
    CHECK(ctrl_ble_hid_clear_oldest_bond(&rc) == CTRL_BLE_EPOCH_EXHAUSTED);
    CHECK(ctrl_ble_hid_end_session(&t, &rc) == CTRL_BLE_OK); /* stopping stays possible */
}

int main(void)
{
    fake_ble_reset();
    test_validation();
    test_init_lifecycle();
    test_services();
    test_explicit_advertising();
    test_link_and_send();
    test_timeouts();
    test_bonds();
    test_stop_after_pending_pairing();
    test_epoch_exhaustion();
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
