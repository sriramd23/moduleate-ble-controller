/* FAKE FreeRTOS/NimBLE behaviour for native tests. Not SDK behaviour evidence. */
#include <string.h>
#include <stdatomic.h>
#include "fake_ble.h"

fake_ble_state fake_ble;
struct ble_hs_cfg ble_hs_cfg;

bool fake_atomic_exchange_bool(bool *p, bool v) { bool old = *p; *p = v; return old; }
bool fake_atomic_cas_int(int *p, int *e, int d)
{
    if (*p == *e) { *p = d; return true; }
    *e = *p; return false;
}
bool fake_atomic_cas_uint(unsigned *p, unsigned *e, unsigned d)
{
    if (*p == *e) { *p = d; return true; }
    *e = *p; return false;
}

/* One queue (8-byte items max) and one binary semaphore. */
#define FQ_MAX 64
struct fake_queue { size_t depth, size, head, count; uint8_t items[FQ_MAX][8]; };
struct fake_sem { int count; };
static struct fake_queue s_q;
static struct fake_sem s_sem;
static struct ble_npl_eventq s_eventq;
static struct ble_npl_event *s_pending[8];
static int s_pending_count;
static struct os_mbuf s_mbufs[4];
static bool s_mbuf_used[4];
static const char *s_name = "";

void fake_ble_reset(void)
{
    memset(&fake_ble, 0, sizeof(fake_ble));
    memset(&s_q, 0, sizeof(s_q));
    s_sem.count = 0;
    s_pending_count = 0;
}

QueueHandle_t xQueueCreate(size_t depth, size_t item_size)
{
    fake_ble.queue_creates++;
    if (depth > FQ_MAX || item_size > 8u) return NULL;
    memset(&s_q, 0, sizeof(s_q));
    s_q.depth = depth; s_q.size = item_size;
    return &s_q;
}
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    (void)wait;
    if (q->count == q->depth) return pdFALSE;
    memcpy(q->items[(q->head + q->count) % q->depth], item, q->size);
    q->count++;
    return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    (void)wait;
    if (q->count == 0u) return pdFALSE;
    memcpy(item, q->items[q->head], q->size);
    q->head = (q->head + 1u) % q->depth;
    q->count--;
    return pdTRUE;
}
SemaphoreHandle_t xSemaphoreCreateBinary(void) { fake_ble.sem_creates++; s_sem.count = 0; return &s_sem; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    if (s->count != 0) { fake_ble.sem_double_give++; return pdFALSE; }
    s->count = 1;
    return pdTRUE;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    if (wait != 0u) {
        fake_ble.blocking_takes++;
        if (fake_ble.on_block != NULL) fake_ble.on_block();
        if (fake_ble.force_timeout) return pdFALSE;
    }
    if (s->count == 0) return pdFALSE;
    s->count = 0;
    return pdTRUE;
}

void ble_npl_event_init(struct ble_npl_event *ev, ble_npl_event_fn *fn, void *arg)
{
    ev->fn = fn; ev->arg = arg; ev->queued = false;
}
void ble_npl_eventq_put(struct ble_npl_eventq *q, struct ble_npl_event *ev)
{
    (void)q;
    fake_ble.event_puts++;
    if (ev->queued || s_pending_count == 8) { fake_ble.event_put_while_queued++; return; }
    ev->queued = true;
    s_pending[s_pending_count++] = ev;
}
struct ble_npl_eventq *nimble_port_get_dflt_eventq(void) { return &s_eventq; }
int fake_ble_pending(void) { return s_pending_count; }
int fake_ble_run_host(void)
{
    int n = 0;
    while (s_pending_count > 0) {
        struct ble_npl_event *ev = s_pending[0];
        memmove(&s_pending[0], &s_pending[1], (size_t)(s_pending_count - 1) * sizeof(s_pending[0]));
        s_pending_count--;
        ev->queued = false;
        ev->fn(ev);
        n++;
    }
    return n;
}

esp_err_t nimble_port_init(void) { fake_ble.port_inits++; return fake_ble.port_init_rc; }
esp_err_t nimble_port_deinit(void) { fake_ble.port_deinits++; return fake_ble.port_deinit_rc; }
void nimble_port_run(void) {}
void nimble_port_freertos_init(TaskFunction_t fn) { fake_ble.freertos_inits++; fake_ble.host_task = fn; }
void nimble_port_freertos_deinit(void) {}
void ble_store_config_init(void) { fake_ble.store_inits++; }

int os_mbuf_append(struct os_mbuf *om, const void *data, uint16_t len)
{
    if ((unsigned)om->len + len > om->cap) return BLE_HS_ENOMEM;
    memcpy(&om->data[om->len], data, len);
    om->len = (uint16_t)(om->len + len);
    return 0;
}
struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len)
{
    if (fake_ble.mbuf_alloc_fail) return NULL;
    for (int i = 0; i < 4; ++i) {
        if (!s_mbuf_used[i]) {
            s_mbuf_used[i] = true;
            s_mbufs[i].len = 0; s_mbufs[i].cap = FAKE_MBUF_CAP;
            (void)os_mbuf_append(&s_mbufs[i], buf, len);
            fake_ble.mbufs_live++;
            return &s_mbufs[i];
        }
    }
    return NULL;
}
int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len, uint16_t *out_len)
{
    uint16_t n = om->len < max_len ? om->len : max_len;
    memcpy(flat, om->data, n);
    *out_len = n;
    return om->len > max_len ? BLE_HS_EINVAL : 0;
}

static void mbuf_free(struct os_mbuf *om)
{
    for (int i = 0; i < 4; ++i) {
        if (om == &s_mbufs[i]) {
            if (!s_mbuf_used[i]) { fake_ble.mbuf_double_free++; return; }
            s_mbuf_used[i] = false;
            fake_ble.mbufs_live--;
        }
    }
}

int ble_gatts_count_cfg(const struct ble_gatt_svc_def *defs) { (void)defs; return fake_ble.count_cfg_rc; }
int ble_gatts_add_svcs(const struct ble_gatt_svc_def *svcs)
{
    uint16_t next = 0x0010u;
    fake_ble.add_svcs_calls++;
    if (fake_ble.add_svcs_rc != 0) return fake_ble.add_svcs_rc;
    fake_ble.svcs = svcs;
    for (const struct ble_gatt_svc_def *s = svcs; s->uuid != NULL; ++s) {
        for (const struct ble_gatt_chr_def *c = s->characteristics; c->uuid != NULL; ++c) {
            if (c->val_handle != NULL) *c->val_handle = next;
            next = (uint16_t)(next + 4u);
        }
    }
    return 0;
}
/* Consumes om regardless of outcome, as ble_gatt.h line 889 documents. */
int ble_gatts_notify_custom(uint16_t conn_handle, uint16_t att_handle, struct os_mbuf *om)
{
    fake_ble.notify_calls++;
    fake_ble.notify_conn = conn_handle;
    fake_ble.notify_attr = att_handle;
    fake_ble.notify_len = om->len;
    memcpy(fake_ble.notify_data, om->data, om->len < 16u ? om->len : 16u);
    mbuf_free(om);
    return fake_ble.notify_rc;
}

int ble_gap_adv_set_fields(const struct ble_hs_adv_fields *fields) { (void)fields; fake_ble.set_fields_calls++; return 0; }
int ble_gap_adv_start(uint8_t own_addr_type, const ble_addr_t *direct_addr, int32_t duration_ms,
                      const struct ble_gap_adv_params *params, ble_gap_event_fn *cb, void *cb_arg)
{
    (void)own_addr_type; (void)direct_addr; (void)params; (void)cb_arg;
    fake_ble.adv_start_calls++;
    fake_ble.adv_duration = duration_ms;
    fake_ble.gap_cb = cb;
    if (fake_ble.adv_start_rc == 0) fake_ble.adv_active = 1;
    return fake_ble.adv_start_rc;
}
int ble_gap_adv_stop(void)
{
    fake_ble.adv_stop_calls++;
    if (fake_ble.adv_stop_rc != 0) return fake_ble.adv_stop_rc;
    if (!fake_ble.adv_active) return BLE_HS_EALREADY;
    fake_ble.adv_active = 0;
    return 0;
}
int ble_gap_adv_active(void) { return fake_ble.adv_active; }
int ble_gap_conn_find(uint16_t handle, struct ble_gap_conn_desc *out_desc)
{
    memset(out_desc, 0, sizeof(*out_desc));
    out_desc->conn_handle = handle;
    out_desc->sec_state.encrypted = fake_ble.conn_encrypted ? 1u : 0u;
    return fake_ble.conn_find_rc;
}
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason)
{
    (void)hci_reason;
    fake_ble.terminate_calls++;
    fake_ble.terminate_handle = conn_handle;
    return 0;
}
int ble_gap_unpair_oldest_peer(void) { fake_ble.unpair_calls++; return fake_ble.unpair_rc; }

int ble_hs_util_ensure_addr(int prefer_random) { (void)prefer_random; return fake_ble.ensure_addr_rc; }
int ble_hs_id_infer_auto(int privacy, uint8_t *out_addr_type) { (void)privacy; *out_addr_type = 0u; return fake_ble.infer_rc; }
void ble_svc_gap_init(void) {}
void ble_svc_gatt_init(void) {}
int ble_svc_gap_device_name_set(const char *name)
{
    if (fake_ble.name_set_rc == 0) s_name = name;
    return fake_ble.name_set_rc;
}
const char *ble_svc_gap_device_name(void) { return s_name; }
