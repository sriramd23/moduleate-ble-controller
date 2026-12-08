/* ctrl_nvs_settings.c - see ctrl_nvs_settings.h. */
#include "ctrl_nvs_settings.h"

#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"

#define STORE_READY 0x4E565331u /* "NVS1" */

static void detail_reset(ctrl_nvs_detail *detail)
{
    if (detail != NULL) {
        detail->sdk_err = ESP_OK;
        detail->codec = CONTROLLER_SETTINGS_OK;
        detail->stored_length = 0u;
    }
}

static void set_sdk(ctrl_nvs_detail *detail, esp_err_t err)
{
    if (detail != NULL) {
        detail->sdk_err = err;
    }
}

ctrl_nvs_status ctrl_nvs_settings_init(ctrl_nvs_settings_store *store, ctrl_nvs_detail *detail)
{
    esp_err_t err;

    detail_reset(detail);
    if (store == NULL) {
        return CTRL_NVS_INVALID_ARGUMENT;
    }
    if (store->state == STORE_READY) {
        return CTRL_NVS_OK;
    }
    err = nvs_flash_init();
    if (err != ESP_OK) {
        set_sdk(detail, err);
        store->state = 0u;
        if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            return CTRL_NVS_INIT_NEEDS_OPERATOR;
        }
        return CTRL_NVS_STORAGE_ERROR;
    }
    store->state = STORE_READY;
    return CTRL_NVS_OK;
}

static ctrl_nvs_status read_blob(nvs_handle_t handle, uint8_t *buffer, ctrl_nvs_detail *detail)
{
    size_t length = 0u;
    esp_err_t err = nvs_get_blob(handle, CTRL_NVS_KEY, NULL, &length);

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        set_sdk(detail, err);
        return CTRL_NVS_NOT_FOUND;
    }
    if (err == ESP_ERR_NVS_TYPE_MISMATCH) {
        set_sdk(detail, err);
        return CTRL_NVS_CORRUPT;
    }
    if (err != ESP_OK) {
        set_sdk(detail, err);
        return CTRL_NVS_STORAGE_ERROR;
    }
    if (detail != NULL) {
        detail->stored_length = length;
    }
    if (length != CONTROLLER_SETTINGS_ENCODED_SIZE) {
        return CTRL_NVS_CORRUPT;
    }
    err = nvs_get_blob(handle, CTRL_NVS_KEY, buffer, &length);
    if (err != ESP_OK) {
        set_sdk(detail, err);
        return CTRL_NVS_STORAGE_ERROR;
    }
    if (length != CONTROLLER_SETTINGS_ENCODED_SIZE) {
        if (detail != NULL) {
            detail->stored_length = length;
        }
        return CTRL_NVS_CORRUPT;
    }
    return CTRL_NVS_OK;
}

ctrl_nvs_status ctrl_nvs_settings_load(const ctrl_nvs_settings_store *store,
                                       controller_settings *settings, ctrl_nvs_detail *detail)
{
    uint8_t buffer[CONTROLLER_SETTINGS_ENCODED_SIZE];
    nvs_handle_t handle;
    ctrl_nvs_status status;
    controller_settings_status codec;
    esp_err_t err;

    detail_reset(detail);
    if (settings == NULL) {
        return CTRL_NVS_INVALID_ARGUMENT;
    }
    memset(settings, 0, sizeof(*settings));
    if (store == NULL) {
        return CTRL_NVS_INVALID_ARGUMENT;
    }
    if (store->state != STORE_READY) {
        return CTRL_NVS_NOT_INITIALIZED;
    }
    err = nvs_open(CTRL_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        set_sdk(detail, err);
        return CTRL_NVS_NOT_FOUND;
    }
    if (err != ESP_OK) {
        set_sdk(detail, err);
        return CTRL_NVS_STORAGE_ERROR;
    }
    status = read_blob(handle, buffer, detail);
    nvs_close(handle);
    if (status != CTRL_NVS_OK) {
        return status;
    }
    codec = controller_settings_decode(buffer, sizeof(buffer), settings); /* zero-fills on error */
    if (detail != NULL) {
        detail->codec = codec;
    }
    if (codec == CONTROLLER_SETTINGS_OK) {
        return CTRL_NVS_OK;
    }
    if (codec == CONTROLLER_SETTINGS_UNSUPPORTED_VERSION) {
        return CTRL_NVS_INVALID_VERSION;
    }
    return CTRL_NVS_CORRUPT;
}

ctrl_nvs_status ctrl_nvs_settings_save(const ctrl_nvs_settings_store *store,
                                       const controller_settings *settings,
                                       ctrl_nvs_detail *detail)
{
    uint8_t buffer[CONTROLLER_SETTINGS_ENCODED_SIZE];
    size_t written = 0u;
    nvs_handle_t handle;
    controller_settings_status codec;
    esp_err_t err;

    detail_reset(detail);
    if (store == NULL || settings == NULL) {
        return CTRL_NVS_INVALID_ARGUMENT;
    }
    if (store->state != STORE_READY) {
        return CTRL_NVS_NOT_INITIALIZED;
    }
    /* Validate before any storage access: rejected input leaves the old record. */
    codec = controller_settings_encode(settings, buffer, sizeof(buffer), &written);
    if (detail != NULL) {
        detail->codec = codec;
    }
    if (codec != CONTROLLER_SETTINGS_OK || written != CONTROLLER_SETTINGS_ENCODED_SIZE) {
        return CTRL_NVS_REJECTED_SETTINGS;
    }
    err = nvs_open(CTRL_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        set_sdk(detail, err);
        return CTRL_NVS_STORAGE_ERROR;
    }
    err = nvs_set_blob(handle, CTRL_NVS_KEY, buffer, sizeof(buffer));
    if (err != ESP_OK) {
        nvs_close(handle);
        set_sdk(detail, err);
        return CTRL_NVS_STORAGE_ERROR;
    }
    err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) {
        set_sdk(detail, err);
        return CTRL_NVS_COMMIT_FAILED;
    }
    return CTRL_NVS_OK;
}
