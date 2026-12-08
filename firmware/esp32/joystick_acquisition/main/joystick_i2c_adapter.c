/*
 * joystick_i2c_adapter.c - ESP-IDF v5.5.5 adapter for the shared ADS1115 core.
 * See joystick_i2c_adapter.h for SDK citations, timeout meaning and ownership.
 * No retry, no bus recovery API, no logging, no async callbacks.
 */
#include "joystick_i2c_adapter.h"

#include <stddef.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"

/* ADS1115 frames issued by the core: pointer write 1 byte, register write
 * 3 bytes, register read 2 bytes (SBAS444E 7.5.2.1/7.5.2.2). */
#define WRITE_LEN_POINTER 1u
#define WRITE_LEN_REGISTER 3u
#define READ_LEN_REGISTER 2u

static bool pin_ok(int pin, uint64_t mask)
{
    /* Range check first: the SDK macros shift 1ULL by the pin number. */
    if (pin < 0 || pin >= GPIO_PIN_COUNT || pin >= 64) {
        return false;
    }
    if (!GPIO_IS_VALID_GPIO(pin) || !GPIO_IS_VALID_OUTPUT_GPIO(pin)) {
        return false; /* open-drain SDA/SCL need output-capable pads */
    }
    return (mask & (1ULL << (unsigned)pin)) != 0u;
}

static joystick_i2c_adapter_t *ready_adapter(void *ctx)
{
    joystick_i2c_adapter_t *adapter = (joystick_i2c_adapter_t *)ctx;

    if (adapter == NULL || adapter->state != JOYSTICK_I2C_STATE_READY ||
        adapter->dev == NULL) {
        return NULL;
    }
    if (adapter->clock_fault) {
        /* Application clock is untrusted: no further bus work. */
        adapter->state = JOYSTICK_I2C_STATE_FAULTED;
        adapter->fault = JOYSTICK_I2C_FAULT_CLOCK;
        adapter->last_bus_status = ADS1115_BUS_ERROR;
        return NULL;
    }
    return adapter;
}

static ads1115_bus_status_t reject(void *ctx)
{
    joystick_i2c_adapter_t *adapter = (joystick_i2c_adapter_t *)ctx;

    if (adapter != NULL && adapter->state == JOYSTICK_I2C_STATE_READY) {
        adapter->state = JOYSTICK_I2C_STATE_FAULTED;
        adapter->fault = JOYSTICK_I2C_FAULT_CALL_REJECTED;
    }
    if (adapter != NULL) {
        adapter->last_bus_status = ADS1115_BUS_ERROR;
    }
    return ADS1115_BUS_ERROR;
}

/* Only ESP_ERR_TIMEOUT is mapped distinctly. In v5.5.5 a NACK, a software
 * timeout and a hardware timeout all surface from s_i2c_transaction_start as
 * ESP_ERR_INVALID_STATE (status != I2C_STATUS_DONE), so NACK is NOT claimed.
 * No byte count is returned, so SHORT is never reported. */
static ads1115_bus_status_t classify(joystick_i2c_adapter_t *adapter, esp_err_t err)
{
    ads1115_bus_status_t status;

    adapter->last_sdk_err = err;
    if (err == ESP_OK) {
        status = ADS1115_BUS_OK;
    } else {
        status = (err == ESP_ERR_TIMEOUT) ? ADS1115_BUS_TIMEOUT : ADS1115_BUS_ERROR;
        adapter->state = JOYSTICK_I2C_STATE_FAULTED; /* latched, no retry */
        adapter->fault = JOYSTICK_I2C_FAULT_TRANSFER;
    }
    adapter->last_bus_status = status;
    return status;
}

static ads1115_bus_status_t adapter_write(void *ctx, uint8_t addr7, const uint8_t *data,
                                          size_t len)
{
    joystick_i2c_adapter_t *adapter = ready_adapter(ctx);

    if (adapter == NULL) {
        return reject(ctx);
    }
    if (addr7 != adapter->addr7 || data == NULL ||
        (len != WRITE_LEN_POINTER && len != WRITE_LEN_REGISTER)) {
        return reject(ctx);
    }
    /* STOP-terminated write: START, addr+W, bytes, STOP (i2c_master.c). */
    return classify(adapter, i2c_master_transmit(adapter->dev, data, len,
                                                 adapter->transfer_timeout_ms));
}

static ads1115_bus_status_t adapter_read(void *ctx, uint8_t addr7, uint8_t *data, size_t len)
{
    joystick_i2c_adapter_t *adapter = ready_adapter(ctx);
    ads1115_bus_status_t status;

    if (data != NULL && len == READ_LEN_REGISTER) {
        memset(data, 0, len);
    }
    if (adapter == NULL) {
        return reject(ctx);
    }
    if (addr7 != adapter->addr7 || data == NULL || len != READ_LEN_REGISTER) {
        return reject(ctx);
    }
    /* STOP-terminated read: START, addr+R, ACK..., NACK last, STOP. */
    status = classify(adapter, i2c_master_receive(adapter->dev, data, len,
                                                  adapter->transfer_timeout_ms));
    if (status != ADS1115_BUS_OK) {
        memset(data, 0, len);
    }
    return status;
}

bool joystick_i2c_adapter_now64(void *ctx, int64_t *now_us)
{
    joystick_i2c_adapter_t *adapter = (joystick_i2c_adapter_t *)ctx;
    int64_t value;

    if (now_us != NULL) {
        *now_us = 0;
    }
    if (adapter == NULL || now_us == NULL || adapter->clock_fault) {
        return false;
    }
    value = esp_timer_get_time();
    if (value < 0 || (adapter->clock_seen && value < adapter->clock_last_us)) {
        adapter->clock_fault = true;
        return false;
    }
    adapter->clock_seen = true;
    adapter->clock_last_us = value;
    *now_us = value;
    return true;
}

/* K4 low-32 modulo clock for the core. On fault returns the last good low 32
 * bits (frozen); transfers are already refused, so no pair can be accepted. */
static uint32_t adapter_now32(void *ctx)
{
    joystick_i2c_adapter_t *adapter = (joystick_i2c_adapter_t *)ctx;
    int64_t value = 0;

    if (joystick_i2c_adapter_now64(ctx, &value)) {
        return (uint32_t)((uint64_t)value & 0xFFFFFFFFu);
    }
    if (adapter != NULL && adapter->clock_seen) {
        return (uint32_t)((uint64_t)adapter->clock_last_us & 0xFFFFFFFFu);
    }
    return 0u;
}

bool joystick_i2c_adapter_clock_faulted(const joystick_i2c_adapter_t *adapter)
{
    return adapter == NULL || adapter->clock_fault;
}

joystick_i2c_result_t joystick_i2c_adapter_init(joystick_i2c_adapter_t *adapter,
                                                const joystick_i2c_config_t *cfg)
{
    i2c_master_bus_config_t bus_cfg;
    i2c_device_config_t dev_cfg;
    i2c_master_bus_handle_t bus = NULL;
    i2c_master_dev_handle_t dev = NULL;
    esp_err_t err;

    if (adapter == NULL || cfg == NULL) {
        return JOYSTICK_I2C_ERR_ARG;
    }
    if (adapter->state != JOYSTICK_I2C_STATE_UNINIT || adapter->clock_fault) {
        return JOYSTICK_I2C_ERR_STATE;
    }
    if (cfg->port < 0 || cfg->port >= SOC_I2C_NUM || cfg->sda_gpio == cfg->scl_gpio ||
        !pin_ok(cfg->sda_gpio, cfg->reviewed_pin_mask) ||
        !pin_ok(cfg->scl_gpio, cfg->reviewed_pin_mask) ||
        cfg->addr7 < ADS1115_ADDR_GND || cfg->addr7 > ADS1115_ADDR_SCL ||
        cfg->transfer_timeout_ms <= 0 ||
        cfg->transfer_timeout_ms > JOYSTICK_I2C_MAX_TRANSFER_TIMEOUT_MS) {
        return JOYSTICK_I2C_ERR_ARG;
    }
    if (!cfg->electrical_reviewed) {
        return JOYSTICK_I2C_ERR_UNREVIEWED;
    }

    memset(&bus_cfg, 0, sizeof bus_cfg);
    bus_cfg.i2c_port = cfg->port;
    bus_cfg.sda_io_num = (gpio_num_t)cfg->sda_gpio;
    bus_cfg.scl_io_num = (gpio_num_t)cfg->scl_gpio;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = JOYSTICK_I2C_GLITCH_IGNORE_CNT;
    bus_cfg.intr_priority = 0;
    bus_cfg.trans_queue_depth = 0u;          /* synchronous only */
    bus_cfg.flags.enable_internal_pullup = 0u; /* external pull-ups only */
    bus_cfg.flags.allow_pd = 0u;

    err = i2c_new_master_bus(&bus_cfg, &bus);
    adapter->last_sdk_err = err;
    if (err != ESP_OK) {
        /* SDK writes *ret_bus_handle only on success and destroys its partial
         * allocation on error (i2c_master.c i2c_new_master_bus err path). */
        return JOYSTICK_I2C_ERR_SDK;
    }

    memset(&dev_cfg, 0, sizeof dev_cfg);
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address = cfg->addr7;
    dev_cfg.scl_speed_hz = JOYSTICK_I2C_SCL_HZ;
    dev_cfg.scl_wait_us = 0u; /* SDK: 0 keeps the default register value */
    dev_cfg.flags.disable_ack_check = 0u;

    err = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
    adapter->last_sdk_err = err;
    if (err != ESP_OK) {
        esp_err_t del = i2c_del_master_bus(bus);
        if (del != ESP_OK) {
            adapter->last_sdk_err = del;
            adapter->bus = bus;
            adapter->dev = NULL;
            adapter->state = JOYSTICK_I2C_STATE_CLEANUP_FAILED;
        }
        return JOYSTICK_I2C_ERR_SDK;
    }

    adapter->bus = bus;
    adapter->dev = dev;
    adapter->addr7 = cfg->addr7;
    adapter->transfer_timeout_ms = cfg->transfer_timeout_ms;
    adapter->fault = JOYSTICK_I2C_FAULT_NONE;
    adapter->last_bus_status = ADS1115_BUS_OK;
    adapter->state = JOYSTICK_I2C_STATE_READY;
    return JOYSTICK_I2C_OK;
}

joystick_i2c_result_t joystick_i2c_adapter_deinit(joystick_i2c_adapter_t *adapter)
{
    esp_err_t err;

    if (adapter == NULL) {
        return JOYSTICK_I2C_ERR_ARG;
    }
    if (adapter->state == JOYSTICK_I2C_STATE_UNINIT) {
        return JOYSTICK_I2C_ERR_STATE;
    }
    if (adapter->dev != NULL) {
        err = i2c_master_bus_rm_device(adapter->dev);
        adapter->last_sdk_err = err;
        if (err != ESP_OK) {
            adapter->state = JOYSTICK_I2C_STATE_CLEANUP_FAILED;
            return JOYSTICK_I2C_ERR_SDK;
        }
        adapter->dev = NULL;
    }
    if (adapter->bus != NULL) {
        err = i2c_del_master_bus(adapter->bus);
        adapter->last_sdk_err = err;
        if (err != ESP_OK) {
            adapter->state = JOYSTICK_I2C_STATE_CLEANUP_FAILED;
            return JOYSTICK_I2C_ERR_SDK;
        }
        adapter->bus = NULL;
    }
    adapter->state = JOYSTICK_I2C_STATE_UNINIT;
    adapter->fault = JOYSTICK_I2C_FAULT_NONE;
    adapter->addr7 = 0u;
    adapter->transfer_timeout_ms = 0;
    adapter->last_bus_status = ADS1115_BUS_OK;
    return JOYSTICK_I2C_OK;
}

joystick_i2c_result_t joystick_i2c_adapter_bind(joystick_i2c_adapter_t *adapter,
                                                ads1115_dev_t *dev)
{
    if (adapter == NULL || dev == NULL) {
        return JOYSTICK_I2C_ERR_ARG;
    }
    if (adapter->state != JOYSTICK_I2C_STATE_READY) {
        return JOYSTICK_I2C_ERR_STATE;
    }
    dev->bus.write = adapter_write;
    dev->bus.read = adapter_read;
    dev->bus.now_us = adapter_now32;
    dev->bus.yield = NULL;
    dev->bus.ctx = adapter;
    dev->addr7 = adapter->addr7;
    return JOYSTICK_I2C_OK;
}
