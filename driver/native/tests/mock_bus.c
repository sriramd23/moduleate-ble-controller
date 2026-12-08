/*
 * mock_bus.c - see mock_bus.h.  Software only; never hardware evidence.
 */

#include "mock_bus.h"

#include <string.h>

/* SBAS444E section 8.1: reset values. */
#define RESET_CONVERSION 0x0000u
#define RESET_CONFIG 0x8583u
#define RESET_LO_THRESH 0x8000u
#define RESET_HI_THRESH 0x7FFFu

static void log_frame(mock_bus_t *mock, uint8_t addr7, const uint8_t *bytes,
                      size_t len, int is_read)
{
    mock_frame_t *slot;
    size_t copy;

    if (mock->log_len >= MOCK_LOG_CAPACITY) {
        mock->log_overflow = 1;
        return;
    }
    slot = &mock->log[mock->log_len];
    memset(slot, 0, sizeof(*slot));
    copy = (len > MOCK_MAX_FRAME) ? (size_t)MOCK_MAX_FRAME : len;
    if (bytes != NULL && copy > 0u) {
        memcpy(slot->bytes, bytes, copy);
    }
    slot->len = len;
    slot->is_read = is_read;
    slot->addr7 = addr7;
    mock->log_len++;
}

static int should_fail(ads1115_bus_status_t status, uint32_t call_index,
                       uint32_t fail_from_call)
{
    if (status == ADS1115_BUS_OK) {
        return 0;
    }
    if (fail_from_call == 0u) {
        return 1;
    }
    return call_index >= fail_from_call;
}

static ads1115_bus_status_t mock_write(void *ctx, uint8_t addr7,
                                       const uint8_t *data, size_t len)
{
    mock_bus_t *mock = (mock_bus_t *)ctx;

    mock->write_calls++;
    mock->now_us += mock->write_duration_us;
    log_frame(mock, addr7, data, len, 0);

    if (should_fail(mock->write_status, mock->write_calls,
                    mock->write_fail_from_call)) {
        return mock->write_status;
    }
    if (addr7 != mock->addr7) {
        /* Nothing on the bus answers this address. */
        return ADS1115_BUS_NACK;
    }
    if (data == NULL || len == 0u) {
        return ADS1115_BUS_ERROR;
    }

    mock->pointer = (uint8_t)(data[0] & 0x03u);
    if (len >= 3u) {
        uint16_t value = (uint16_t)(((uint16_t)data[1] << 8) | (uint16_t)data[2]);
        if (mock->pointer == 0x01u) {
            /* Section 7.4.2.1: writing OS = 1 while in the power-down state
             * starts one conversion.  The OS bit itself is not stored as a
             * written value; the emulated device derives it from whether a
             * conversion is in progress. */
            if ((value & 0x8000u) != 0u) {
                mock->busy_polls_remaining = mock->busy_polls_on_start;
            }
            mock->reg[1] = (uint16_t)(value & 0x7FFFu);
        } else {
            mock->reg[mock->pointer] = value;
        }
    }
    return ADS1115_BUS_OK;
}

static ads1115_bus_status_t mock_read(void *ctx, uint8_t addr7, uint8_t *data,
                                      size_t len)
{
    mock_bus_t *mock = (mock_bus_t *)ctx;
    uint16_t value;

    mock->read_calls++;
    mock->now_us += mock->read_duration_us;

    if (should_fail(mock->read_status, mock->read_calls,
                    mock->read_fail_from_call)) {
        log_frame(mock, addr7, NULL, len, 1);
        return mock->read_status;
    }
    if (addr7 != mock->addr7) {
        log_frame(mock, addr7, NULL, len, 1);
        return ADS1115_BUS_NACK;
    }
    if (data == NULL || len == 0u) {
        log_frame(mock, addr7, NULL, len, 1);
        return ADS1115_BUS_ERROR;
    }

    if (mock->use_raw_read) {
        size_t copy = (len > MOCK_MAX_FRAME) ? (size_t)MOCK_MAX_FRAME : len;
        memcpy(data, mock->raw_read_bytes, copy);
        log_frame(mock, addr7, data, len, 1);
        return ADS1115_BUS_OK;
    }

    value = mock->reg[mock->pointer];
    if (mock->pointer == 0x01u) {
        /* Table 8-3, OS when reading: 0 while converting, 1 when not. */
        int converting = mock->always_busy || (mock->busy_polls_remaining > 0u);
        if (mock->busy_polls_remaining > 0u) {
            mock->busy_polls_remaining--;
        }
        value = (uint16_t)(value & 0x7FFFu);
        if (!converting) {
            value = (uint16_t)(value | 0x8000u);
        }
    }

    if (len >= 2u) {
        /* Sections 7.5.2.1 / 7.5.2.2: most significant byte first. */
        data[0] = (uint8_t)((value >> 8) & 0xFFu);
        data[1] = (uint8_t)(value & 0xFFu);
    } else {
        data[0] = (uint8_t)((value >> 8) & 0xFFu);
    }
    log_frame(mock, addr7, data, len, 1);
    return ADS1115_BUS_OK;
}

static uint32_t mock_now_us(void *ctx)
{
    mock_bus_t *mock = (mock_bus_t *)ctx;
    uint32_t value = mock->now_us;

    mock->now_calls++;
    /* Wraps modulo 2^32 by construction, which is exactly what the driver's
     * rollover-safe comparison must tolerate. */
    mock->now_us = (uint32_t)(mock->now_us + mock->step_us);
    return value;
}

static void mock_yield(void *ctx)
{
    mock_bus_t *mock = (mock_bus_t *)ctx;
    mock->yield_calls++;
    mock->now_us += mock->yield_duration_us;
}

void mock_init(mock_bus_t *mock)
{
    memset(mock, 0, sizeof(*mock));
    mock->addr7 = ADS1115_ADDR_GND;
    mock->pointer = 0x00u;
    mock->reg[0] = RESET_CONVERSION;
    mock->reg[1] = (uint16_t)(RESET_CONFIG & 0x7FFFu);
    mock->reg[2] = RESET_LO_THRESH;
    mock->reg[3] = RESET_HI_THRESH;
    mock->write_status = ADS1115_BUS_OK;
    mock->read_status = ADS1115_BUS_OK;
    mock->now_us = 0u;
    mock->step_us = 1000u;
    mock->busy_polls_remaining = 0u;
}

ads1115_dev_t mock_device(mock_bus_t *mock, int yield_enabled)
{
    ads1115_dev_t dev;

    dev.bus.write = mock_write;
    dev.bus.read = mock_read;
    dev.bus.now_us = mock_now_us;
    dev.bus.yield = yield_enabled ? mock_yield : NULL;
    dev.bus.ctx = mock;
    dev.addr7 = mock->addr7;
    return dev;
}

const mock_frame_t *mock_last_frame(const mock_bus_t *mock)
{
    if (mock->log_len == 0u) {
        return NULL;
    }
    return &mock->log[mock->log_len - 1u];
}

const mock_frame_t *mock_frame(const mock_bus_t *mock, size_t index)
{
    if (index >= mock->log_len) {
        return NULL;
    }
    return &mock->log[index];
}
