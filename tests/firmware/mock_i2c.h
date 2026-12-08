/* Mock I2C controller, minimal ADS1115 register target and mock clock for
 * T06-D1 native tests.  Synthetic: models what a controller could do and
 * proves nothing about MSPM0 silicon or a real ADS1115. */
#ifndef MOCK_I2C_H
#define MOCK_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "t06_i2c_hal.h"

#define MOCK_FIFO 32

typedef struct {
    /* Scripted behaviour */
    bool never_idle;       /* is_idle always false */
    bool stuck_busy;       /* is_busy always true (survives abort_flush) */
    bool busy_after_nack;  /* START makes BUSY persist after a scripted NACK */
    bool raise_error;      /* has_error true after start */
    bool error_sticky;     /* abort_flush does not clear error */
    bool raise_nack;       /* one NACK latched at start_transfer */
    bool nack_and_error;   /* both at once, for precedence */
    bool tx_never_ready;
    bool hold_open;        /* stays non-idle after rx_grant bytes (active) */
    uint32_t rx_grant;     /* bytes the target returns (default 0xFFFF) */
    uint32_t stale_rx;     /* stale RX bytes before any transfer */
    bool stale_endless;    /* RX never drains before start */
    bool addr_absent;      /* target NACKs every address phase */

    /* Minimal ADS1115 target (pointer + 4 registers) */
    uint8_t ptr;
    uint16_t reg[4];

    /* Observed */
    uint8_t last_addr7;
    bool last_read;
    size_t last_len;
    uint32_t starts;
    uint32_t flushes;
    uint32_t hal_calls;    /* any callback */
    uint8_t tx[MOCK_FIFO];
    size_t tx_len;

    /* Internal */
    uint32_t rx_served;
    bool open;
    bool error;
    bool nack;
} mock_i2c_t;

void mock_i2c_reset(mock_i2c_t *m);
void mock_i2c_bind(mock_i2c_t *m, t06_i2c_hal_t *hal);

/* Mock clock. tick_us is added on every read; 0 freezes the clock. */
typedef struct {
    uint32_t now;
    uint32_t tick_us;
    uint32_t reads;
} mock_clock_t;

uint32_t mock_clock_now(void *ctx);

#endif /* MOCK_I2C_H */
