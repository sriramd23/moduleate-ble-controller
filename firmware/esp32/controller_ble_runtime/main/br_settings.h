/*
 * br_settings.h - SETTINGS-22OCT boot-only profile persistence (K4/K7/K8).
 *
 * Pure C17: no SDK include, no allocation, no clock read, no logging. Linked
 * by the ESP-IDF app and by tests/controller_settings_runtime.
 *
 * 1. Envelope (DESIGN CHOICE, docs/dispatch-controller-settings-2026-10-22.md
 *    "Scope and decisions"). The existing 60-byte controller_settings frame is
 *    wrapped unchanged (shared codec API untouched) together with the mapping
 *    flags it lacks. Little endian, 73 bytes:
 *      0  magic "BRPE"            4
 *      4  version (1)             u16
 *      6  payload length (61)     u16
 *      8  controller_settings     60  (its own magic/version/CRC are checked)
 *     68  mapping flags           1   bit0 swap_axes, bit1 invert_x,
 *                                     bit2 invert_y; bits 3..7 must be 0
 *     69  CRC-32 of bytes 0..68   u32 (controller_settings_crc32)
 *    No migration or partial interpretation of any other record.
 *
 * 2. Boot gesture (raw GPIO active masks, before any debounce core): the
 *    window lasts BR_BOOT_WINDOW_US from the first sample. Controls must first
 *    be observed all released (held-at-boot never arms). Then MIDDLE+ENABLE
 *    held with LEFT/RIGHT released for >= BR_SAVE_HOLD_US, then all four
 *    released continuously for >= BR_SAVE_RELEASE_US, completing strictly
 *    before the window ends => exactly one SAVE action, which ends the window.
 *    An invalid sample, time going backward or a sample gap > BR_BOOT_MAX_GAP_US
 *    cancels and requires a fresh all-released sample. Any LEFT/RIGHT press
 *    cancels likewise. Pressing MIDDLE and ENABLE one after the other (each
 *    alone) is allowed before the hold starts; the hold begins when both are
 *    observed together. A release bounce (subset of MIDDLE|ENABLE) during the
 *    50 ms release restarts the release timing.
 *
 * 3. Store logic over an injected operations table (SDK binding:
 *    br_settings_nvs.c). There is no erase operation in the table.
 */
#ifndef BR_SETTINGS_H
#define BR_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "controller_settings.h"
#include "input_pipeline.h"
#include "runtime_motion.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------ envelope ------------------------------ */
#define BR_ENV_VERSION        1u
#define BR_ENV_HEADER_SIZE    8u
#define BR_ENV_PAYLOAD_SIZE   (CONTROLLER_SETTINGS_ENCODED_SIZE + 1u) /* 61 */
#define BR_ENV_CRC_SIZE       4u
#define BR_ENV_SIZE           (BR_ENV_HEADER_SIZE + BR_ENV_PAYLOAD_SIZE + BR_ENV_CRC_SIZE)
#define BR_ENV_FLAG_SWAP      0x01u
#define BR_ENV_FLAG_INVERT_X  0x02u
#define BR_ENV_FLAG_INVERT_Y  0x04u
#define BR_ENV_FLAGS_KNOWN    0x07u
_Static_assert(BR_ENV_SIZE == 73u, "envelope size");

/* Complete runtime configuration consumed by the tasks. */
typedef struct {
    rm_profile_t profile;           /* axes + motion + mapping (BLE owner)   */
    input_pipeline_config pipeline; /* button + encoder (digital owner)      */
} br_runtime_config_t;

typedef enum {
    BR_ENV_OK = 0,
    BR_ENV_INVALID_ARGUMENT,
    BR_ENV_BUFFER_TOO_SMALL,
    BR_ENV_TRUNCATED,           /* < header, or < full envelope            */
    BR_ENV_BAD_MAGIC,
    BR_ENV_UNSUPPORTED_VERSION,
    BR_ENV_BAD_LENGTH,          /* payload length field != 61              */
    BR_ENV_TRAILING_BYTES,
    BR_ENV_CRC_MISMATCH,
    BR_ENV_BAD_FLAGS,           /* unknown mapping flag bits               */
    BR_ENV_SETTINGS_REJECTED,   /* inner codec non-OK (see inner status)   */
    BR_ENV_PROFILE_REJECTED     /* not calibrated/mapped, rm_profile_check
                                   or input_pipeline_init rejects          */
} br_env_status_t;

/* Validates that cfg is a complete, reviewed configuration: calibration and
 * mapping flags true, rm_profile_check OK, input_pipeline_init OK. */
bool br_runtime_config_valid(const br_runtime_config_t *cfg);

/* Encodes exactly BR_ENV_SIZE bytes. Any error: *written = 0 and the first
 * min(capacity, BR_ENV_SIZE) bytes are zeroed. *inner (optional) gets the
 * codec status (CONTROLLER_SETTINGS_OK when not reached). */
br_env_status_t br_env_encode(const br_runtime_config_t *cfg, uint8_t *buf, size_t capacity,
                              size_t *written, controller_settings_status *inner);

/* Check order: arguments, TRUNCATED (< 8), BAD_MAGIC, UNSUPPORTED_VERSION,
 * BAD_LENGTH, TRUNCATED (< 73), TRAILING_BYTES, CRC_MISMATCH, BAD_FLAGS,
 * SETTINGS_REJECTED, PROFILE_REJECTED. Any non-OK zero-fills *cfg (both
 * validity flags false). OK sets calibration_valid/mapping_valid true. */
br_env_status_t br_env_decode(const uint8_t *buf, size_t length, br_runtime_config_t *cfg,
                              controller_settings_status *inner);

/* ---------------------------- boot gesture ---------------------------- */
#define BR_BOOT_WINDOW_US    8000000  /* design choice */
#define BR_SAVE_HOLD_US      3000000  /* MIDDLE+ENABLE hold */
#define BR_SAVE_RELEASE_US   50000    /* all four released afterwards */
#define BR_BOOT_MAX_GAP_US   20000    /* larger sampling gap cancels */
#define BR_BOOT_CONTROLS     0x0Fu    /* LEFT RIGHT MIDDLE ENABLE (pipeline bits) */
#define BR_SAVE_MASK         ((1u << INPUT_PIPELINE_BIT_MIDDLE) | (1u << INPUT_PIPELINE_BIT_ENABLE))
#define BR_SAVE_FORBIDDEN    ((1u << INPUT_PIPELINE_BIT_LEFT) | (1u << INPUT_PIPELINE_BIT_RIGHT))

typedef enum {
    BR_G_WAIT_RELEASE = 0, /* initial / after cancel: needs all released  */
    BR_G_IDLE,             /* armed; MIDDLE/ENABLE may be pressed singly  */
    BR_G_HOLDING,          /* MIDDLE+ENABLE together since hold_start_us  */
    BR_G_WAIT_FINAL,       /* hold satisfied; waiting for full release    */
    BR_G_RELEASING,        /* all released since release_start_us         */
    BR_G_FIRED,            /* SAVE returned once; terminal                */
    BR_G_EXPIRED           /* window ended without SAVE; terminal         */
} br_gesture_state_t;

typedef enum {
    BR_BOOT_ACT_NONE = 0, /* keep sampling                               */
    BR_BOOT_ACT_SAVE,     /* gesture completed: save once, window over   */
    BR_BOOT_ACT_DONE      /* window over without save                    */
} br_boot_act_t;

typedef struct {
    br_gesture_state_t state;
    bool started, have_last;
    int64_t window_start_us, last_us;
    int64_t hold_start_us, release_start_us;
    bool last_valid;        /* last sample valid and not time-faulted     */
    uint8_t last_mask;      /* controls of last sample (0 if invalid)     */
    uint32_t samples, cancels, invalid, backward, gaps;
    uint32_t fire_count;    /* 0 or 1                                     */
} br_boot_gesture_t;

void br_boot_gesture_init(br_boot_gesture_t *g);
/* One raw sample. After SAVE or DONE every further call returns DONE and
 * changes nothing. */
br_boot_act_t br_boot_gesture_step(br_boot_gesture_t *g, int64_t now_us, bool valid,
                                   uint8_t active_mask);
/* true only if the last sample was valid, in order, and all four released. */
bool br_boot_gesture_released(const br_boot_gesture_t *g);

/* ------------------------------- store -------------------------------- */
/* DESIGN CHOICE: new namespace/key; ctrl_cfg/settings_v1 and BLE bond
 * namespaces are never opened. */
#define BR_STORE_NAMESPACE "br_profile"
#define BR_STORE_KEY       "profile_env_v1"

/* SDK return codes the logic distinguishes. The binding asserts these equal
 * ESP_OK / ESP_ERR_NVS_* (nvs.h lines 30-41, ESP-IDF v5.5.5 reference). */
#define BR_SDK_OK                0
#define BR_SDK_ERR_NOT_FOUND     0x1102
#define BR_SDK_ERR_TYPE_MISMATCH 0x1103
#define BR_SDK_ERR_INVALID_LEN   0x110c

typedef struct {
    int (*open)(void *ctx, bool read_write, uint32_t *handle);
    int (*get_blob)(void *ctx, uint32_t handle, void *out, size_t *length);
    int (*set_blob)(void *ctx, uint32_t handle, const void *value, size_t length);
    int (*commit)(void *ctx, uint32_t handle);
    void (*close)(void *ctx, uint32_t handle);
    void *ctx;
} br_store_ops_t;

typedef enum {
    BR_STORE_OK = 0,
    BR_STORE_INVALID_ARGUMENT,
    BR_STORE_ABSENT,         /* namespace or key not found               */
    BR_STORE_CORRUPT,        /* wrong type, length or envelope reject    */
    BR_STORE_READ_ERROR,     /* other SDK read/open failure              */
    BR_STORE_REJECTED,       /* save: config invalid; storage not opened */
    BR_STORE_OPEN_FAILED,    /* save: open for write failed              */
    BR_STORE_INDETERMINATE   /* save: set/commit/read-back failed; the
                                stored value is unknown                  */
} br_store_status_t;

typedef enum {
    BR_STAGE_NONE = 0, BR_STAGE_ENCODE, BR_STAGE_OPEN, BR_STAGE_GET, BR_STAGE_LENGTH,
    BR_STAGE_DECODE, BR_STAGE_SET, BR_STAGE_COMMIT, BR_STAGE_READBACK, BR_STAGE_COMPARE
} br_store_stage_t;

typedef struct {
    br_store_stage_t stage;           /* failing stage, NONE on OK          */
    int sdk_rc;                       /* failing SDK code, else 0           */
    size_t stored_length;             /* blob length observed, else 0       */
    br_env_status_t env;              /* envelope result when reached       */
    controller_settings_status inner; /* inner codec result when reached    */
} br_store_detail_t;

/* Read-only load. Any non-OK zero-fills *cfg (invalid; caller enters
 * CALIBRATION_REQUIRED). *detail is always fully written. */
br_store_status_t br_store_load(const br_store_ops_t *ops, br_runtime_config_t *cfg,
                                br_store_detail_t *detail);

/* Explicit save of cfg, then read-back: the stored blob must be byte-equal
 * to the encoded envelope and decode OK. On OK *readback is the decoded
 * stored configuration; on any non-OK it is zero-filled. */
br_store_status_t br_store_save(const br_store_ops_t *ops, const br_runtime_config_t *cfg,
                                br_runtime_config_t *readback, br_store_detail_t *detail);

/* ---------------------------- boot decision --------------------------- */
typedef enum {
    BR_BOOT_RUN = 0,             /* valid stored config, released at end */
    BR_BOOT_CALIBRATION_REQUIRED,/* absent/corrupt storage               */
    BR_BOOT_STORAGE_ERROR,       /* read error: storage state unknown    */
    BR_BOOT_SAVE_REJECTED,       /* measured profile invalid; no write   */
    BR_BOOT_SAVE_FAILED,         /* open failed / indeterminate          */
    BR_BOOT_HELD_AT_END,         /* control held/invalid at window end   */
    /* Set by the app only (never by br_boot_decide): */
    BR_BOOT_NVS_INIT_FAILED,     /* nvs_flash_init non-OK; nothing read  */
    BR_BOOT_GPIO_FAILED,         /* bootstrap GPIO configure failed      */
    BR_BOOT_CLOCK_FAULT          /* boot window could not complete       */
} br_boot_outcome_t;

/* Pure classification. When save_attempted, load_status is ignored (the save
 * read-back is the load). Only BR_BOOT_RUN may start BLE/ADC/runtime. */
br_boot_outcome_t br_boot_decide(bool released_at_end, bool save_attempted,
                                 br_store_status_t save_status, br_store_status_t load_status);

const char *br_boot_outcome_name(br_boot_outcome_t o);
const char *br_store_status_name(br_store_status_t s);

#ifdef __cplusplus
}
#endif

#endif /* BR_SETTINGS_H */
