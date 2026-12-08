/*
 * controller_report.h - bounded mouse payload packing (offline stage 3).
 *
 * Scope: docs/dispatch-controller-offline-2026-10-13.md item 3 (T13 "signed
 * HID packing" preparation; K7; controller plan rev 2 sections 3/4).
 *
 * DESIGN PROPOSAL ONLY. This is not a final HID report descriptor, is not
 * claimed to match any SDK example, and carries no host-compatibility claim.
 * A later descriptor must be written, matched byte for byte to this layout
 * (or this layout changed under K8) and verified on the actual host.
 *
 * Layout (6 bytes, little endian):
 *   [0]    buttons: bit0 left, bit1 right, bit2 middle; bits 3..7 zero
 *   [1..2] x  int16, -32767..32767
 *   [3..4] y  int16, -32767..32767
 *   [5]    wheel int8, -127..127
 * -32768 and -128 are rejected (symmetric range design choice; the T13B
 * motion core never produces -32768).
 */
#ifndef CONTROLLER_REPORT_H
#define CONTROLLER_REPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CONTROLLER_REPORT_SIZE          6u
#define CONTROLLER_REPORT_BUTTON_LEFT   0x01u
#define CONTROLLER_REPORT_BUTTON_RIGHT  0x02u
#define CONTROLLER_REPORT_BUTTON_MIDDLE 0x04u
#define CONTROLLER_REPORT_BUTTON_MASK   0x07u
#define CONTROLLER_REPORT_XY_MAX        32767
#define CONTROLLER_REPORT_WHEEL_MAX     127

typedef struct {
    uint8_t buttons;
    int16_t x, y;
    int8_t wheel;
} controller_report;

typedef enum {
    CONTROLLER_REPORT_OK = 0,
    CONTROLLER_REPORT_INVALID_ARGUMENT = 1, /* NULL pointer                 */
    CONTROLLER_REPORT_WRONG_SIZE = 2,       /* capacity/length != 6         */
    CONTROLLER_REPORT_INVALID_BUTTONS = 3,  /* bits outside 0x07            */
    CONTROLLER_REPORT_OUT_OF_RANGE = 4      /* x/y -32768 or wheel -128     */
} controller_report_status;

/* Field-range check without packing. NULL => INVALID_ARGUMENT. */
controller_report_status controller_report_validate(const controller_report *report);

/*
 * Packs into exactly CONTROLLER_REPORT_SIZE bytes; capacity must equal 6.
 * On any error, if buffer is non-NULL and capacity == 6, the buffer is
 * zeroed. A failed pack must never be submitted (zero bytes are not a
 * delivered neutral report).
 */
controller_report_status controller_report_pack(const controller_report *report,
                                                uint8_t *buffer, size_t capacity);

/* Inverse of pack with the same validation; on error *report is zeroed. */
controller_report_status controller_report_unpack(const uint8_t *buffer, size_t length,
                                                  controller_report *report);

#ifdef __cplusplus
}
#endif

#endif /* CONTROLLER_REPORT_H */
