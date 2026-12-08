/*
 * T01-ESP-PROBE: minimal ESP32-S3 startup / USB serial/JTAG console probe.
 *
 * Logs a fixed banner, the running ESP-IDF version string reported by
 * esp_get_idf_version(), then one "alive" line per nominal 1000 ms with a
 * uint32 sequence number. It reads no sensor and initializes no Bluetooth,
 * Wi-Fi, HID, ADC, I2C, LED/GPIO, NVS or PSRAM. It never restarts the chip.
 *
 * Output is a liveness indication only. It is not a test result, and the
 * interval is the requested delay, not a measured period.
 *
 * API sources (ESP-IDF tag v5.5.5): examples/get-started/hello_world/main/
 * hello_world_main.c for app_main and FreeRTOS includes (its restart
 * behaviour is deliberately not copied); components/esp_system/Kconfig for
 * the ESP_CONSOLE_USB_SERIAL_JTAG / ESP_CONSOLE_SECONDARY_NONE choices.
 */

#include <inttypes.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "sdkconfig.h"

/* ---- Compile-time guards ------------------------------------------------ */

#if !defined(ESP_IDF_VERSION_MAJOR) || !defined(ESP_IDF_VERSION_MINOR) || \
    !defined(ESP_IDF_VERSION_PATCH)
#error "usb_probe: esp_idf_version.h version macros unavailable"
#endif
#if ESP_IDF_VERSION_MAJOR != 5 || ESP_IDF_VERSION_MINOR != 5 || ESP_IDF_VERSION_PATCH != 5
#error "usb_probe: requires ESP-IDF v5.5.5"
#endif

#if !defined(CONFIG_IDF_TARGET_ESP32S3)
#error "usb_probe: requires target esp32s3"
#endif

#if !defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
#error "usb_probe: primary console must be USB serial/JTAG (CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)"
#endif
#if defined(CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG)
#error "usb_probe: no secondary console is allowed"
#endif

#if defined(CONFIG_BT_ENABLED)
#error "usb_probe: Bluetooth must not be enabled (CONFIG_BT_ENABLED)"
#endif
#if defined(CONFIG_SPIRAM)
#error "usb_probe: PSRAM must not be enabled (CONFIG_SPIRAM)"
#endif
/* Wi-Fi: no config symbol was verified that turns the driver off, so the guard
 * is structural: main/CMakeLists.txt does not require esp_wifi, so esp_wifi.h
 * is not on this component's include path and esp_wifi_init() is never called. */

/* ---- Probe -------------------------------------------------------------- */

/* Design choice: 1000 ms nominal alive interval (relative vTaskDelay, so the
 * actual period is at least this plus logging time and drifts over time). */
#define PROBE_ALIVE_INTERVAL_MS 1000u

static const char *TAG = "usb_probe";

void app_main(void)
{
    uint32_t seq = 0;

    ESP_LOGI(TAG, "ESP32_USB_PROBE_V1 start");
    ESP_LOGI(TAG, "idf_version=%s", esp_get_idf_version());
    ESP_LOGI(TAG, "alive_interval_ms=%u (nominal, vTaskDelay)",
             (unsigned)PROBE_ALIVE_INTERVAL_MS);

    for (;;) {
        ESP_LOGI(TAG, "alive seq=%" PRIu32, seq);
        seq++; /* unsigned wrap after UINT32_MAX is defined behaviour */
        vTaskDelay(pdMS_TO_TICKS(PROBE_ALIVE_INTERVAL_MS));
    }
}
