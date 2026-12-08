/*
 * joystick_i2c_adapter.h - reusable ESP-IDF v5.5.5 I2C/clock adapter for the
 * shared ADS1115 core (driver/include/ads1115.h, contract K4).
 *
 * Pinned SDK: ESP-IDF v5.5.5, components/esp_driver_i2c (i2c_master.h,
 * i2c_master.c), esp_timer (esp_timer_get_time), esp_driver_gpio
 * (GPIO_IS_VALID_GPIO / GPIO_IS_VALID_OUTPUT_GPIO). Synchronous API only:
 * trans_queue_depth = 0 and no i2c_master_register_event_callbacks, so the
 * driver stays on its blocking path (i2c_master.c s_i2c_synchronous_transaction).
 *
 * INERT BY DEFAULT: nothing here runs unless the owner calls
 * joystick_i2c_adapter_init with explicit pins, a reviewed allowed-pin mask
 * and electrical_reviewed = true. There is no default pin, port or address.
 * electrical_reviewed is the caller's statement that a documented electrical
 * review exists; this code cannot verify it and does not grant it.
 *
 * Fixed plan design values (ble-controller-plan.md rev 2 section 2; not
 * measured): SCL 100 kHz; internal pull-ups DISABLED (external pull-ups only;
 * their presence/value is open question Q20, not established here).
 *
 * OWNERSHIP PRECONDITION (K7): one acquisition task owns the adapter. No ISR,
 * BLE callback or other task may call it; deinit must not run while a
 * transfer is in progress. There are no internal locks.
 *
 * TIMEOUT MEANING: transfer_timeout_ms is passed to i2c_master_transmit /
 * i2c_master_receive as the requested wait budget. In v5.5.5 the driver waits
 * on bus_lock_mux, then per-command cmd_semphr, then event_queue, may spin on a
 * NACK bus-busy loop, and calls s_i2c_hw_fsm_reset (with up to 50 ms
 * I2C_CLR_BUS_TIMEOUT_MS bus clear) on busy/timeout. It is therefore NOT a
 * proven end-to-end return bound, nor proof that no recovery clock pulses are
 * emitted. Hardware qualification is required (blocker in DELIVERY.md).
 */
#ifndef JOYSTICK_I2C_ADAPTER_H
#define JOYSTICK_I2C_ADAPTER_H

#include <stdbool.h>
#include <stdint.h>

#include "ads1115.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define JOYSTICK_I2C_SCL_HZ 100000u
/* Design choice JA-D5: upper bound on the requested per-transfer wait budget,
 * equal to the K6 20 ms transaction target. */
#define JOYSTICK_I2C_MAX_TRANSFER_TIMEOUT_MS 20
/* Design choice: glitch filter 7 module-clock cycles, the value the pinned
 * i2c_master.h field comment calls typical. Not a measured requirement. */
#define JOYSTICK_I2C_GLITCH_IGNORE_CNT 7u

typedef enum {
    JOYSTICK_I2C_OK = 0,
    JOYSTICK_I2C_ERR_ARG,        /* invalid/unsafe configuration or pointer */
    JOYSTICK_I2C_ERR_UNREVIEWED, /* electrical_reviewed false; no SDK call */
    JOYSTICK_I2C_ERR_STATE,      /* wrong lifecycle state */
    JOYSTICK_I2C_ERR_SDK         /* SDK call failed; raw in last_sdk_err */
} joystick_i2c_result_t;

typedef enum {
    JOYSTICK_I2C_STATE_UNINIT = 0,
    JOYSTICK_I2C_STATE_READY,
    JOYSTICK_I2C_STATE_FAULTED,       /* latched; deinit + init required */
    JOYSTICK_I2C_STATE_CLEANUP_FAILED /* handles retained; retry deinit */
} joystick_i2c_state_t;

typedef enum {
    JOYSTICK_I2C_FAULT_NONE = 0,
    JOYSTICK_I2C_FAULT_TRANSFER,      /* SDK transfer returned != ESP_OK */
    JOYSTICK_I2C_FAULT_CALL_REJECTED, /* bad ctx/address/length/buffer/state */
    JOYSTICK_I2C_FAULT_CLOCK          /* clock fault latched (see clock_fault) */
} joystick_i2c_fault_t;

typedef struct {
    i2c_port_num_t port;        /* explicit, 0 .. SOC_I2C_NUM-1 */
    int sda_gpio;               /* explicit; no default */
    int scl_gpio;               /* explicit; no default */
    uint64_t reviewed_pin_mask; /* bit n set => GPIOn approved by review */
    uint8_t addr7;              /* 0x48..0x4B, SBAS444E Table 7-2 */
    int transfer_timeout_ms;    /* 1 .. JOYSTICK_I2C_MAX_TRANSFER_TIMEOUT_MS */
    bool electrical_reviewed;   /* caller gate; false => refused */
} joystick_i2c_config_t;

/* Caller-allocated, must be zero-initialised before first init. */
typedef struct {
    joystick_i2c_state_t state;
    joystick_i2c_fault_t fault;
    i2c_master_bus_handle_t bus;
    i2c_master_dev_handle_t dev;
    uint8_t addr7;
    int transfer_timeout_ms;
    esp_err_t last_sdk_err;               /* raw diagnostic of last SDK call */
    ads1115_bus_status_t last_bus_status; /* last classification returned */
    /* Clock state persists across deinit/init for the object's lifetime. */
    bool clock_fault;
    bool clock_seen;
    int64_t clock_last_us;
} joystick_i2c_adapter_t;

/* Validates everything before any SDK call, then i2c_new_master_bus and
 * i2c_master_bus_add_device. On device-add failure the bus is deleted; if that
 * deletion fails, state is CLEANUP_FAILED with the bus handle retained. */
joystick_i2c_result_t joystick_i2c_adapter_init(joystick_i2c_adapter_t *adapter,
                                                const joystick_i2c_config_t *cfg);

/* READY/FAULTED/CLEANUP_FAILED -> UNINIT: i2c_master_bus_rm_device, then
 * i2c_del_master_bus. Any failure keeps the not-yet-released handle(s) and
 * returns ERR_SDK with state CLEANUP_FAILED; call again to retry release. */
joystick_i2c_result_t joystick_i2c_adapter_deinit(joystick_i2c_adapter_t *adapter);

/* Fill dev with the adapter vtable (write/read/now_us, yield NULL) and the
 * configured address. Requires READY. */
joystick_i2c_result_t joystick_i2c_adapter_bind(joystick_i2c_adapter_t *adapter,
                                                ads1115_dev_t *dev);

/* Engine clock callback (joystick_acq_clock_fn): signed 64-bit esp_timer
 * microseconds. Negative or backwards values latch clock_fault (sticky) and
 * return false. Transfers are refused once clock_fault is set. */
bool joystick_i2c_adapter_now64(void *ctx, int64_t *now_us);

bool joystick_i2c_adapter_clock_faulted(const joystick_i2c_adapter_t *adapter);

#ifdef __cplusplus
}
#endif

#endif /* JOYSTICK_I2C_ADAPTER_H */
