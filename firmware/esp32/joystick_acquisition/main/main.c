/*
 * Inert ESP32-S3 link harness for JOYSTICK-ACQUISITION-17OCT.
 * app_main logs OFFLINE_ONLY and performs NO initialization: no I2C bus, no
 * GPIO, no BLE, no NVS, no acquisition. The table below only references the
 * public APIs so they compile and link into the target image.
 */
#include <stdint.h>

#include "esp_log.h"
#include "esp_idf_version.h"
#include "sdkconfig.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "Requires pinned ESP-IDF v5.5.5"
#endif
#if !CONFIG_IDF_TARGET_ESP32S3 || !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || !CONFIG_ESP_CONSOLE_SECONDARY_NONE
#error "Requires ESP32-S3 USB Serial JTAG primary console and no secondary console"
#endif
#if CONFIG_FREERTOS_HZ != 1000
#error "Requires 1000 Hz RTOS ticks for requested millisecond wait budgets"
#endif
#if defined(CONFIG_BT_ENABLED) || defined(CONFIG_ESP_WIFI_ENABLED)
#error "This offline harness must not enable radio"
#endif

#include "ads1115.h"
#include "joystick_acquisition.h"
#include "joystick_i2c_adapter.h"

static const char *TAG = "joystick_acq";

/* void (*)(void) is the generic function-pointer type; never called. */
typedef void (*retained_fn_t)(void);

static const retained_fn_t s_retained_api[] = {
    (retained_fn_t)joystick_i2c_adapter_init,
    (retained_fn_t)joystick_i2c_adapter_deinit,
    (retained_fn_t)joystick_i2c_adapter_bind,
    (retained_fn_t)joystick_i2c_adapter_now64,
    (retained_fn_t)joystick_i2c_adapter_clock_faulted,
    (retained_fn_t)joystick_acq_init,
    (retained_fn_t)joystick_acq_restart,
    (retained_fn_t)joystick_acq_abort,
    (retained_fn_t)joystick_acq_step,
    (retained_fn_t)joystick_acq_next_due_us,
    (retained_fn_t)joystick_acq_get_pair,
    (retained_fn_t)joystick_acq_fault_name,
    (retained_fn_t)ads1115_status_name,
};

static const retained_fn_t *volatile s_retained_anchor = s_retained_api;

void app_main(void)
{
    ESP_LOGI(TAG, "OFFLINE_ONLY: no hardware initialization; %u APIs retained at %p",
             (unsigned)(sizeof s_retained_api / sizeof s_retained_api[0]),
             (const void *)s_retained_anchor);
}
