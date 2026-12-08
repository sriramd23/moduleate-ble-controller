/* Native test shim. Macro bodies copied from pinned sdk-reference
 * esp_driver_gpio/include/driver/gpio.h:23-29. The ESP32-S3 SOC values below
 * root verified against installed v5.5.5 soc/esp32s3/include/soc/soc_caps.h
 * lines177/187/189: 49 pins and these masks match. Still a fake SDK for tests,
 * not evidence of physical availability on the board. */
#ifndef SHIM_DRIVER_GPIO_H
#define SHIM_DRIVER_GPIO_H
#define SOC_GPIO_PIN_COUNT 49
#define SOC_GPIO_VALID_GPIO_MASK \
    (0x1FFFFFFFFFFFFULL & ~((1ULL << 22) | (1ULL << 23) | (1ULL << 24) | (1ULL << 25)))
#define SOC_GPIO_VALID_OUTPUT_GPIO_MASK SOC_GPIO_VALID_GPIO_MASK
#define GPIO_PIN_COUNT (SOC_GPIO_PIN_COUNT)
#define GPIO_IS_VALID_GPIO(gpio_num) ((gpio_num >= 0) && \
    (((1ULL << (gpio_num)) & SOC_GPIO_VALID_GPIO_MASK) != 0))
#define GPIO_IS_VALID_OUTPUT_GPIO(gpio_num) ((gpio_num >= 0) && \
    (((1ULL << (gpio_num)) & SOC_GPIO_VALID_OUTPUT_GPIO_MASK) != 0))
#endif
