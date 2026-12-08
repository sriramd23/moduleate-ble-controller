/* FAKE SDK SHIM (native tests): records calls, injects failures. */
#ifndef FAKE_DRIVER_GPIO_H
#define FAKE_DRIVER_GPIO_H
#include <stdint.h>
#include "esp_err.h"

typedef int gpio_num_t;
typedef enum { GPIO_MODE_INPUT = 1 } gpio_mode_t;
typedef enum { GPIO_PULLUP_DISABLE = 0, GPIO_PULLUP_ENABLE = 1 } gpio_pullup_t;
typedef enum { GPIO_PULLDOWN_DISABLE = 0, GPIO_PULLDOWN_ENABLE = 1 } gpio_pulldown_t;
typedef enum { GPIO_INTR_DISABLE = 0 } gpio_int_type_t;
typedef struct {
    uint64_t pin_bit_mask;
    gpio_mode_t mode;
    gpio_pullup_t pull_up_en;
    gpio_pulldown_t pull_down_en;
    gpio_int_type_t intr_type;
} gpio_config_t;

extern uint64_t fake_gpio_valid_mask;
#define GPIO_IS_VALID_GPIO(n) (((n) >= 0) && (((1ULL << (n)) & fake_gpio_valid_mask) != 0))

#define FAKE_GPIO_LOG_MAX 64
typedef struct { int kind; int gpio; gpio_config_t cfg; } fake_gpio_call; /* kind 1 config, 2 reset, 3 get */
extern fake_gpio_call fake_gpio_log[FAKE_GPIO_LOG_MAX];
extern int fake_gpio_log_count;
extern int fake_gpio_fail_config_call;  /* 0-based config call to fail, -1 none */
extern int fake_gpio_fail_reset_gpio;   /* gpio whose reset fails, -1 none */
extern int fake_gpio_levels[64];
void fake_gpio_reset(void);

esp_err_t gpio_config(const gpio_config_t *cfg);
esp_err_t gpio_reset_pin(gpio_num_t gpio);
int gpio_get_level(gpio_num_t gpio);
#endif
