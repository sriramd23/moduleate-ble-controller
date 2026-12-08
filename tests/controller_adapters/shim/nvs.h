/* FAKE SDK SHIM (native tests). Error values copied from nvs.h:29-56. The
 * fake applies set_blob only at commit; real NVS may write earlier. */
#ifndef FAKE_NVS_H
#define FAKE_NVS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define ESP_ERR_NVS_BASE 0x1100
#define ESP_ERR_NVS_NOT_FOUND (ESP_ERR_NVS_BASE + 0x02)
#define ESP_ERR_NVS_TYPE_MISMATCH (ESP_ERR_NVS_BASE + 0x03)
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE (ESP_ERR_NVS_BASE + 0x05)
#define ESP_ERR_NVS_INVALID_LENGTH (ESP_ERR_NVS_BASE + 0x0c)
#define ESP_ERR_NVS_NO_FREE_PAGES (ESP_ERR_NVS_BASE + 0x0d)
#define ESP_ERR_NVS_NEW_VERSION_FOUND (ESP_ERR_NVS_BASE + 0x10)

typedef uint32_t nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;

typedef struct {
    esp_err_t init_rc, open_rc, get_rc, set_rc, commit_rc;
    bool ns_exists, key_exists, key_is_blob;
    uint8_t blob[128];
    size_t blob_len;
    int init_calls, erase_calls, open_ro, open_rw, close_calls, set_calls, commit_calls;
    int open_handles;
} fake_nvs_state;
extern fake_nvs_state fake_nvs;
void fake_nvs_reset(void);

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *length);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t length);
esp_err_t nvs_commit(nvs_handle_t h);
void nvs_close(nvs_handle_t h);
#endif
