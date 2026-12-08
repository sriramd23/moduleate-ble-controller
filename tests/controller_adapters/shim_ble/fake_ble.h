/* FAKE FreeRTOS/NimBLE SHIM for native single-thread tests of the actual
 * ctrl_ble_hid.c. Only the names that file uses are declared. Names and
 * BLE_HS_x, BLE_GATT_CHR_F_x and BLE_GATT_ACCESS_OP_x values mirror the pinned
 * ESP-IDF v5.5.5 headers in sdk-reference; every other numeric value and all
 * behaviour here is synthetic. Interleavings are deterministic steps on one
 * thread, never evidence about real concurrency, timing or the SDK. */
#ifndef FAKE_BLE_H
#define FAKE_BLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* ---- FreeRTOS ---- */
typedef uint32_t TickType_t;
typedef int BaseType_t;
#define pdTRUE  1
#define pdFALSE 0
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
typedef struct fake_queue *QueueHandle_t;
typedef struct fake_sem *SemaphoreHandle_t;
typedef void (*TaskFunction_t)(void *);
QueueHandle_t xQueueCreate(size_t depth, size_t item_size);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);

/* ---- NimBLE porting layer ---- */
struct ble_npl_event;
typedef void ble_npl_event_fn(struct ble_npl_event *ev);
struct ble_npl_event { ble_npl_event_fn *fn; void *arg; bool queued; };
struct ble_npl_eventq { int unused; };
void ble_npl_event_init(struct ble_npl_event *ev, ble_npl_event_fn *fn, void *arg);
void ble_npl_eventq_put(struct ble_npl_eventq *q, struct ble_npl_event *ev);
struct ble_npl_eventq *nimble_port_get_dflt_eventq(void);
esp_err_t nimble_port_init(void);
esp_err_t nimble_port_deinit(void);
void nimble_port_run(void);
void nimble_port_freertos_init(TaskFunction_t fn);
void nimble_port_freertos_deinit(void);

/* ---- host error codes (ble_hs.h 72-162) ---- */
#define BLE_HS_EALREADY   2
#define BLE_HS_EINVAL     3
#define BLE_HS_ENOENT     5
#define BLE_HS_ENOMEM     6
#define BLE_HS_ENOTCONN   7
#define BLE_HS_ENOTSUP    8
#define BLE_HS_ETIMEOUT   13
#define BLE_HS_EBUSY      15
#define BLE_HS_EDISABLED  30
#define BLE_HS_CONN_HANDLE_NONE 0xffff
#define BLE_HS_IO_NO_INPUT_OUTPUT 3
#define BLE_SM_PAIR_KEY_DIST_ENC 0x01
#define BLE_SM_PAIR_KEY_DIST_ID  0x02
#define BLE_ERR_REM_USER_CONN_TERM 0x13

/* ---- mbuf ---- */
#define FAKE_MBUF_CAP 128u
struct os_mbuf { uint8_t data[FAKE_MBUF_CAP]; uint16_t len; uint16_t cap; };
#define OS_MBUF_PKTLEN(om) ((om)->len)
int os_mbuf_append(struct os_mbuf *om, const void *data, uint16_t len);
struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len);
int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len, uint16_t *out_len);

/* ---- UUIDs: FAKE encoding, the 16-bit value is carried in the pointer ---- */
typedef struct { uint8_t type; } ble_uuid_t;
typedef struct { ble_uuid_t u; uint16_t value; } ble_uuid16_t;
#define BLE_UUID16_INIT(v) {{16u}, (v)}
#define BLE_UUID16_DECLARE(v) ((const ble_uuid_t *)(uintptr_t)(0x10000u | (unsigned)(v)))
#define FAKE_UUID16(p) ((uint16_t)((uintptr_t)(p) & 0xFFFFu))

/* ---- ATT / GATT ---- */
#define BLE_ATT_F_READ       0x01
#define BLE_ATT_F_WRITE      0x02
#define BLE_ATT_F_READ_ENC   0x04
#define BLE_ATT_F_WRITE_ENC  0x08
#define BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN 0x0d
#define BLE_ATT_ERR_UNLIKELY               0x0e
#define BLE_ATT_ERR_INSUFFICIENT_RES       0x11
#define BLE_GATT_ACCESS_OP_READ_CHR  0
#define BLE_GATT_ACCESS_OP_WRITE_CHR 1
#define BLE_GATT_ACCESS_OP_READ_DSC  2
#define BLE_GATT_ACCESS_OP_WRITE_DSC 3
#define BLE_GATT_CHR_F_READ                0x00000002
#define BLE_GATT_CHR_F_WRITE_NO_RSP        0x00000004
#define BLE_GATT_CHR_F_WRITE               0x00000008
#define BLE_GATT_CHR_F_NOTIFY              0x00000010
#define BLE_GATT_CHR_F_INDICATE            0x00000020
#define BLE_GATT_CHR_F_READ_ENC            0x00000200
#define BLE_GATT_CHR_F_WRITE_ENC           0x00001000
#define BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC 0x00008000
#define BLE_GATT_SVC_TYPE_PRIMARY 1
typedef uint32_t ble_gatt_chr_flags;
struct ble_gatt_access_ctxt { uint8_t op; struct os_mbuf *om; };
typedef int ble_gatt_access_fn(uint16_t conn_handle, uint16_t attr_handle,
                               struct ble_gatt_access_ctxt *ctxt, void *arg);
struct ble_gatt_dsc_def { const ble_uuid_t *uuid; uint8_t att_flags; ble_gatt_access_fn *access_cb; void *arg; };
struct ble_gatt_chr_def {
    const ble_uuid_t *uuid; ble_gatt_access_fn *access_cb; void *arg;
    struct ble_gatt_dsc_def *descriptors; ble_gatt_chr_flags flags; uint16_t *val_handle;
};
struct ble_gatt_svc_def { uint8_t type; const ble_uuid_t *uuid; const struct ble_gatt_chr_def *characteristics; };
int ble_gatts_count_cfg(const struct ble_gatt_svc_def *defs);
int ble_gatts_add_svcs(const struct ble_gatt_svc_def *svcs);
int ble_gatts_notify_custom(uint16_t conn_handle, uint16_t att_handle, struct os_mbuf *om);

/* ---- GAP ---- */
enum {
    BLE_GAP_EVENT_CONNECT = 0, BLE_GAP_EVENT_DISCONNECT = 1, BLE_GAP_EVENT_ADV_COMPLETE = 9,
    BLE_GAP_EVENT_ENC_CHANGE = 10, BLE_GAP_EVENT_NOTIFY_TX = 13, BLE_GAP_EVENT_SUBSCRIBE = 14,
    BLE_GAP_EVENT_REPEAT_PAIRING = 17
};
#define BLE_GAP_REPEAT_PAIRING_RETRY  1
#define BLE_GAP_REPEAT_PAIRING_IGNORE 2
#define BLE_GAP_CONN_MODE_UND 2
#define BLE_GAP_DISC_MODE_GEN 2
#define BLE_HS_ADV_F_DISC_GEN    0x02
#define BLE_HS_ADV_F_BREDR_UNSUP 0x04
typedef struct { uint8_t type; uint8_t val[6]; } ble_addr_t;
struct ble_gap_sec_state { unsigned encrypted : 1; };
struct ble_gap_conn_desc { struct ble_gap_sec_state sec_state; uint16_t conn_handle; };
struct ble_gap_event {
    uint8_t type; /* FAKE layout: separate members, not the SDK union */
    struct { int status; uint16_t conn_handle; } connect;
    struct { int reason; struct ble_gap_conn_desc conn; } disconnect;
    struct { int reason; } adv_complete;
    struct { int status; uint16_t conn_handle; } enc_change;
    struct { int status; uint16_t conn_handle; uint16_t attr_handle; } notify_tx;
    struct { uint16_t conn_handle; uint16_t attr_handle; uint8_t reason;
             unsigned prev_notify : 1; unsigned cur_notify : 1; } subscribe;
    struct { uint16_t conn_handle; } repeat_pairing;
};
typedef int ble_gap_event_fn(struct ble_gap_event *event, void *arg);
struct ble_hs_adv_fields {
    uint8_t flags; uint8_t *name; uint8_t name_len; unsigned name_is_complete : 1;
    const ble_uuid16_t *uuids16; uint8_t num_uuids16; unsigned uuids16_is_complete : 1;
};
struct ble_gap_adv_params { uint8_t conn_mode; uint8_t disc_mode; };
int ble_gap_adv_set_fields(const struct ble_hs_adv_fields *fields);
int ble_gap_adv_start(uint8_t own_addr_type, const ble_addr_t *direct_addr, int32_t duration_ms,
                      const struct ble_gap_adv_params *params, ble_gap_event_fn *cb, void *cb_arg);
int ble_gap_adv_stop(void);
int ble_gap_adv_active(void);
int ble_gap_conn_find(uint16_t handle, struct ble_gap_conn_desc *out_desc);
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason);
int ble_gap_unpair_oldest_peer(void);

/* ---- host config / util / services ---- */
typedef void ble_hs_reset_fn(int reason);
typedef void ble_hs_sync_fn(void);
typedef int ble_store_status_fn(void *event, void *arg);
struct ble_hs_cfg {
    uint8_t sm_io_cap; unsigned sm_bonding : 1; unsigned sm_mitm : 1; unsigned sm_sc : 1;
    uint8_t sm_our_key_dist; uint8_t sm_their_key_dist;
    ble_hs_reset_fn *reset_cb; ble_hs_sync_fn *sync_cb; ble_store_status_fn *store_status_cb;
};
extern struct ble_hs_cfg ble_hs_cfg;
int ble_hs_util_ensure_addr(int prefer_random);
int ble_hs_id_infer_auto(int privacy, uint8_t *out_addr_type);
void ble_svc_gap_init(void);
void ble_svc_gatt_init(void);
int ble_svc_gap_device_name_set(const char *name);
const char *ble_svc_gap_device_name(void);

/* ---- fake control/observation (test only) ---- */
typedef struct {
    int queue_creates, sem_creates, port_inits, port_deinits, freertos_inits, store_inits;
    esp_err_t port_init_rc, port_deinit_rc;
    int count_cfg_rc, add_svcs_rc, name_set_rc, add_svcs_calls;
    const struct ble_gatt_svc_def *svcs;
    TaskFunction_t host_task;
    int ensure_addr_rc, infer_rc;
    int set_fields_calls, adv_start_calls, adv_start_rc, adv_stop_calls, adv_stop_rc, adv_active;
    int32_t adv_duration;
    ble_gap_event_fn *gap_cb;
    int terminate_calls; uint16_t terminate_handle;
    int unpair_calls, unpair_rc;
    int conn_find_rc; bool conn_encrypted;
    int notify_calls, notify_rc; uint16_t notify_conn, notify_attr;
    uint8_t notify_data[16]; uint16_t notify_len;
    bool mbuf_alloc_fail; int mbufs_live, mbuf_double_free;
    int event_puts, event_put_while_queued, sem_double_give;
    bool force_timeout;          /* blocking take returns pdFALSE after on_block */
    void (*on_block)(void);      /* "host progress" while the owner waits */
    int blocking_takes;
} fake_ble_state;
extern fake_ble_state fake_ble;
void fake_ble_reset(void);
int fake_ble_run_host(void);  /* runs queued host jobs FIFO; returns count */
int fake_ble_pending(void);

#endif
