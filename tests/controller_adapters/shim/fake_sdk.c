/* FAKE SDK behaviour for native tests. Not ESP-IDF behaviour evidence. */
#include <string.h>
#include "driver/gpio.h"
#include "nvs_flash.h"

uint64_t fake_gpio_valid_mask;
fake_gpio_call fake_gpio_log[FAKE_GPIO_LOG_MAX];
int fake_gpio_log_count;
int fake_gpio_fail_config_call;
int fake_gpio_fail_reset_gpio;
int fake_gpio_levels[64];
static int config_calls;

void fake_gpio_reset(void)
{
    /* Synthetic test mask: 0..48 minus 22..25 (not an ESP32-S3 fact). */
    fake_gpio_valid_mask = ((1ULL << 49) - 1u) & ~(0xFULL << 22);
    memset(fake_gpio_log, 0, sizeof(fake_gpio_log));
    memset(fake_gpio_levels, 0, sizeof(fake_gpio_levels));
    fake_gpio_log_count = 0;
    fake_gpio_fail_config_call = -1;
    fake_gpio_fail_reset_gpio = -1;
    config_calls = 0;
}

static void log_call(int kind, int gpio, const gpio_config_t *cfg)
{
    if (fake_gpio_log_count < FAKE_GPIO_LOG_MAX) {
        fake_gpio_log[fake_gpio_log_count].kind = kind;
        fake_gpio_log[fake_gpio_log_count].gpio = gpio;
        if (cfg != NULL) {
            fake_gpio_log[fake_gpio_log_count].cfg = *cfg;
        }
        fake_gpio_log_count++;
    }
}

esp_err_t gpio_config(const gpio_config_t *cfg)
{
    int gpio = -1;
    for (int i = 0; i < 64; ++i) {
        if (cfg->pin_bit_mask == (1ULL << i)) {
            gpio = i;
        }
    }
    log_call(1, gpio, cfg);
    return (config_calls++ == fake_gpio_fail_config_call) ? ESP_ERR_INVALID_ARG : ESP_OK;
}

esp_err_t gpio_reset_pin(gpio_num_t gpio)
{
    log_call(2, gpio, NULL);
    return gpio == fake_gpio_fail_reset_gpio ? ESP_ERR_INVALID_ARG : ESP_OK;
}

int gpio_get_level(gpio_num_t gpio)
{
    log_call(3, gpio, NULL);
    return fake_gpio_levels[gpio];
}

fake_nvs_state fake_nvs;
static uint8_t pending[128];
static size_t pending_len;
static bool pending_set;

void fake_nvs_reset(void)
{
    memset(&fake_nvs, 0, sizeof(fake_nvs));
    fake_nvs.key_is_blob = true;
    pending_set = false;
}

esp_err_t nvs_flash_init(void) { fake_nvs.init_calls++; return fake_nvs.init_rc; }
esp_err_t nvs_flash_erase(void) { fake_nvs.erase_calls++; return ESP_OK; }

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    (void)ns;
    if (mode == NVS_READONLY) {
        fake_nvs.open_ro++;
    } else {
        fake_nvs.open_rw++;
    }
    if (fake_nvs.open_rc != ESP_OK) {
        return fake_nvs.open_rc;
    }
    if (mode == NVS_READONLY && !fake_nvs.ns_exists) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    fake_nvs.open_handles++;
    pending_set = false;
    *out = 1u;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *length)
{
    (void)h; (void)key;
    if (fake_nvs.get_rc != ESP_OK) {
        return fake_nvs.get_rc;
    }
    if (!fake_nvs.key_exists) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (!fake_nvs.key_is_blob) {
        return ESP_ERR_NVS_TYPE_MISMATCH;
    }
    if (out == NULL) {
        *length = fake_nvs.blob_len;
        return ESP_OK;
    }
    if (*length < fake_nvs.blob_len) {
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out, fake_nvs.blob, fake_nvs.blob_len);
    *length = fake_nvs.blob_len;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t length)
{
    (void)h; (void)key;
    fake_nvs.set_calls++;
    if (fake_nvs.set_rc != ESP_OK) {
        return fake_nvs.set_rc;
    }
    memcpy(pending, value, length);
    pending_len = length;
    pending_set = true;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t h)
{
    (void)h;
    fake_nvs.commit_calls++;
    if (fake_nvs.commit_rc != ESP_OK) {
        return fake_nvs.commit_rc;
    }
    if (pending_set) {
        memcpy(fake_nvs.blob, pending, pending_len);
        fake_nvs.blob_len = pending_len;
        fake_nvs.ns_exists = fake_nvs.key_exists = fake_nvs.key_is_blob = true;
        pending_set = false;
    }
    return ESP_OK;
}

void nvs_close(nvs_handle_t h)
{
    (void)h;
    fake_nvs.close_calls++;
    fake_nvs.open_handles--;
}
