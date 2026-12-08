/*
 * br_settings_nvs.c - ESP-IDF v5.5.5 binding of br_store_ops_t (SETTINGS-22OCT).
 *
 * SDK basis: sdk-reference/components/nvs_flash/include/nvs.h error codes
 * (30-41), nvs_open (162; READONLY on a missing namespace gives NOT_FOUND),
 * nvs_set_blob (346), nvs_get_blob (501; insufficient length gives
 * INVALID_LENGTH), nvs_commit (577), nvs_close (590). Only the namespace
 * BR_STORE_NAMESPACE and key BR_STORE_KEY are used. This file intentionally
 * contains no destructive NVS call; nvs_flash_init is called by app_main.
 * Called only from app_main during the boot phase (before any task exists).
 */
#include "br_settings_nvs.h"

#include "esp_err.h"
#include "nvs.h"

_Static_assert(BR_SDK_OK == ESP_OK, "ok code");
_Static_assert(BR_SDK_ERR_NOT_FOUND == ESP_ERR_NVS_NOT_FOUND, "not found code");
_Static_assert(BR_SDK_ERR_TYPE_MISMATCH == ESP_ERR_NVS_TYPE_MISMATCH, "type code");
_Static_assert(BR_SDK_ERR_INVALID_LEN == ESP_ERR_NVS_INVALID_LENGTH, "length code");
_Static_assert(sizeof(nvs_handle_t) == sizeof(uint32_t), "handle width");
_Static_assert(sizeof BR_STORE_NAMESPACE <= 16u && sizeof BR_STORE_KEY <= 16u,
               "NVS names are at most 15 characters");

static int nvs_ops_open(void *ctx, bool read_write, uint32_t *handle)
{
    nvs_handle_t h = 0u;
    esp_err_t rc;
    (void)ctx;
    rc = nvs_open(BR_STORE_NAMESPACE, read_write ? NVS_READWRITE : NVS_READONLY, &h);
    *handle = (uint32_t)h;
    return (int)rc;
}

static int nvs_ops_get(void *ctx, uint32_t handle, void *out, size_t *length)
{
    (void)ctx;
    return (int)nvs_get_blob((nvs_handle_t)handle, BR_STORE_KEY, out, length);
}

static int nvs_ops_set(void *ctx, uint32_t handle, const void *value, size_t length)
{
    (void)ctx;
    return (int)nvs_set_blob((nvs_handle_t)handle, BR_STORE_KEY, value, length);
}

static int nvs_ops_commit(void *ctx, uint32_t handle)
{
    (void)ctx;
    return (int)nvs_commit((nvs_handle_t)handle);
}

static void nvs_ops_close(void *ctx, uint32_t handle)
{
    (void)ctx;
    nvs_close((nvs_handle_t)handle);
}

const br_store_ops_t br_settings_nvs_ops = {
    .open = nvs_ops_open,
    .get_blob = nvs_ops_get,
    .set_blob = nvs_ops_set,
    .commit = nvs_ops_commit,
    .close = nvs_ops_close,
    .ctx = NULL,
};
