/*
 * button_probe: raw GPIO level diagnostic for four active-low buttons.
 *
 * Reads GPIO4/5/6/7 as inputs with internal pull-ups and prints sampled
 * levels over the USB-Serial-JTAG console. No debouncing, no click
 * detection: short presses and contact bounce between samples may be missed.
 */

#include <stdint.h>
#include <stdio.h>

#include "esp_err.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "sdkconfig.h"

/* ---- Build guards ---------------------------------------------------- */

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "button_probe requires ESP-IDF v5.5.5"
#endif

#if !defined(CONFIG_IDF_TARGET_ESP32S3)
#error "button_probe requires target esp32s3"
#endif

#if !defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
#error "button_probe requires USB-Serial-JTAG as the primary console"
#endif

#if !defined(CONFIG_ESP_CONSOLE_SECONDARY_NONE)
#error "button_probe requires no secondary console"
#endif

#if defined(CONFIG_BT_ENABLED)
#error "button_probe must be built with Bluetooth disabled"
#endif

#if defined(CONFIG_SPIRAM)
#error "button_probe must be built with SPIRAM/PSRAM disabled"
#endif

#if CONFIG_FREERTOS_HZ != 1000
#error "button_probe requires CONFIG_FREERTOS_HZ=1000"
#endif

/* ---- Pin map and timing ---------------------------------------------- */

#define BTN_GPIO_LEFT   GPIO_NUM_4
#define BTN_GPIO_RIGHT  GPIO_NUM_5
#define BTN_GPIO_MIDDLE GPIO_NUM_6
#define BTN_GPIO_ENABLE GPIO_NUM_7

/* Bit positions in the pressed mask. */
#define BTN_BIT_LEFT   (1u << 0)
#define BTN_BIT_RIGHT  (1u << 1)
#define BTN_BIT_MIDDLE (1u << 2)
#define BTN_BIT_ENABLE (1u << 3)

#define SAMPLE_PERIOD_MS          10u   /* nominal; vTaskDelay, not a hard period */
#define SAMPLES_PER_SUMMARY       10u   /* ~100 ms */
#define SAMPLES_PER_HEARTBEAT     100u  /* ~1 s */
#define MASK_NONE_PRINTED         0xFFFFFFFFu

static const char *TAG = "button_probe";

typedef struct {
    int left;
    int right;
    int middle;
    int enable;
} raw_levels_t;

static void read_levels(raw_levels_t *lv)
{
    lv->left   = gpio_get_level(BTN_GPIO_LEFT);
    lv->right  = gpio_get_level(BTN_GPIO_RIGHT);
    lv->middle = gpio_get_level(BTN_GPIO_MIDDLE);
    lv->enable = gpio_get_level(BTN_GPIO_ENABLE);
}

/* Buttons close to ground: released = 1, pressed = 0. */
static uint32_t pressed_mask(const raw_levels_t *lv)
{
    uint32_t mask = 0;
    if (lv->left == 0)   mask |= BTN_BIT_LEFT;
    if (lv->right == 0)  mask |= BTN_BIT_RIGHT;
    if (lv->middle == 0) mask |= BTN_BIT_MIDDLE;
    if (lv->enable == 0) mask |= BTN_BIT_ENABLE;
    return mask;
}

static void print_report(const char *kind, uint32_t seq, uint32_t mask,
                         const raw_levels_t *lv)
{
    printf("BTN %s seq=%lu pressed_mask=0x%lX "
           "LEFT=%d RIGHT=%d MIDDLE=%d ENABLE=%d "
           "raw: GPIO4=%d GPIO5=%d GPIO6=%d GPIO7=%d\n",
           kind, (unsigned long)seq, (unsigned long)mask,
           (mask & BTN_BIT_LEFT) ? 1 : 0,
           (mask & BTN_BIT_RIGHT) ? 1 : 0,
           (mask & BTN_BIT_MIDDLE) ? 1 : 0,
           (mask & BTN_BIT_ENABLE) ? 1 : 0,
           lv->left, lv->right, lv->middle, lv->enable);
}

void app_main(void)
{
    printf("BUTTON_PROBE_V1\n");
    printf("pins: GPIO4=LEFT GPIO5=RIGHT GPIO6=MIDDLE GPIO7=ENABLE "
           "(input, pull-up, active-low)\n");
    printf("raw sampled levels only; no debounce; short presses/bounce may be missed\n");

    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << BTN_GPIO_LEFT) |
                        (1ULL << BTN_GPIO_RIGHT) |
                        (1ULL << BTN_GPIO_MIDDLE) |
                        (1ULL << BTN_GPIO_ENABLE),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config failed: %s (0x%x)", esp_err_to_name(err), (unsigned)err);
        return;
    }

    const TickType_t delay_ticks = pdMS_TO_TICKS(SAMPLE_PERIOD_MS);

    /* Bounded reporting counters; seq wraps at 2^32 by design. */
    uint32_t summary_count = 0;    /* 0 .. SAMPLES_PER_SUMMARY-1 */
    uint32_t heartbeat_count = 0;  /* 0 .. SAMPLES_PER_HEARTBEAT-1 */
    uint32_t seq = 0;
    uint32_t last_printed = MASK_NONE_PRINTED;
    raw_levels_t lv;

    for (;;) {
        vTaskDelay(delay_ticks);

        read_levels(&lv);
        uint32_t mask = pressed_mask(&lv);

        if (++summary_count >= SAMPLES_PER_SUMMARY) {
            summary_count = 0;
            /* Summary reflects only the current (10th) sample. */
            if (mask != last_printed) {
                print_report("CHANGE", seq++, mask, &lv);
                last_printed = mask;
            }
        }

        if (++heartbeat_count >= SAMPLES_PER_HEARTBEAT) {
            heartbeat_count = 0;
            print_report("HEARTBEAT", seq++, mask, &lv);
            last_printed = mask;
        }
    }
}
