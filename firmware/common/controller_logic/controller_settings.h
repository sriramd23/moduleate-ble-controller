/*
 * controller_settings.h - versioned binary settings codec (offline stage 2).
 *
 * Scope: docs/dispatch-controller-offline-2026-10-13.md item 2 (T13 subset;
 * K7 "persist only on explicit save; schema-check storage"; K8). Pure C17:
 * encode/decode only. No storage backend, flash write, allocation or default
 * settings. Wire layout is a DESIGN CHOICE documented in README.md
 * ("Settings"); fields are serialized one by one, never by struct memcpy.
 *
 * Decode failure writes an all-zero (deliberately invalid) settings object
 * and returns an error. The caller must then enter CALIBRATION_REQUIRED; it
 * must not substitute zero or built-in calibration.
 */
#ifndef CONTROLLER_SETTINGS_H
#define CONTROLLER_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "controller_axes.h"
#include "controller_button.h"
#include "controller_encoder.h"
#include "controller_motion.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CONTROLLER_SETTINGS_VERSION        1u
#define CONTROLLER_SETTINGS_HEADER_SIZE    8u
#define CONTROLLER_SETTINGS_PAYLOAD_SIZE   48u
#define CONTROLLER_SETTINGS_CHECKSUM_SIZE  4u
#define CONTROLLER_SETTINGS_ENCODED_SIZE   60u /* 8 + 48 + 4 */

/* One button timing applies to all four logical inputs (design choice). */
typedef struct {
    controller_axes_config axes;
    controller_motion_config motion;
    controller_button_config button;
    controller_encoder_config encoder;
} controller_settings;

typedef enum {
    CONTROLLER_SETTINGS_OK = 0,
    CONTROLLER_SETTINGS_INVALID_ARGUMENT = 1, /* NULL pointer (buffers and
                                                 settings must not overlap;
                                                 overlap is undefined)        */
    CONTROLLER_SETTINGS_BUFFER_TOO_SMALL = 2, /* encode capacity < 60          */
    CONTROLLER_SETTINGS_TRUNCATED = 3,        /* fewer bytes than header/frame */
    CONTROLLER_SETTINGS_BAD_MAGIC = 4,
    CONTROLLER_SETTINGS_UNSUPPORTED_VERSION = 5,
    CONTROLLER_SETTINGS_BAD_LENGTH = 6,       /* payload length field != 48    */
    CONTROLLER_SETTINGS_TRAILING_BYTES = 7,   /* more bytes than the frame     */
    CONTROLLER_SETTINGS_CHECKSUM_MISMATCH = 8,
    CONTROLLER_SETTINGS_INVALID_SETTINGS = 9  /* a module rejects its config   */
} controller_settings_status;

/* Validates every section with its owning module's own rules. NULL => false. */
bool controller_settings_valid(const controller_settings *settings);

/*
 * CRC-32 (reflected polynomial 0xEDB88320, init 0xFFFFFFFF, final XOR
 * 0xFFFFFFFF; check value of "123456789" is 0xCBF43926). Bitwise, no table.
 * data may be NULL only when length is 0.
 */
uint32_t controller_settings_crc32(const uint8_t *data, size_t length);

/*
 * Encodes valid settings into exactly 60 bytes. On success *written = 60.
 * On any error *written = 0 (if non-NULL) and, when buffer is non-NULL, the
 * first min(capacity, 60) bytes are zeroed so no partial frame remains.
 */
controller_settings_status controller_settings_encode(
    const controller_settings *settings, uint8_t *buffer, size_t capacity, size_t *written);

/*
 * Decodes exactly one frame of `length` bytes. Check order: arguments,
 * TRUNCATED (< 8), BAD_MAGIC, UNSUPPORTED_VERSION, BAD_LENGTH, TRUNCATED
 * (< 60), TRAILING_BYTES (> 60), CHECKSUM_MISMATCH, INVALID_SETTINGS.
 * Any non-OK status zero-fills *settings (when non-NULL): callers enter
 * calibration-required; there is no default fallback.
 */
controller_settings_status controller_settings_decode(
    const uint8_t *buffer, size_t length, controller_settings *settings);

#ifdef __cplusplus
}
#endif

#endif /* CONTROLLER_SETTINGS_H */
