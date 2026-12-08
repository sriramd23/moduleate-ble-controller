/* br_qtx.c - see br_qtx.h. No allocation, no blocking of its own. */
#include "br_qtx.h"

#include <stdio.h>
#include <string.h>

static void sat_add(uint32_t *v, uint32_t n)
{
    *v = (UINT32_MAX - *v < n) ? UINT32_MAX : *v + n;
}

static void note_loss(br_qtx_t *t, uint32_t *counter, size_t lost, uint32_t ls)
{
    sat_add(counter, 1u);
    sat_add(&t->bytes_lost, lost > UINT32_MAX ? UINT32_MAX : (uint32_t)lost);
    if (ls != 0u) {
        if (t->first_fail_ls == 0u) {
            t->first_fail_ls = ls;
        }
        t->last_fail_ls = ls;
    }
}

void br_qtx_init(br_qtx_t *t, br_qtx_write_fn write, void *ctx)
{
    memset(t, 0, sizeof *t);
    t->write = write;
    t->ctx = ctx;
}

br_qtx_result_t br_qtx_send(br_qtx_t *t, char *buf, size_t cap, size_t len, uint32_t ls)
{
    size_t i;
    int n;

    if (t->write == NULL || buf == NULL || len == 0u || cap == 0u || len > cap - 1u) {
        note_loss(t, &t->frames_rejected, len + 1u, ls);
        return BR_QTX_REJECTED;
    }
    for (i = 0u; i < len; i++) {
        if (buf[i] == '\n' || buf[i] == '\r' || buf[i] == '\0') {
            note_loss(t, &t->frames_rejected, len + 1u, ls);
            return BR_QTX_REJECTED;
        }
    }
    buf[len] = '\n';
    n = t->write(t->ctx, buf, len + 1u);
    buf[len] = '\0';
    if (n > 0 && (size_t)n == len + 1u) {
        sat_add(&t->frames_ok, 1u);
        return BR_QTX_OK;
    }
    if (n > 0 && (size_t)n < len + 1u) {
        note_loss(t, &t->frames_partial, len + 1u - (size_t)n, ls);
        return BR_QTX_PARTIAL;
    }
    /* 0, negative, or an impossible over-report: never counted as sent. */
    note_loss(t, &t->frames_failed, len + 1u, ls);
    return BR_QTX_FAILED;
}

bool br_qtx_failed(const br_qtx_t *t)
{
    return t->frames_failed != 0u || t->frames_partial != 0u || t->frames_rejected != 0u;
}

uint32_t br_qtx_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    unsigned b;
    for (i = 0u; i < len; i++) {
        crc ^= p[i];
        for (b = 0u; b < 8u; b++) {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    }
    return ~crc;
}

int br_qtx_format_status(const br_qtx_t *t, char *buf, size_t cap)
{
    int n, m;
    if (cap < BR_QTX_STATUS_MAX) {
        return -1;
    }
    n = snprintf(buf, cap,
                 "QTX1 ok=%lu fail=%lu part=%lu rej=%lu lost=%lu ff=%lu lf=%lu",
                 (unsigned long)t->frames_ok, (unsigned long)t->frames_failed,
                 (unsigned long)t->frames_partial, (unsigned long)t->frames_rejected,
                 (unsigned long)t->bytes_lost, (unsigned long)t->first_fail_ls,
                 (unsigned long)t->last_fail_ls);
    if (n < 0 || (size_t)n >= cap) {
        return -1;
    }
    m = snprintf(buf + n, cap - (size_t)n, " crc=%08lx",
                 (unsigned long)br_qtx_crc32(buf, (size_t)n));
    if (m < 0 || (size_t)m >= cap - (size_t)n) {
        return -1;
    }
    return n + m;
}
