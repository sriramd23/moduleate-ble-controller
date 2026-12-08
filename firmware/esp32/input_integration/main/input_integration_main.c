/*
 * input_integration_main.c - INPUT-INTEGRATION-17OCT (K7/K8).
 *
 * Standalone ESP32-S3 USB-only diagnostic: polls the existing ctrl_gpio_input
 * adapter at a nominal 1 ms (vTaskDelay), feeds input_pipeline (existing
 * controller_button / controller_encoder cores) and prints a summary every
 * 500 ms on the USB Serial/JTAG console. No BLE, Wi-Fi, HID, NVS, ADC, host
 * input or per-edge printing. Summary logging can stretch the sampling
 * interval; the pipeline measures the actual elapsed time and reports any
 * stretch beyond maximum_gap_ms as a gap fault (all inputs must re-arm).
 *
 * Pin map, polarity and pulls: user-supplied reviewed values for this task
 * (DELIVERY.md). Debounce/gap values are explicit trial design settings, not
 * a measured debounce calibration. Encoder transitions_per_step 4 / invert 0
 * is an integration choice derived from a bounded slow human trial; no fast
 * rotation or bounce accuracy is claimed.
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "ctrl_gpio_input.h"
#include "input_pipeline.h"

/* ---- Build guards: SDK, target, console, tick, radio. ---- */
#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "input_integration is pinned to ESP-IDF v5.5.5"
#endif
#if !defined(CONFIG_IDF_TARGET_ESP32S3) || !CONFIG_IDF_TARGET_ESP32S3
#error "input_integration targets ESP32-S3 only"
#endif
#if !defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG) || !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#error "primary console must be USB Serial/JTAG"
#endif
#if !defined(CONFIG_ESP_CONSOLE_SECONDARY_NONE) || !CONFIG_ESP_CONSOLE_SECONDARY_NONE
#error "secondary console must be disabled"
#endif
#if CONFIG_FREERTOS_HZ != 1000
#error "CONFIG_FREERTOS_HZ must be 1000 for the nominal 1 ms poll"
#endif
#if defined(CONFIG_BT_ENABLED) && CONFIG_BT_ENABLED
#error "Bluetooth must not be enabled in input_integration"
#endif
#if defined(CONFIG_ESP_WIFI_ENABLED) && CONFIG_ESP_WIFI_ENABLED
#error "Wi-Fi must not be enabled in input_integration"
#endif

/* The pipeline mask layout must equal the adapter's input indices. */
_Static_assert(INPUT_PIPELINE_BIT_LEFT == CTRL_GPIO_IN_LEFT, "left bit");
_Static_assert(INPUT_PIPELINE_BIT_RIGHT == CTRL_GPIO_IN_RIGHT, "right bit");
_Static_assert(INPUT_PIPELINE_BIT_MIDDLE == CTRL_GPIO_IN_MIDDLE, "middle bit");
_Static_assert(INPUT_PIPELINE_BIT_ENABLE == CTRL_GPIO_IN_ENABLE, "enable bit");
_Static_assert(INPUT_PIPELINE_BIT_ENC_A == CTRL_GPIO_IN_ENC_A, "encoder A bit");
_Static_assert(INPUT_PIPELINE_BIT_ENC_B == CTRL_GPIO_IN_ENC_B, "encoder B bit");

#define POLL_TICKS        pdMS_TO_TICKS(1)
#define SUMMARY_PERIOD_MS 500

static const char *TAG = "input_integration";

/* Reviewed task pin map: ground-closing buttons on GPIO4-7 (active low,
 * internal pull-up); encoder A/B on GPIO8/9 (active high, external 9.94k
 * pull-ups, no internal pull). Only GPIO4-9 are allowed. */
static const ctrl_gpio_input_config gpio_config_reviewed = {
    .pins = {
        [CTRL_GPIO_IN_LEFT] = {4, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_RIGHT] = {5, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_MIDDLE] = {6, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_ENABLE] = {7, CTRL_GPIO_ACTIVE_LOW, CTRL_GPIO_PULL_UP},
        [CTRL_GPIO_IN_ENC_A] = {8, CTRL_GPIO_ACTIVE_HIGH, CTRL_GPIO_PULL_NONE},
        [CTRL_GPIO_IN_ENC_B] = {9, CTRL_GPIO_ACTIVE_HIGH, CTRL_GPIO_PULL_NONE},
    },
    .allowed_mask = 0x3F0u,
};

/* Trial design settings (not calibration); see DELIVERY.md. */
static const input_pipeline_config pipeline_config = {
    .button = {.press_ms = 10u, .release_ms = 10u, .maximum_gap_ms = 20u},
    .encoder = {.transitions_per_step = 4u, .invert = 0u},
};

static ctrl_gpio_input gpio_input; /* zero-filled = unconfigured */
static input_pipeline pipeline;

static void print_summary(const input_pipeline *p, uint8_t electrical_mask, int64_t now_ms)
{
    ESP_LOGI(TAG,
             "t=%" PRId64 " raw=0x%02x active=0x%02x stable=0x%x armed=0x%x enable=%d "
             "press=%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32
             " release=%" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32
             " enc_total=%" PRId32 " enc_invalid=%" PRIu32 " gap=%" PRIu32 " time=%" PRIu32
             " invalid=%" PRIu32 " core=%" PRIu32 " dt=%" PRIu64 " dt_max=%" PRIu64,
             now_ms, electrical_mask, p->raw_mask, p->stable_mask, p->armed_mask,
             p->movement_enable ? 1 : 0, p->press_count[0], p->press_count[1],
             p->press_count[2], p->press_count[3], p->release_count[0], p->release_count[1],
             p->release_count[2], p->release_count[3], p->encoder_total,
             p->encoder_invalid_count, p->gap_fault_count, p->time_fault_count,
             p->input_invalid_count, p->core_error_count, p->last_elapsed_ms,
             p->max_elapsed_ms);
}

void app_main(void)
{
    ctrl_gpio_detail detail;
    ctrl_gpio_status gstatus;
    int64_t last_summary_ms = 0;
    bool have_summary = false;

    if (input_pipeline_init(&pipeline, &pipeline_config) != INPUT_PIPELINE_OK) {
        ESP_LOGE(TAG, "pipeline configuration rejected; not sampling");
        return;
    }
    gstatus = ctrl_gpio_input_configure(&gpio_input, &gpio_config_reviewed, &detail);
    if (gstatus != CTRL_GPIO_OK) {
        ESP_LOGE(TAG, "gpio configure failed status=%d index=%u sdk=%d rollback=%d",
                 (int)gstatus, (unsigned)detail.index, (int)detail.sdk_err,
                 (int)detail.rollback_err);
        return;
    }
    ESP_LOGI(TAG, "sampling GPIO4-9; press/release 10 ms, gap 20 ms, encoder tps 4 inv 0");

    for (;;) {
        ctrl_gpio_sample sample;
        int64_t now_ms;

        (void)ctrl_gpio_input_read(&gpio_input, &sample); /* non-OK => valid false */
        /* Absolute ms since boot; truncation telescopes across samples. */
        const int64_t now_us = esp_timer_get_time();
        /* Preserve a negative clock error: C division would round -1us to 0. */
        now_ms = now_us < 0 ? -1 : now_us / 1000;
        (void)input_pipeline_step(&pipeline, now_ms, sample.valid, sample.active_mask);

        if (!have_summary || now_ms < last_summary_ms ||
            now_ms - last_summary_ms >= SUMMARY_PERIOD_MS) {
            print_summary(&pipeline, sample.raw_mask, now_ms);
            last_summary_ms = now_ms;
            have_summary = true;
        }
        vTaskDelay(POLL_TICKS);
    }
}
