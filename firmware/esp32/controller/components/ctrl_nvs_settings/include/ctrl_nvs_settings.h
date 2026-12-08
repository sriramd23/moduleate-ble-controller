/*
 * ctrl_nvs_settings.h - NVS storage for the existing 60-byte settings codec.
 *
 * Scope: dispatch-controller-adapters-2026-10-15.md "NVS storage adapter"; K7
 * "persist only on explicit save; schema-check storage". Explicit init/load/
 * save only. Never erases NVS (no nvs_flash_erase*, nvs_erase_*). Load opens
 * NVS_READONLY; save validates/encodes before opening, then set_blob+commit.
 * DESIGN CHOICE: namespace "ctrl_cfg", key "settings_v1", one blob of exactly
 * CONTROLLER_SETTINGS_ENCODED_SIZE bytes.
 *
 * SDK basis: sdk-reference/components/nvs_flash/include/nvs.h error codes
 * (29-56), nvs_open (140-162: READONLY on a missing namespace gives
 * ESP_ERR_NVS_NOT_FOUND), nvs_set_blob (346), nvs_get_blob (470-501),
 * nvs_commit (577), nvs_close (590); nvs_flash.h nvs_flash_init (78).
 */
#ifndef CTRL_NVS_SETTINGS_H
#define CTRL_NVS_SETTINGS_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "controller_settings.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CTRL_NVS_NAMESPACE "ctrl_cfg"
#define CTRL_NVS_KEY       "settings_v1"

typedef enum {
    CTRL_NVS_OK = 0,
    CTRL_NVS_INVALID_ARGUMENT = 1,
    CTRL_NVS_NOT_INITIALIZED = 2,
    CTRL_NVS_INIT_NEEDS_OPERATOR = 3, /* NO_FREE_PAGES / NEW_VERSION_FOUND:
                                         erase is an operator decision     */
    CTRL_NVS_NOT_FOUND = 4,           /* namespace or key absent           */
    CTRL_NVS_CORRUPT = 5,             /* wrong type/length or codec reject */
    CTRL_NVS_INVALID_VERSION = 6,     /* codec UNSUPPORTED_VERSION         */
    CTRL_NVS_REJECTED_SETTINGS = 7,   /* save: invalid input, not written  */
    CTRL_NVS_STORAGE_ERROR = 8,       /* other SDK failure                 */
    CTRL_NVS_COMMIT_FAILED = 9        /* set_blob OK, nvs_commit failed    */
} ctrl_nvs_status;

typedef struct {
    esp_err_t sdk_err;                /* failing SDK result, else ESP_OK   */
    controller_settings_status codec; /* codec result when decoded/encoded */
    size_t stored_length;             /* blob length seen by load, else 0  */
} ctrl_nvs_detail;

/* Zero-filled memory is the uninitialized state. */
typedef struct {
    uint32_t state;
} ctrl_nvs_settings_store;

/* Calls nvs_flash_init() once. Never erases on failure. */
ctrl_nvs_status ctrl_nvs_settings_init(ctrl_nvs_settings_store *store, ctrl_nvs_detail *detail);

/* Any non-OK status zero-fills *settings (invalid; caller enters
 * CALIBRATION_REQUIRED, no default substitution). */
ctrl_nvs_status ctrl_nvs_settings_load(const ctrl_nvs_settings_store *store,
                                       controller_settings *settings, ctrl_nvs_detail *detail);

/* Explicit save only; never call per sample. Invalid settings never reach
 * storage. After COMMIT_FAILED the stored value is not claimed either way;
 * reload to observe it. */
ctrl_nvs_status ctrl_nvs_settings_save(const ctrl_nvs_settings_store *store,
                                       const controller_settings *settings,
                                       ctrl_nvs_detail *detail);

#ifdef __cplusplus
}
#endif

#endif /* CTRL_NVS_SETTINGS_H */
