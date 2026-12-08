/*
 * ctrl_ble_hid.c - see ctrl_ble_hid.h.
 * Sources: sdk-reference ble_gap.h (event codes 129-146, sec_state 231-239,
 * enc_change 873-884, notify_tx 971-995, subscribe 1011-1032, repeat-pairing
 * returns 211-212, conn_find 2177, adv_start/stop/active 2239-2271, terminate
 * 3467, unpair 3673 "If a peer is connected, the connection is terminated",
 * unpair_oldest_peer 3686); ble_gatt.h (chr flags 133-181, notify_custom
 * 900 "consumes the supplied mbuf regardless of the outcome", chr/svc/dsc defs
 * 1043-1133, add_svcs 1330, count_cfg 1386); ble_hs.h (error codes 72-162,
 * cfg fields 279-414, BLE_HS_IO_NO_INPUT_OUTPUT 228); bleprph main.c 508-624
 * and gatt_svr.c for init order, os_mbuf_append/ble_hs_mbuf_to_flat use.
 * review-excerpts.txt: ble_gatts.c 366-385 (NOTIFY_INDICATE_ENC => CCCD
 * WRITE_ENC; READ_ENC does not protect the CCCD) and ble_gap.c 9494-9526
 * (unpair_oldest_peer: ENOENT when no bonds, EDISABLED, ENOTSUP).
 * Bluetooth SIG DIS v1.2 section 3.9 / 3.9.1.1 (PnP ID layout, source 1/2);
 * BAS v1.1 table 3.1, section 3.1.1 (Battery Level read mandatory, notify
 * optional; level 0 when no battery is present).
 */
#include "ctrl_ble_hid.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_err.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "controller_report.h"

void ble_store_config_init(void); /* as declared in bleprph main.c:53 */

/* Highest link epoch ever accepted. Native tests lower it to reach the
 * boundary; production keeps the full unsigned range. */
#ifndef CTRL_BLE_EPOCH_LIMIT
#define CTRL_BLE_EPOCH_LIMIT UINT_MAX
#endif

enum { EV_CONNECT = 1, EV_DISCONNECT, EV_ENCRYPTION, EV_SUBSCRIBE, EV_SUSPEND, EV_RESET };
typedef struct {
    uint8_t kind;
    uint8_t value;
    uint16_t conn_handle;
} ble_ev;

#define EVQ_DEPTH 16u

/* Shared with the NimBLE host task: queue + atomics only. */
static QueueHandle_t s_evq;
static atomic_uint s_link_epoch;
static atomic_bool s_epoch_exhausted;
static atomic_bool s_event_lost;
static atomic_bool s_synced;
static atomic_uint s_notify_tx_errors;
static uint8_t s_own_addr_type;      /* written before s_synced=true       */
static uint16_t s_report_val_handle; /* filled at GATT registration        */
static const uint8_t s_neutral[CONTROLLER_REPORT_SIZE] = {0};
/* BAS v1.1 section 3.1.1: no battery present => level 0, never changes. */
static const uint8_t s_battery_level[1] = {0};
static uint8_t s_pnp_id[CTRL_BLE_PNP_ID_SIZE]; /* written by init before registration */

/* Host task only: links seen by the GAP callback, independent of the event
 * queue, so lost or undrained events cannot hide an actual connection. */
static unsigned s_host_links;

/* Owner task only. */
static bool s_started;
static bool s_faulted;
static ctrl_ble_readiness s_model;
static unsigned s_model_epoch;

/* Host jobs: notification, advertising start and bond removal execute on
 * NimBLE's host event queue, the same task that runs every GAP/GATT callback,
 * so the final epoch and connection checks cannot interleave with a
 * callback. One static slot; a timed-out job is never reused until drained. */
enum { JOB_IDLE, JOB_QUEUED, JOB_RUNNING, JOB_CANCELLED, JOB_DONE };
enum { JOB_SEND = 1, JOB_ADVERTISE, JOB_UNPAIR };
enum { OUT_OK, OUT_STALE, OUT_NOT_SYNCED, OUT_BUSY, OUT_SDK_ERROR, OUT_NO_BONDS, OUT_TIMEOUT };
static atomic_int s_job_state;
static struct ble_npl_event s_job_event;
static SemaphoreHandle_t s_job_done;
static uint8_t s_job_kind;
static unsigned s_job_epoch;
static uint8_t s_tx_bytes[CONTROLLER_REPORT_SIZE];
static uint16_t s_tx_conn;
static uint32_t s_adv_ms;
static int s_job_outcome;
static int s_job_rc;

static int gap_event_cb(struct ble_gap_event *event, void *arg);

static void set_rc(int *out, int rc)
{
    if (out != NULL) {
        *out = rc;
    }
}

static int advertise(uint32_t duration_ms)
{
    struct ble_hs_adv_fields fields;
    struct ble_gap_adv_params params;
    ble_uuid16_t hid_uuid = BLE_UUID16_INIT(0x1812);
    const char *name = ble_svc_gap_device_name();
    int rc;

    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (uint8_t *)name;
    fields.name_len = (uint8_t)strlen(name);
    fields.name_is_complete = 1;
    fields.uuids16 = &hid_uuid;
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        return rc;
    }
    memset(&params, 0, sizeof(params));
    params.conn_mode = BLE_GAP_CONN_MODE_UND;
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    return ble_gap_adv_start(s_own_addr_type, NULL, (int32_t)duration_ms, &params,
                             gap_event_cb, NULL);
}

static void host_job(struct ble_npl_event *event)
{
    int expected = JOB_QUEUED;
    int rc = 0;
    int out;
    (void)event;
    if (!atomic_compare_exchange_strong(&s_job_state, &expected, JOB_RUNNING)) {
        out = OUT_STALE; /* cancelled by the owner deadline before running */
    } else if (!atomic_load(&s_synced)) {
        out = OUT_NOT_SYNCED;
    } else if (atomic_load(&s_epoch_exhausted) || atomic_load(&s_event_lost) ||
               atomic_load(&s_link_epoch) != s_job_epoch) {
        out = OUT_STALE;
    } else if (s_job_kind == JOB_SEND) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(s_tx_bytes, sizeof(s_tx_bytes));
        /* notify_custom consumes om on every outcome; never freed here. */
        rc = om == NULL ? BLE_HS_ENOMEM : ble_gatts_notify_custom(s_tx_conn, s_report_val_handle, om);
        out = rc == 0 ? OUT_OK : OUT_SDK_ERROR;
    } else if (s_host_links != 0u || ble_gap_adv_active() != 0) {
        out = OUT_BUSY; /* actual host-context state, not the owner model */
    } else if (s_job_kind == JOB_ADVERTISE) {
        rc = advertise(s_adv_ms);
        out = rc == 0 ? OUT_OK : OUT_SDK_ERROR;
    } else {
        rc = ble_gap_unpair_oldest_peer();
        out = rc == 0 ? OUT_OK : (rc == BLE_HS_ENOENT ? OUT_NO_BONDS : OUT_SDK_ERROR);
    }
    s_job_outcome = out;
    s_job_rc = rc;
    atomic_store(&s_job_state, JOB_DONE);
    xSemaphoreGive(s_job_done);
}

/* Owner task: make the slot IDLE, consuming a late completion if one is
 * waiting. False while a cancelled or running job still owns the slot. */
static bool job_claim(void)
{
    if (atomic_load(&s_job_state) == JOB_IDLE) {
        return true;
    }
    if (xSemaphoreTake(s_job_done, 0) != pdTRUE) {
        return false;
    }
    atomic_store(&s_job_state, JOB_IDLE); /* discard late completion */
    return true;
}

/* Owner task, after job_claim and job parameters are written. */
static int job_run(uint8_t kind, int *rc)
{
    int out;
    s_job_kind = kind;
    s_job_epoch = s_model_epoch;
    atomic_store(&s_job_state, JOB_QUEUED);
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_job_event);
    /* Design deadline, not measured performance. */
    if (xSemaphoreTake(s_job_done, pdMS_TO_TICKS(100) + 1) != pdTRUE) {
        int expected = JOB_QUEUED;
        /* Fails if the host already started: the action may have happened. */
        (void)atomic_compare_exchange_strong(&s_job_state, &expected, JOB_CANCELLED);
        *rc = BLE_HS_ETIMEOUT;
        return OUT_TIMEOUT;
    }
    out = s_job_outcome;
    *rc = s_job_rc;
    atomic_store(&s_job_state, JOB_IDLE);
    return out;
}

/*
 * Host task only. Enqueue, then advance the epoch (saturating). These two
 * steps are NOT atomic as a pair: an owner-side check between them still sees
 * the old epoch and may queue a job. Safety comes from host_job re-checking
 * the epoch on this same task after the increment has completed, and from
 * ctrl_ble_hid_poll reading the epoch before draining (so s_model_epoch never
 * covers an undrained event). At the limit the epoch never wraps: exhaustion
 * is latched and every later job and send is refused.
 */
static void post_event(uint8_t kind, uint16_t handle, uint8_t value)
{
    ble_ev ev;
    unsigned cur;
    ev.kind = kind;
    ev.value = value;
    ev.conn_handle = handle;
    if (xQueueSend(s_evq, &ev, 0) != pdTRUE) {
        atomic_store(&s_event_lost, true);
    }
    cur = atomic_load(&s_link_epoch);
    for (;;) {
        if (cur >= CTRL_BLE_EPOCH_LIMIT) {
            atomic_store(&s_epoch_exhausted, true);
            return;
        }
        if (atomic_compare_exchange_strong(&s_link_epoch, &cur, cur + 1u)) {
            return;
        }
    }
}

static void count_saturating(atomic_uint *counter)
{
    unsigned cur = atomic_load(counter);
    while (cur != UINT_MAX && !atomic_compare_exchange_strong(counter, &cur, cur + 1u)) {
        /* cur was refreshed by the failed exchange */
    }
}

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    struct ble_gap_conn_desc desc;
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_host_links++;
            post_event(EV_CONNECT, event->connect.conn_handle, 0u);
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        if (s_host_links > 0u) {
            s_host_links--;
        }
        post_event(EV_DISCONNECT, event->disconnect.conn.conn_handle, 0u);
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE: {
        uint8_t enc = 0u;
        if (event->enc_change.status == 0 &&
            ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0 &&
            desc.sec_state.encrypted) {
            enc = 1u;
        }
        post_event(EV_ENCRYPTION, event->enc_change.conn_handle, enc);
        return 0;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_report_val_handle) {
            post_event(EV_SUBSCRIBE, event->subscribe.conn_handle,
                       event->subscribe.cur_notify ? 1u : 0u);
        }
        return 0;
    case BLE_GAP_EVENT_NOTIFY_TX:
        if (event->notify_tx.status != 0) {
            count_saturating(&s_notify_tx_errors); /* diagnostic only */
        }
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        /* Never delete a bond implicitly; clearing is an explicit API. */
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    default:
        return 0;
    }
}

static int read_const(struct ble_gatt_access_ctxt *ctxt, const uint8_t *data, uint16_t len)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR && ctxt->op != BLE_GATT_ACCESS_OP_READ_DSC) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    return os_mbuf_append(ctxt->om, data, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int access_info(uint16_t c, uint16_t a, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)c; (void)a; (void)arg;
    return read_const(ctxt, ctrl_hid_information, CTRL_HID_INFO_SIZE);
}

static int access_map(uint16_t c, uint16_t a, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)c; (void)a; (void)arg;
    return read_const(ctxt, ctrl_hid_report_map, CTRL_HID_REPORT_MAP_SIZE);
}

/* A read returns the neutral report; reads are not a delivery path. */
static int access_report(uint16_t c, uint16_t a, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)c; (void)a; (void)arg;
    return read_const(ctxt, s_neutral, CONTROLLER_REPORT_SIZE);
}

static int access_report_ref(uint16_t c, uint16_t a, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)c; (void)a; (void)arg;
    return read_const(ctxt, ctrl_hid_report_reference, 2u);
}

static int access_battery(uint16_t c, uint16_t a, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)c; (void)a; (void)arg;
    return read_const(ctxt, s_battery_level, 1u);
}

static int access_pnp(uint16_t c, uint16_t a, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)c; (void)a; (void)arg;
    return read_const(ctxt, s_pnp_id, CTRL_BLE_PNP_ID_SIZE);
}

/* HID Control Point: 0x00 suspend, 0x01 exit suspend; others ignored. */
static int access_control(uint16_t conn, uint16_t a, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint8_t value = 0u;
    uint16_t len = 0u;
    (void)a; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (OS_MBUF_PKTLEN(ctxt->om) != 1u) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    if (ble_hs_mbuf_to_flat(ctxt->om, &value, 1u, &len) != 0 || len != 1u) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (value <= 1u) {
        post_event(EV_SUSPEND, conn, value == 0u ? 1u : 0u);
    }
    return 0;
}

static struct ble_gatt_dsc_def s_report_dscs[] = {
    {.uuid = BLE_UUID16_DECLARE(0x2908), /* Report Reference */
     .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
     .access_cb = access_report_ref},
    {0},
};

/* Report protocol only (no Protocol Mode, no boot report) pending the
 * normative HIDS/HOGP audit. NOTIFY_INDICATE_ENC makes the CCCD write
 * require encryption (ble_gatts.c 366-385); READ_ENC covers the value only. */
static const struct ble_gatt_chr_def s_hid_chrs[] = {
    {.uuid = BLE_UUID16_DECLARE(0x2A4A), .access_cb = access_info, /* HID Information */
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC},
    {.uuid = BLE_UUID16_DECLARE(0x2A4B), .access_cb = access_map, /* Report Map */
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC},
    {.uuid = BLE_UUID16_DECLARE(0x2A4C), .access_cb = access_control, /* HID Control Point */
     .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC},
    {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = access_report, /* Input Report */
     .descriptors = s_report_dscs,
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY |
              BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC,
     .val_handle = &s_report_val_handle},
    {0},
};

/* Design choice: one fixed no-battery instance. Notify is declared (BAS
 * table 3.1 optional) with an encrypted CCCD, but the value never changes,
 * so no notification is ever sent. READ_ENC matches the HID characteristics. */
static const struct ble_gatt_chr_def s_bas_chrs[] = {
    {.uuid = BLE_UUID16_DECLARE(0x2A19), .access_cb = access_battery, /* Battery Level */
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY |
              BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC},
    {0},
};

static const struct ble_gatt_chr_def s_dis_chrs[] = {
    {.uuid = BLE_UUID16_DECLARE(0x2A50), .access_cb = access_pnp, /* PnP ID */
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC},
    {0},
};

static const struct ble_gatt_svc_def s_svcs[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = BLE_UUID16_DECLARE(0x1812), /* HID */
     .characteristics = s_hid_chrs},
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = BLE_UUID16_DECLARE(0x180F), /* Battery */
     .characteristics = s_bas_chrs},
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = BLE_UUID16_DECLARE(0x180A), /* Device Information */
     .characteristics = s_dis_chrs},
    {0},
};

static void on_reset(int reason)
{
    (void)reason;
    atomic_store(&s_synced, false);
    s_host_links = 0u; /* design assumption: a host reset drops every link */
    post_event(EV_RESET, BLE_HS_CONN_HANDLE_NONE, 0u);
}

/* Records address type only; never advertises automatically. */
static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) != 0) {
        return;
    }
    if (ble_hs_id_infer_auto(0, &s_own_addr_type) != 0) {
        return;
    }
    atomic_store(&s_synced, true);
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static bool is_bcd16(uint16_t v)
{
    for (unsigned shift = 0u; shift < 16u; shift += 4u) {
        if (((v >> shift) & 0xFu) > 9u) {
            return false;
        }
    }
    return true;
}

ctrl_ble_status ctrl_ble_hid_validate_config(const ctrl_ble_config *cfg)
{
    size_t name_len;
    if (cfg == NULL || cfg->device_name == NULL) {
        return CTRL_BLE_INVALID_ARGUMENT;
    }
    name_len = strlen(cfg->device_name);
    if (name_len == 0u || name_len > CTRL_BLE_NAME_MAX) {
        return CTRL_BLE_INVALID_ARGUMENT;
    }
    if (cfg->power_source != (uint8_t)CTRL_BLE_POWER_USB_ONLY_NO_BATTERY) {
        return CTRL_BLE_POWER_UNDECLARED;
    }
    if ((cfg->pnp.vendor_id_source != (uint8_t)CTRL_BLE_PNP_SOURCE_BLUETOOTH_SIG &&
         cfg->pnp.vendor_id_source != (uint8_t)CTRL_BLE_PNP_SOURCE_USB_IF) ||
        !is_bcd16(cfg->pnp.product_version)) {
        return CTRL_BLE_INVALID_IDENTITY;
    }
    if (!cfg->pnp.identity_reviewed) {
        return CTRL_BLE_IDENTITY_UNREVIEWED;
    }
    return CTRL_BLE_OK;
}

static void pack_pnp(const ctrl_ble_pnp_id *p)
{
    s_pnp_id[0] = p->vendor_id_source;
    s_pnp_id[1] = (uint8_t)(p->vendor_id & 0xFFu);
    s_pnp_id[2] = (uint8_t)(p->vendor_id >> 8);
    s_pnp_id[3] = (uint8_t)(p->product_id & 0xFFu);
    s_pnp_id[4] = (uint8_t)(p->product_id >> 8);
    s_pnp_id[5] = (uint8_t)(p->product_version & 0xFFu);
    s_pnp_id[6] = (uint8_t)(p->product_version >> 8);
}

ctrl_ble_status ctrl_ble_hid_init(const ctrl_ble_config *cfg, int *sdk_rc)
{
    ctrl_ble_status st;
    int rc;
    esp_err_t err;

    set_rc(sdk_rc, 0);
    if (s_faulted) {
        return CTRL_BLE_FAULTED;
    }
    if (s_started) {
        return CTRL_BLE_ALREADY_INITIALIZED;
    }
    st = ctrl_ble_hid_validate_config(cfg);
    if (st != CTRL_BLE_OK) {
        return st; /* before any queue, semaphore or SDK side effect */
    }
    if (s_evq == NULL) {
        s_evq = xQueueCreate(EVQ_DEPTH, sizeof(ble_ev));
        if (s_evq == NULL) {
            return CTRL_BLE_NO_MEMORY;
        }
    }
    if (s_job_done == NULL) {
        s_job_done = xSemaphoreCreateBinary();
        if (s_job_done == NULL) {
            return CTRL_BLE_NO_MEMORY;
        }
    }
    err = nimble_port_init();
    if (err != ESP_OK) {
        set_rc(sdk_rc, (int)err);
        return CTRL_BLE_SDK_ERROR;
    }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    /* Explicitly no store_status_cb: ble_store_util_status_rr would delete the
     * oldest bond automatically when the store is full. */
    ble_hs_cfg.store_status_cb = NULL;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = (uint8_t)(ble_hs_cfg.sm_our_key_dist |
                                           BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    ble_hs_cfg.sm_their_key_dist = (uint8_t)(ble_hs_cfg.sm_their_key_dist |
                                             BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);

    pack_pnp(&cfg->pnp);
    ble_svc_gap_init();
    ble_svc_gatt_init();
    rc = ble_gatts_count_cfg(s_svcs);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(s_svcs);
    }
    if (rc == 0) {
        rc = ble_svc_gap_device_name_set(cfg->device_name);
    }
    if (rc != 0) {
        set_rc(sdk_rc, rc);
        if (nimble_port_deinit() != ESP_OK) {
            s_faulted = true; /* stack state unknown: refuse further init */
            return CTRL_BLE_FAULTED;
        }
        return CTRL_BLE_SDK_ERROR;
    }
    ble_store_config_init();
    ctrl_ble_readiness_init(&s_model);
    s_model_epoch = atomic_load(&s_link_epoch);
    s_started = true;
    ble_npl_event_init(&s_job_event, host_job, NULL);
    nimble_port_freertos_init(host_task);
    return CTRL_BLE_OK;
}

static void apply_event(const ble_ev *ev, ctrl_ble_transition *t)
{
    switch (ev->kind) {
    case EV_CONNECT:
        /* Report-protocol-only service: no host can select boot mode. */
        if (ctrl_ble_readiness_on_connect(&s_model, ev->conn_handle, true, t) != CTRL_RD_OK) {
            /* Unusable second/exhausted link: explicit fault action. */
            (void)ble_gap_terminate(ev->conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        break;
    case EV_DISCONNECT:
        (void)ctrl_ble_readiness_on_disconnect(&s_model, ev->conn_handle, t);
        break;
    case EV_ENCRYPTION:
        (void)ctrl_ble_readiness_on_encryption(&s_model, ev->conn_handle, ev->value != 0u, t);
        break;
    case EV_SUBSCRIBE:
        (void)ctrl_ble_readiness_on_subscribe(&s_model, ev->conn_handle, ev->value != 0u, t);
        break;
    case EV_SUSPEND:
        (void)ctrl_ble_readiness_on_suspend(&s_model, ev->conn_handle, ev->value != 0u, t);
        break;
    case EV_RESET:
        (void)ctrl_ble_readiness_on_host_reset(&s_model, t);
        break;
    default:
        break;
    }
}

/* Permanent: s_model.exhausted is never cleared by any readiness event. */
static void fail_closed_epoch(ctrl_ble_transition *t)
{
    s_model.exhausted = true;
    if (t->ready) {
        t->link_reset = true;
    }
    t->ready = false;
}

ctrl_ble_status ctrl_ble_hid_poll(ctrl_ble_transition *t)
{
    ble_ev ev;
    unsigned epoch;
    if (t == NULL) {
        return CTRL_BLE_INVALID_ARGUMENT;
    }
    ctrl_ble_transition_begin(&s_model, t);
    if (!s_started) {
        return CTRL_BLE_NOT_INITIALIZED;
    }
    epoch = atomic_load(&s_link_epoch); /* read before draining */
    while (xQueueReceive(s_evq, &ev, 0) == pdTRUE) {
        apply_event(&ev, t);
    }
    if (atomic_exchange(&s_event_lost, false)) {
        (void)ctrl_ble_readiness_on_event_loss(&s_model, t);
    }
    s_model_epoch = epoch;
    if (atomic_load(&s_epoch_exhausted)) {
        fail_closed_epoch(t);
        return CTRL_BLE_EPOCH_EXHAUSTED;
    }
    return CTRL_BLE_OK;
}

static ctrl_ble_status job_status(int out)
{
    switch (out) {
    case OUT_OK:         return CTRL_BLE_OK;
    case OUT_NOT_SYNCED: return CTRL_BLE_NOT_SYNCED;
    case OUT_NO_BONDS:   return CTRL_BLE_NO_BONDS;
    case OUT_SDK_ERROR:
    case OUT_TIMEOUT:    return CTRL_BLE_SDK_ERROR;
    default:             return CTRL_BLE_BUSY; /* stale epoch, link or advertising */
    }
}

ctrl_ble_status ctrl_ble_hid_begin_pairing(uint32_t duration_ms, ctrl_ble_transition *t, int *sdk_rc)
{
    int rc = 0;
    ctrl_ble_status st;

    set_rc(sdk_rc, 0);
    if (t == NULL || duration_ms == 0u || duration_ms > CTRL_BLE_PAIRING_MAX_MS) {
        return CTRL_BLE_INVALID_ARGUMENT;
    }
    ctrl_ble_transition_begin(&s_model, t);
    if (!s_started) {
        return CTRL_BLE_NOT_INITIALIZED;
    }
    if (atomic_load(&s_epoch_exhausted)) {
        return CTRL_BLE_EPOCH_EXHAUSTED;
    }
    if (!atomic_load(&s_synced)) {
        return CTRL_BLE_NOT_SYNCED;
    }
    if (s_model.connected || !job_claim()) {
        return CTRL_BLE_BUSY;
    }
    s_adv_ms = duration_ms;
    st = job_status(job_run(JOB_ADVERTISE, &rc));
    set_rc(sdk_rc, rc);
    if (st == CTRL_BLE_OK) {
        (void)ctrl_ble_readiness_set_intent(&s_model, true, t);
    }
    return st;
}

ctrl_ble_status ctrl_ble_hid_end_session(ctrl_ble_transition *t, int *sdk_rc)
{
    int rc;
    set_rc(sdk_rc, 0);
    if (t == NULL) {
        return CTRL_BLE_INVALID_ARGUMENT;
    }
    ctrl_ble_transition_begin(&s_model, t);
    if (!s_started) {
        return CTRL_BLE_NOT_INITIALIZED;
    }
    (void)ctrl_ble_readiness_set_intent(&s_model, false, t);
    /* A timed-out host job may still start advertising. Do not report a
     * completed stop until that job has drained; owner retries end_session. */
    if (!job_claim()) {
        return CTRL_BLE_BUSY;
    }
    /* Actual SDK state instead of owner bookkeeping, which may be stale. */
    rc = ble_gap_adv_stop();
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        set_rc(sdk_rc, rc); /* intent is already cleared */
        return CTRL_BLE_SDK_ERROR;
    }
    return CTRL_BLE_OK;
}

ctrl_ble_status ctrl_ble_hid_clear_oldest_bond(int *sdk_rc)
{
    int rc = 0;
    ctrl_ble_status st;
    set_rc(sdk_rc, 0);
    if (!s_started) {
        return CTRL_BLE_NOT_INITIALIZED;
    }
    if (atomic_load(&s_epoch_exhausted)) {
        return CTRL_BLE_EPOCH_EXHAUSTED;
    }
    if (!atomic_load(&s_synced)) {
        return CTRL_BLE_NOT_SYNCED;
    }
    if (s_model.connected || !job_claim()) {
        return CTRL_BLE_BUSY;
    }
    st = job_status(job_run(JOB_UNPAIR, &rc));
    set_rc(sdk_rc, rc); /* BLE_HS_ENOENT with CTRL_BLE_NO_BONDS */
    return st;
}

ctrl_tx_status ctrl_ble_hid_send(void *ctx, const uint8_t report[CONTROLLER_REPORT_SIZE],
                                 uint32_t generation, int *sdk_rc)
{
    controller_report decoded;
    int rc = 0;
    int out;
    (void)ctx;
    set_rc(sdk_rc, 0);
    if (report == NULL ||
        controller_report_unpack(report, CONTROLLER_REPORT_SIZE, &decoded) != CONTROLLER_REPORT_OK) {
        return CTRL_TX_INVALID_REPORT;
    }
    if (!s_started || atomic_load(&s_epoch_exhausted) || !ctrl_ble_readiness_ready(&s_model)) {
        return CTRL_TX_NOT_READY;
    }
    if (generation != s_model.generation || atomic_load(&s_link_epoch) != s_model_epoch ||
        atomic_load(&s_event_lost)) {
        return CTRL_TX_STALE; /* undrained link event: poll first */
    }
    if (!job_claim()) {
        return CTRL_TX_STALE; /* earlier job still owns the slot */
    }
    memcpy(s_tx_bytes, report, sizeof(s_tx_bytes));
    s_tx_conn = s_model.conn_handle;
    out = job_run(JOB_SEND, &rc);
    set_rc(sdk_rc, rc);
    switch (out) {
    case OUT_OK:         return CTRL_TX_OK; /* SDK submission only, never host delivery */
    case OUT_NOT_SYNCED: return CTRL_TX_NOT_READY;
    case OUT_SDK_ERROR:
    case OUT_TIMEOUT:    return CTRL_TX_SDK_ERROR;
    default:             return CTRL_TX_STALE;
    }
}
