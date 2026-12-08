/*
 * br_qtx.h - T15 checked diagnostic line transport (logger context only).
 *
 * Pure C (no FreeRTOS/ESP-IDF includes) so the host test can drive it with an
 * injected writer. The firmware binds the writer to one bounded
 * usb_serial_jtag_write_bytes call per frame (ESP-IDF v5.5.5,
 * components/esp_driver_usb_serial_jtag/src/usb_serial_jtag.c): that function
 * returns 0 (mutex/ring-buffer timeout or invalid argument) or the full size
 * after one xRingbufferSend of the whole frame. Any other return is treated as
 * failure; nothing is ever reported as sent unless the writer returned exactly
 * the frame length.
 *
 * A failed, partial or rejected frame is counted (saturating) and is sticky:
 * br_qtx_failed() stays true for the rest of the boot even if later frames
 * succeed. QT1 frames carry their lseq, so a lost QT1 frame is also a visible
 * lseq gap on the host. Counters are published in QTX1 status frames that the
 * host analyzer requires (see tools/controller_qualification/cq_session.py).
 */
#ifndef BR_QTX_H
#define BR_QTX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Returns bytes accepted (0..len) or negative on error. Must not block longer
 * than its own bound (the firmware binding passes a fixed tick timeout). */
typedef int (*br_qtx_write_fn)(void *ctx, const void *buf, size_t len);

typedef enum {
    BR_QTX_OK = 0,
    BR_QTX_REJECTED, /* invalid frame: empty, too long, embedded CR/LF/NUL; not written */
    BR_QTX_FAILED,   /* writer returned 0, negative or more than requested     */
    BR_QTX_PARTIAL,  /* writer returned 0 < n < length: truncated frame may be on the wire */
} br_qtx_result_t;

typedef struct {
    br_qtx_write_fn write;
    void *ctx;
    uint32_t frames_ok;
    uint32_t frames_failed;   /* BR_QTX_FAILED                          */
    uint32_t frames_partial;  /* BR_QTX_PARTIAL                         */
    uint32_t frames_rejected; /* BR_QTX_REJECTED                        */
    uint32_t bytes_lost;      /* bytes of failed/partial/rejected frames */
    uint32_t first_fail_ls;   /* lseq of first lost QT1 frame, 0 = none/non-QT1 */
    uint32_t last_fail_ls;
} br_qtx_t;

/* Status frame payload upper bound (without the newline). */
#define BR_QTX_STATUS_MAX 160u

void br_qtx_init(br_qtx_t *t, br_qtx_write_fn write, void *ctx);

/* Sends buf[0..len) plus one '\n' (written at buf[len], so len + 1 <= cap) as
 * ONE writer call. ls is the frame's QT1 lseq (0 for non-QT1 frames) and is
 * used only for failure bookkeeping. */
br_qtx_result_t br_qtx_send(br_qtx_t *t, char *buf, size_t cap, size_t len, uint32_t ls);

/* Sticky: true once any frame was failed, partial or rejected. */
bool br_qtx_failed(const br_qtx_t *t);

/* Formats "QTX1 ok=.. fail=.. part=.. rej=.. lost=.. ff=.. lf=.. crc=XXXXXXXX"
 * (CRC-32/ISO-HDLC, as zlib.crc32, over the text before " crc="). Returns the
 * length (no newline) or -1 if cap is too small. */
int br_qtx_format_status(const br_qtx_t *t, char *buf, size_t cap);

uint32_t br_qtx_crc32(const void *data, size_t len);

#endif
