/*
 * Minimal polled quadrature encoder diagnostic for ESP32-S3 / ESP-IDF v5.5.5.
 *
 * GPIO8 = CLK/A, GPIO9 = DT/B. Both pins are inputs with internal pulls and
 * interrupts disabled; the reviewed wiring provides external ~9.94k pullups
 * to 3V3.
 *
 * Limitations: A and B are read with two sequential gpio_get_level() calls,
 * not simultaneously, and sampling happens once per nominal FreeRTOS tick.
 * Edges shorter than the sample interval can be missed or seen as invalid
 * two-bit jumps. The reported balance is a signed sum of observed
 * transitions, not detents and not a rotation direction.
 */

#include <stdint.h>
#include <inttypes.h>

#include "sdkconfig.h"
#include "esp_idf_version.h"
#include "esp_err.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if !CONFIG_IDF_TARGET_ESP32S3
#error "This diagnostic targets ESP32-S3 only"
#endif

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "This diagnostic is pinned to ESP-IDF v5.5.5"
#endif

#if CONFIG_FREERTOS_HZ != 1000
#error "CONFIG_FREERTOS_HZ must be 1000"
#endif

#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#error "Primary console must be USB Serial/JTAG"
#endif

#if !CONFIG_ESP_CONSOLE_SECONDARY_NONE
#error "Secondary console must be disabled"
#endif

#if defined(CONFIG_BT_ENABLED) || defined(CONFIG_SPIRAM)
#error "Encoder diagnostic must not enable Bluetooth or PSRAM"
#endif

#define ENC_PIN_A           GPIO_NUM_8
#define ENC_PIN_B           GPIO_NUM_9
#define SAMPLES_PER_REPORT  1000u

static const char *TAG = "encoder_probe";

/*
 * Indexed by (prev_state << 2) | curr_state, where state = (A << 1) | B.
 * +1 / -1 for valid single-bit Gray-code steps, 0 for no change or for an
 * invalid two-bit jump (counted separately).
 */
static const int8_t s_transition_table[16] = {
     0, -1, +1,  0,
    +1,  0,  0, -1,
    -1,  0,  0, +1,
     0, +1, -1,  0,
};

static inline void sat_inc_u32(uint32_t *v)
{
    if (*v < UINT32_MAX) {
        (*v)++;
    }
}

static inline void sat_add_i32(int32_t *v, int8_t delta)
{
    if (delta > 0 && *v < INT32_MAX) {
        (*v)++;
    } else if (delta < 0 && *v > INT32_MIN) {
        (*v)--;
    }
}

static inline uint8_t read_state(int *a, int *b)
{
    /* Sequential reads: A first, then B. */
    *a = gpio_get_level(ENC_PIN_A);
    *b = gpio_get_level(ENC_PIN_B);
    return (uint8_t)(((*a ? 1u : 0u) << 1) | (*b ? 1u : 0u));
}

void app_main(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << ENC_PIN_A) | (1ULL << ENC_PIN_B),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config failed: err=0x%x", (unsigned)err);
        return;
    }

    int a = 0;
    int b = 0;
    uint8_t prev = read_state(&a, &b);

    uint32_t changed_count = 0;
    uint32_t invalid_count = 0;
    int32_t transition_balance = 0;
    uint32_t sample_count = 0;
    uint32_t window = 0;

    ESP_LOGI(TAG, "start: A(GPIO8)=%d B(GPIO9)=%d, polling every nominal 1 tick", a, b);

    for (;;) {
        vTaskDelay(1);

        uint8_t curr = read_state(&a, &b);
        sat_inc_u32(&sample_count);

        if (curr != prev) {
            sat_inc_u32(&changed_count);
            if ((curr ^ prev) == 0x3u) {
                sat_inc_u32(&invalid_count);
            } else {
                sat_add_i32(&transition_balance, s_transition_table[(prev << 2) | curr]);
            }
            prev = curr;
        }

        if (++window >= SAMPLES_PER_REPORT) {
            window = 0;
            ESP_LOGI(TAG,
                     "A=%d B=%d changed=%" PRIu32 " invalid_jumps=%" PRIu32
                     " transition_balance=%" PRId32 " samples=%" PRIu32,
                     a, b, changed_count, invalid_count, transition_balance, sample_count);
        }
    }
}
