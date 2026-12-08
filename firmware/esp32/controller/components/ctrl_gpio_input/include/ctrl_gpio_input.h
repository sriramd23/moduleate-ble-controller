/*
 * ctrl_gpio_input.h - ESP-IDF v5.5.5 GPIO input adapter (controller T14 prep).
 *
 * Scope: docs/dispatch-controller-adapters-2026-10-15.md "GPIO input adapter";
 * K7. Reads four buttons (left, right, middle, movement-enable) and encoder
 * A/B as plain polled inputs. No default pins, no inferred wiring, no output
 * drive, no interrupts, no I2C. Every pin, polarity and pull mode is supplied
 * by the caller after electrical review, together with an explicit allowed
 * GPIO mask. A zero-filled configuration is rejected (all enums start at 1,
 * allowed_mask 0 is rejected).
 *
 * SDK basis (sdk-reference/components/esp_driver_gpio/include/driver/gpio.h):
 * GPIO_IS_VALID_GPIO (line 25), gpio_config_t / gpio_config (46-71),
 * gpio_reset_pin (73-82), gpio_get_level (155).
 *
 * Not thread-safe: one owner task calls every function.
 */
#ifndef CTRL_GPIO_INPUT_H
#define CTRL_GPIO_INPUT_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CTRL_GPIO_INPUT_COUNT  6u
#define CTRL_GPIO_IN_LEFT      0u
#define CTRL_GPIO_IN_RIGHT     1u
#define CTRL_GPIO_IN_MIDDLE    2u
#define CTRL_GPIO_IN_ENABLE    3u
#define CTRL_GPIO_IN_ENC_A     4u
#define CTRL_GPIO_IN_ENC_B     5u
#define CTRL_GPIO_NO_INDEX     0xFFu

/* Native USB pins reserved by the dispatch regardless of allowed_mask. */
#define CTRL_GPIO_RESERVED_USB_A 19
#define CTRL_GPIO_RESERVED_USB_B 20

#define CTRL_GPIO_ACTIVE_LOW   1u
#define CTRL_GPIO_ACTIVE_HIGH  2u

#define CTRL_GPIO_PULL_NONE    1u
#define CTRL_GPIO_PULL_UP      2u
#define CTRL_GPIO_PULL_DOWN    3u

typedef struct {
    int32_t gpio;     /* GPIO number; must be in allowed_mask            */
    uint8_t polarity; /* CTRL_GPIO_ACTIVE_*                              */
    uint8_t pull;     /* CTRL_GPIO_PULL_* (internal pull only)           */
} ctrl_gpio_pin;

typedef struct {
    ctrl_gpio_pin pins[CTRL_GPIO_INPUT_COUNT]; /* indexed by CTRL_GPIO_IN_* */
    /* Bit n set = GPIO n permitted by the reviewed pin map (excludes boot,
     * strapping, flash/PSRAM and board-specific pins). 0 is rejected.     */
    uint64_t allowed_mask;
} ctrl_gpio_input_config;

typedef enum {
    CTRL_GPIO_OK = 0,
    CTRL_GPIO_INVALID_ARGUMENT = 1,
    CTRL_GPIO_NO_ALLOWED_MASK = 2,
    CTRL_GPIO_INVALID_POLARITY = 3,
    CTRL_GPIO_INVALID_PULL = 4,
    CTRL_GPIO_PIN_NOT_GPIO = 5,      /* fails GPIO_IS_VALID_GPIO / range   */
    CTRL_GPIO_PIN_RESERVED_USB = 6,
    CTRL_GPIO_PIN_NOT_ALLOWED = 7,
    CTRL_GPIO_PIN_DUPLICATE = 8,
    CTRL_GPIO_ALREADY_CONFIGURED = 9,
    CTRL_GPIO_NOT_CONFIGURED = 10,
    CTRL_GPIO_SDK_ERROR = 11,        /* gpio_config failed; rollback OK    */
    CTRL_GPIO_ROLLBACK_FAILED = 12,  /* gpio_reset_pin also failed         */
    CTRL_GPIO_FAULTED = 13           /* earlier deconfigure failed         */
} ctrl_gpio_status;

typedef struct {
    uint8_t index;          /* offending CTRL_GPIO_IN_* or NO_INDEX        */
    esp_err_t sdk_err;      /* first failing SDK call result, else ESP_OK  */
    esp_err_t rollback_err; /* first failing reset result, else ESP_OK     */
} ctrl_gpio_detail;

typedef struct {
    bool valid;          /* true only on CTRL_GPIO_OK                       */
    uint8_t raw_mask;    /* bit i = electrical level of input i             */
    uint8_t active_mask; /* bit i = input i active after polarity           */
} ctrl_gpio_sample;

/* Treat as opaque. Zero-filled memory is the unconfigured state. */
typedef struct {
    uint32_t state;
    uint8_t owned_count; /* pins possibly touched, including failed config */
    ctrl_gpio_input_config config;
} ctrl_gpio_input;

/* Pure validation; performs no SDK call with side effects. */
ctrl_gpio_status ctrl_gpio_input_validate(const ctrl_gpio_input_config *config,
                                          uint8_t *bad_index);

/* Validates everything before the first gpio_config. On a gpio_config
 * failure resets only pins this call configured, then returns. */
ctrl_gpio_status ctrl_gpio_input_configure(ctrl_gpio_input *input,
                                           const ctrl_gpio_input_config *config,
                                           ctrl_gpio_detail *detail);

/* Resets only the owned pins with gpio_reset_pin. Note gpio.h:74: the SDK
 * reset state enables the pull-up. Failure leaves the adapter FAULTED. */
ctrl_gpio_status ctrl_gpio_input_deconfigure(ctrl_gpio_input *input, ctrl_gpio_detail *detail);

/* Samples all six levels. Any non-OK status writes valid=false, masks 0.
 * "valid" means the adapter is configured and gpio_get_level returned 0/1;
 * it is not an electrical or debounce claim. */
ctrl_gpio_status ctrl_gpio_input_read(const ctrl_gpio_input *input, ctrl_gpio_sample *sample);

#ifdef __cplusplus
}
#endif

#endif /* CTRL_GPIO_INPUT_H */
