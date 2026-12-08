/*
 * t06_i2c_hal.h - the narrow hardware boundary used by the T06-D1 adapter.
 *
 * Deliberately contains NO SDK include and no driverlib constant.  The adapter
 * logic above it is therefore pure C and is exercised natively with mock traces
 * (parent review of batch 9, item 4: "use mocked register/time traces ...
 * passing source audit alone is insufficient").
 *
 * A real MSPM0 binding fills these function pointers with thin wrappers over
 * DL_I2C_* calls.  Predicates are used instead of a raw status word so that no
 * SDK bitmask leaks into testable logic.
 *
 * BINDING CONTRACT (every callback):
 *   - finite and non-blocking: returns after a bounded amount of work, never
 *     waits for the bus, never re-enters the adapter or the driver core;
 *   - is_idle() must be false from start_transfer() until the controller has
 *     finished that transfer sequence (successfully or not), so "idle after
 *     start" means "transfer ended";
 *   - abort_flush() requests abort of any in-flight transfer and clears both
 *     FIFOs and the sticky error.  It does not wait for settlement; the adapter
 *     polls is_idle()/is_busy() under its own bounds.  Controller-disable can
 *     clear local status without releasing a physical bus.  T06 therefore
 *     latches a no-retry lockout after every abort; no local idle predicate
 *     re-admits transfers.  A fresh target reset is required.
 *
 * Evidence note: this file is a software boundary.  It asserts nothing about
 * the silicon.
 */
#ifndef T06_I2C_HAL_H
#define T06_I2C_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    /* Controller idle: no transfer sequence in progress. */
    bool (*is_idle)(void *hw);
    /* Bus/controller busy (including a bus held by another party). */
    bool (*is_busy)(void *hw);
    /* Sticky error indication (arbitration loss / peripheral fault). */
    bool (*has_error)(void *hw);

    /* Consume the latched target-NACK indication.  Returns true at most once
     * per latched event and clears it.  Kept separate from has_error because
     * K4 requires ADS1115_BUS_NACK to be distinct from ADS1115_BUS_ERROR, and
     * the pinned SDK does expose DL_I2C_INTERRUPT_CONTROLLER_NACK separately
     * (dl_i2c.h line 255). */
    bool (*take_nack)(void *hw);

    /* Begin one transfer: address is 7-bit right-aligned; the binding adds the
     * R/W bit.  Does not block.  Only called after admission (idle, not busy,
     * no error, RX FIFO empty) and with 1 <= len <= T06_I2C_MAX_LEN. */
    void (*start_transfer)(void *hw, uint8_t addr7, bool read, size_t len);

    bool (*tx_ready)(void *hw);   /* room for another transmit byte */
    void (*tx_byte)(void *hw, uint8_t value);
    bool (*rx_available)(void *hw);
    uint8_t (*rx_byte)(void *hw);

    /* Abort in-flight transfer, clear FIFOs and sticky error; non-blocking. */
    void (*abort_flush)(void *hw);

    void *hw; /* opaque binding state; may be NULL */
} t06_i2c_hal_t;

#endif /* T06_I2C_HAL_H */
