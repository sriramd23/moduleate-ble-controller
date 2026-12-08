/* br_qual.c - see br_qual.h. Pure C17; formatting runs in logger context only. */
#include "br_qual.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void br_qprod_init(br_qprod_t *p)
{
    memset(p, 0, sizeof(*p));
    p->next_ps = 1u;
}

void br_qprod_note_drop(br_qprod_t *p)
{
    if (p->drops != UINT32_MAX) {
        p->drops++;
    }
}

bool br_qprod_seal(br_qprod_t *p, br_qrec_t *r, uint8_t producer)
{
    if (p->exhausted) {
        br_qprod_note_drop(p);
        return false;
    }
    r->producer = producer;
    r->ps = p->next_ps;
    if (p->next_ps == UINT32_MAX) {
        p->exhausted = true; /* no wrap: a reused ps could hide loss */
        p->next_ps = 0u;
    } else {
        p->next_ps++;
    }
    return true;
}

void br_qprod_loss(const br_qprod_t *p, br_qloss_t *out)
{
    out->last_ps = p->exhausted ? UINT32_MAX : p->next_ps - 1u;
    out->drops = p->drops;
    out->exhausted = p->exhausted;
}

uint32_t br_qual_crc32(const char *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    unsigned b;
    for (i = 0u; i < len; i++) {
        crc ^= (uint8_t)data[i];
        for (b = 0u; b < 8u; b++) {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

typedef struct {
    char *buf;
    size_t cap, len;
    bool err;
} qline_t;

static void app(qline_t *q, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (q->err) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(q->buf + q->len, q->cap - q->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= q->cap - q->len) {
        q->err = true;
        return;
    }
    q->len += (size_t)n;
}

static bool open_line(qline_t *q, char *buf, size_t cap, uint32_t lseq, const char *kind)
{
    q->buf = buf;
    q->cap = cap;
    q->len = 0u;
    q->err = (buf == NULL || cap == 0u);
    app(q, "QT1 ls=%" PRIu32 " k=%s", lseq, kind);
    return !q->err;
}

static int close_line(qline_t *q)
{
    uint32_t crc;
    if (q->err) {
        return -1;
    }
    crc = br_qual_crc32(q->buf, q->len);
    app(q, " *%08" PRIX32, crc);
    return q->err ? -1 : (int)q->len;
}

static void app_edges(qline_t *q, const br_qrec_t *r)
{
    unsigned i, n = r->u.batch.count;
    if (n == 0u || n > BR_BATCH_EDGES_MAX) {
        app(q, " e=-");
        return;
    }
    for (i = 0u; i < n; i++) {
        const br_edge_t *e = &r->u.batch.edges[i];
        app(q, "%s%u:%u:%d", i == 0u ? " e=" : ",", (unsigned)e->kind, (unsigned)e->index,
            (int)e->value);
    }
}

int br_qual_format_rec(char *buf, size_t cap, uint32_t lseq, const br_qrec_t *r)
{
    static const char *const kinds[] = {"?", "RAW", "BATCH", "CONS", "OWN", "TX"};
    qline_t q;
    unsigned i;

    if (r == NULL || r->kind < BR_QK_RAW || r->kind > BR_QK_TX ||
        (r->producer != BR_QP_DIGITAL && r->producer != BR_QP_BLE)) {
        return -1;
    }
    if (!open_line(&q, buf, cap, lseq, kinds[r->kind])) {
        return -1;
    }
    app(&q, " p=%c ps=%" PRIu32, r->producer == BR_QP_DIGITAL ? 'D' : 'B', r->ps);
    switch (r->kind) {
    case BR_QK_RAW:
        app(&q, " t=%" PRId64 " m=%u v=%d ep=%" PRIu32, r->t_us, (unsigned)r->u.raw.mask,
            r->u.raw.valid ? 1 : 0, r->u.raw.epoch);
        break;
    case BR_QK_BATCH:
        app(&q, " t=%" PRId64 " bs=%" PRIu32 " ep=%" PRIu32 " fl=%u n=%u", r->t_us,
            r->u.batch.seq, r->u.batch.epoch, (unsigned)r->u.batch.flags,
            (unsigned)r->u.batch.count);
        app_edges(&q, r);
        app(&q, " q=%d", r->u.batch.queued ? 1 : 0);
        break;
    case BR_QK_CONS:
        app(&q, " t=%" PRId64 " it=%" PRIu32 " n=%" PRIu32 " f=%" PRIu32 " l=%" PRIu32
                " ep=%" PRIu32 " ph=%u",
            r->t_us, r->u.cons.it, r->u.cons.n, r->u.cons.first, r->u.cons.last,
            r->u.cons.epoch, (unsigned)r->u.cons.phase);
        break;
    case BR_QK_OWN:
        app(&q, " t=%" PRId64 " it=%" PRIu32 " rdy=%d gen=%" PRIu32 " ph=%u ep=%" PRIu32
                " lat=%d flt=%u ftot=%" PRIu32,
            r->t_us, r->u.own.it, r->u.own.ready ? 1 : 0, r->u.own.generation,
            (unsigned)r->u.own.phase, r->u.own.epoch, r->u.own.latched ? 1 : 0,
            (unsigned)r->u.own.last_fault, r->u.own.fault_total);
        break;
    default: /* BR_QK_TX */
        app(&q, " t0=%" PRId64 " t1=%" PRId64 " it=%" PRIu32 " gen=%" PRIu32 " ep=%" PRIu32
                " ph=%u st=%" PRId32 " rc=%" PRId32 " r=",
            r->t_us, r->u.tx.t_after_us, r->u.tx.it, r->u.tx.generation, r->u.tx.epoch,
            (unsigned)r->u.tx.phase, r->u.tx.status, r->u.tx.sdk_rc);
        for (i = 0u; i < CONTROLLER_REPORT_SIZE; i++) {
            app(&q, "%02X", (unsigned)r->u.tx.report[i]);
        }
        break;
    }
    return close_line(&q);
}

int br_qual_format_boot(char *buf, size_t cap, uint32_t lseq, const br_qboot_t *b)
{
    qline_t q;
    if (b == NULL || !open_line(&q, buf, cap, lseq, "BOOT")) {
        return -1;
    }
    app(&q, " schema=%u src=%s t=%" PRId64 " qcap=%u dmax=%u dms=%u cntw=%u", BR_QUAL_SCHEMA,
        BR_QUAL_SOURCE_ID, b->t_us, BR_QUAL_QUEUE_CAPACITY, BR_QUAL_DRAIN_MAX,
        BR_QUAL_DRAIN_MS, BR_QUAL_COUNTER_WAKES);
    app(&q, " press_ms=%" PRIu32 " release_ms=%" PRIu32 " gap_ms=%" PRIu32 " tps=%" PRIu32
            " inv=%" PRIu32 " ph_active=%" PRIu32 " tx_ok=%" PRIu32 " e_btn=%" PRIu32
            " e_enc=%" PRIu32,
        b->press_ms, b->release_ms, b->gap_ms, b->tps, b->invert, b->phase_active,
        b->tx_ok_code, b->edge_button, b->edge_encoder);
    return close_line(&q);
}

int br_qual_format_cnt(char *buf, size_t cap, uint32_t lseq, const br_qcnt_t *c)
{
    qline_t q;
    if (c == NULL || !open_line(&q, buf, cap, lseq, "CNT")) {
        return -1;
    }
    /* Absent inputs print "-" (unknown), never 0. */
    app(&q, " t=%" PRId64 " qhw=%" PRIu32, c->t_us, c->queue_hw);
    if (c->dig_present) {
        app(&q, " dd=%" PRIu32 " dps=%" PRIu32 " dx=%d", c->dig.drops, c->dig.last_ps,
            c->dig.exhausted ? 1 : 0);
    } else {
        app(&q, " dd=- dps=- dx=-");
    }
    if (c->ble_present) {
        app(&q, " bd=%" PRIu32 " bps=%" PRIu32 " bx=%d", c->ble.drops, c->ble.last_ps,
            c->ble.exhausted ? 1 : 0);
    } else {
        app(&q, " bd=- bps=- bx=-");
    }
    if (c->digital_present) {
        app(&q, " bdrop=%" PRIu32, c->batch_dropped);
    } else {
        app(&q, " bdrop=-");
    }
    if (c->status_present) {
        app(&q, " txok=%" PRIu32 " txfail=%" PRIu32, c->tx_ok, c->tx_fail);
    } else {
        app(&q, " txok=- txfail=-");
    }
    if (c->axis_present) {
        app(&q, " ast=%u ap=%" PRIu32 " ask=%" PRIu32 " aage=%" PRId64 " ahb=%" PRId64,
            (unsigned)c->axis_owner_state, c->adc_pairs, c->adc_skipped, c->adc_age_us,
            c->adc_hb_age_us);
    } else {
        app(&q, " ast=- ap=- ask=- aage=- ahb=-");
    }
    return close_line(&q);
}

int br_qual_format_err(char *buf, size_t cap, uint32_t lseq, uint32_t kind, uint32_t ps)
{
    qline_t q;
    if (!open_line(&q, buf, cap, lseq, "ERR")) {
        return -1;
    }
    app(&q, " what=format kind=%" PRIu32 " ps=%" PRIu32, kind, ps);
    return close_line(&q);
}
