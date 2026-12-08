/*
 * Inert build harness: compiles the controller adapters, then only logs.
 * Never initializes radio, GPIO or NVS and never generates input. There is
 * no pin map; ctrl_gpio_input requires a reviewed caller-supplied one.
 */
#include "esp_idf_version.h"
#include "esp_log.h"
#include "ctrl_gpio_input.h"
#include "ctrl_nvs_settings.h"
#include "ctrl_ble_hid.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "controller harness requires ESP-IDF v5.5.5"
#endif

static const char *TAG = "ctrl_harness";

void app_main(void)
{
    ESP_LOGI(TAG, "controller adapter harness, ESP-IDF %d.%d.%d, built " __DATE__ " " __TIME__,
             ESP_IDF_VERSION_MAJOR, ESP_IDF_VERSION_MINOR, ESP_IDF_VERSION_PATCH);
    ESP_LOGW(TAG, "pin map UNRESOLVED: no GPIO configured");
    ESP_LOGW(TAG, "BLE not initialized, NVS not initialized, no input generated");
}
