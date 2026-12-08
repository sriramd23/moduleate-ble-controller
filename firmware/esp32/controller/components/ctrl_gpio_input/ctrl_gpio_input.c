/* ctrl_gpio_input.c - see ctrl_gpio_input.h. */
#include "ctrl_gpio_input.h"

#include <string.h>
#include "driver/gpio.h"

#define STATE_UNCONFIGURED 0u
#define STATE_CONFIGURED   0x47504931u /* "GPI1" */
#define STATE_FAULTED      0x47504946u /* "GPIF" */

static void detail_reset(ctrl_gpio_detail *detail)
{
    if (detail != NULL) {
        detail->index = CTRL_GPIO_NO_INDEX;
        detail->sdk_err = ESP_OK;
        detail->rollback_err = ESP_OK;
    }
}

ctrl_gpio_status ctrl_gpio_input_validate(const ctrl_gpio_input_config *config,
                                          uint8_t *bad_index)
{
    if (bad_index != NULL) {
        *bad_index = CTRL_GPIO_NO_INDEX;
    }
    if (config == NULL) {
        return CTRL_GPIO_INVALID_ARGUMENT;
    }
    if (config->allowed_mask == 0u) {
        return CTRL_GPIO_NO_ALLOWED_MASK;
    }
    for (uint8_t i = 0u; i < CTRL_GPIO_INPUT_COUNT; ++i) {
        const ctrl_gpio_pin *pin = &config->pins[i];
        ctrl_gpio_status status = CTRL_GPIO_OK;

        if (pin->polarity != CTRL_GPIO_ACTIVE_LOW && pin->polarity != CTRL_GPIO_ACTIVE_HIGH) {
            status = CTRL_GPIO_INVALID_POLARITY;
        } else if (pin->pull != CTRL_GPIO_PULL_NONE && pin->pull != CTRL_GPIO_PULL_UP &&
                   pin->pull != CTRL_GPIO_PULL_DOWN) {
            status = CTRL_GPIO_INVALID_PULL;
        } else if (pin->gpio < 0 || pin->gpio > 63 || !GPIO_IS_VALID_GPIO(pin->gpio)) {
            /* Range check first: the SDK macro shifts 1ULL by the number. */
            status = CTRL_GPIO_PIN_NOT_GPIO;
        } else if (pin->gpio == CTRL_GPIO_RESERVED_USB_A ||
                   pin->gpio == CTRL_GPIO_RESERVED_USB_B) {
            status = CTRL_GPIO_PIN_RESERVED_USB;
        } else if ((config->allowed_mask & (1ULL << (uint32_t)pin->gpio)) == 0u) {
            status = CTRL_GPIO_PIN_NOT_ALLOWED;
        } else {
            for (uint8_t j = 0u; j < i; ++j) {
                if (config->pins[j].gpio == pin->gpio) {
                    status = CTRL_GPIO_PIN_DUPLICATE;
                    break;
                }
            }
        }
        if (status != CTRL_GPIO_OK) {
            if (bad_index != NULL) {
                *bad_index = i;
            }
            return status;
        }
    }
    return CTRL_GPIO_OK;
}

/* Resets pins [0, count). Returns the first failure, continuing past it. */
static esp_err_t reset_pins(const ctrl_gpio_input_config *config, uint8_t count,
                            uint8_t *failed_index)
{
    esp_err_t first = ESP_OK;
    for (uint8_t i = 0u; i < count; ++i) {
        esp_err_t err = gpio_reset_pin((gpio_num_t)config->pins[i].gpio);
        if (err != ESP_OK && first == ESP_OK) {
            first = err;
            if (failed_index != NULL) {
                *failed_index = i;
            }
        }
    }
    return first;
}

ctrl_gpio_status ctrl_gpio_input_configure(ctrl_gpio_input *input,
                                           const ctrl_gpio_input_config *config,
                                           ctrl_gpio_detail *detail)
{
    uint8_t bad = CTRL_GPIO_NO_INDEX;
    ctrl_gpio_status status;

    detail_reset(detail);
    if (input == NULL || config == NULL) {
        return CTRL_GPIO_INVALID_ARGUMENT;
    }
    if (input->state == STATE_CONFIGURED) {
        return CTRL_GPIO_ALREADY_CONFIGURED;
    }
    if (input->state == STATE_FAULTED) {
        return CTRL_GPIO_FAULTED;
    }
    if (input->state != STATE_UNCONFIGURED) {
        return CTRL_GPIO_INVALID_ARGUMENT; /* corrupt object */
    }
    status = ctrl_gpio_input_validate(config, &bad);
    if (status != CTRL_GPIO_OK) {
        if (detail != NULL) {
            detail->index = bad;
        }
        return status;
    }

    /* Each pin separately: pull mode differs per pin. */
    for (uint8_t i = 0u; i < CTRL_GPIO_INPUT_COUNT; ++i) {
        const ctrl_gpio_pin *pin = &config->pins[i];
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << (uint32_t)pin->gpio,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = (pin->pull == CTRL_GPIO_PULL_UP) ? GPIO_PULLUP_ENABLE
                                                            : GPIO_PULLUP_DISABLE,
            .pull_down_en = (pin->pull == CTRL_GPIO_PULL_DOWN) ? GPIO_PULLDOWN_ENABLE
                                                                : GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t err = gpio_config(&io);
        if (err != ESP_OK) {
            /* Pin i may be partially written; reset it with the owned ones. */
            esp_err_t rb = reset_pins(config, (uint8_t)(i + 1u), NULL);
            if (detail != NULL) {
                detail->index = i;
                detail->sdk_err = err;
                detail->rollback_err = rb;
            }
            if (rb != ESP_OK) {
                input->state = STATE_FAULTED;
                input->owned_count = (uint8_t)(i + 1u);
                memcpy(&input->config, config, sizeof(*config));
                return CTRL_GPIO_ROLLBACK_FAILED;
            }
            return CTRL_GPIO_SDK_ERROR;
        }
    }
    memcpy(&input->config, config, sizeof(*config));
    input->state = STATE_CONFIGURED;
    input->owned_count = CTRL_GPIO_INPUT_COUNT;
    return CTRL_GPIO_OK;
}

ctrl_gpio_status ctrl_gpio_input_deconfigure(ctrl_gpio_input *input, ctrl_gpio_detail *detail)
{
    uint8_t failed = CTRL_GPIO_NO_INDEX;
    esp_err_t err;

    detail_reset(detail);
    if (input == NULL) {
        return CTRL_GPIO_INVALID_ARGUMENT;
    }
    if (input->state != STATE_CONFIGURED && input->state != STATE_FAULTED) {
        return CTRL_GPIO_NOT_CONFIGURED;
    }
    if (input->owned_count == 0u || input->owned_count > CTRL_GPIO_INPUT_COUNT ||
        ctrl_gpio_input_validate(&input->config, NULL) != CTRL_GPIO_OK) {
        return CTRL_GPIO_INVALID_ARGUMENT;
    }
    err = reset_pins(&input->config, input->owned_count, &failed);
    if (err != ESP_OK) {
        input->state = STATE_FAULTED;
        if (detail != NULL) {
            detail->index = failed;
            detail->rollback_err = err;
        }
        return CTRL_GPIO_ROLLBACK_FAILED;
    }
    memset(input, 0, sizeof(*input));
    return CTRL_GPIO_OK;
}

ctrl_gpio_status ctrl_gpio_input_read(const ctrl_gpio_input *input, ctrl_gpio_sample *sample)
{
    uint8_t raw = 0u;
    uint8_t active = 0u;

    if (sample == NULL) {
        return CTRL_GPIO_INVALID_ARGUMENT;
    }
    sample->valid = false;
    sample->raw_mask = 0u;
    sample->active_mask = 0u;
    if (input == NULL) {
        return CTRL_GPIO_INVALID_ARGUMENT;
    }
    if (input->state == STATE_FAULTED) {
        return CTRL_GPIO_FAULTED;
    }
    if (input->state != STATE_CONFIGURED) {
        return CTRL_GPIO_NOT_CONFIGURED;
    }
    for (uint8_t i = 0u; i < CTRL_GPIO_INPUT_COUNT; ++i) {
        const ctrl_gpio_pin *pin = &input->config.pins[i];
        int level = gpio_get_level((gpio_num_t)pin->gpio);
        bool high;
        if (level != 0 && level != 1) {
            return CTRL_GPIO_SDK_ERROR; /* undocumented value: no sample */
        }
        high = (level == 1);
        if (high) {
            raw = (uint8_t)(raw | (1u << i));
        }
        if (high == (pin->polarity == CTRL_GPIO_ACTIVE_HIGH)) {
            active = (uint8_t)(active | (1u << i));
        }
    }
    sample->raw_mask = raw;
    sample->active_mask = active;
    sample->valid = true;
    return CTRL_GPIO_OK;
}
