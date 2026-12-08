/*
 * t06_i2c_mspm0.h - T06 HAL binding state for the MSPM0 I2C controller.
 *
 * Pure C: register access is injected through t06_i2c_raw_t so the software
 * state mapping is natively testable. The DL glue is target/t06_i2c1_dl.c.
 *
 * Pinned semantics (SLAU846E, I2C chapter 25; SDK 2.11.00.07 dl_i2c.h/.c):
 *  - MSR.BUSY "set during an ongoing transaction"; after enable it updates on
 *    "Start condition sending" (Table 25-12 p1337; controller-disabled table
 *    p1346). START latency is therefore not zero: raw !BUSY right after
 *    BURSTRUN does NOT mean done. is_idle() while active requires a LATCHED
 *    end event (RIS MTXDONE/MRXDONE/MNACK/MARBLOST) AND !BUSY.
 *  - MTXDONE/MRXDONE set after last byte (25.2.4.1 p1338, p1340).
 *  - NACK: controller "will automatically send out a stop" (Table 25-5 p1336).
 *    Latched in software until take_nack() consumes it.
 *  - ARBLST -> has_error (Table 25-12). Clock-low timeout is not enabled.
 *  - TX: Fig. 25-15 (p1341) loads MTXFIFO then sets BURSTRUN. The binding
 *    therefore defers the hardware START until all len bytes are queued
 *    (len <= T06_I2C_MAX_LEN 8 <= MTXFIFO depth 8, hw_i2c.h TXFIFOCNT max 8).
 *  - Flush: FIFOCTL TXFLUSH/RXFLUSH, "only ... while the I2C is in IDLE mode"
 *    (25.2.3.13 p1333). The SDK flush functions busy-wait unbounded
 *    (dl_i2c.c:74-90) and are NOT used; flush is begun and finished across
 *    polls. Abort = controller disable (MSR returns to reset state, p1346),
 *    MCTR clear, flush; re-enable only once both FIFOs report empty.
 *    Abort does NOT guarantee a STOP on the wire or bus recovery of a target
 *    holding SDA; that is unimplemented.  The adapter latches bus_unresolved
 *    after any abort and requires a fresh target reset; this binding's local
 *    idle result never clears that lockout.
 */
#ifndef T06_I2C_MSPM0_H
#define T06_I2C_MSPM0_H

#include <stdbool.h>
#include <stdint.h>

#include "t06_i2c_hal.h"

/* Abstract status bits filled by the glue from MSR. */
#define T06_MSR_BUSY   0x1u
#define T06_MSR_BUSBSY 0x2u
/* Abstract latched events filled by the glue from RIS. */
#define T06_EV_TXDONE  0x1u
#define T06_EV_RXDONE  0x2u
#define T06_EV_NACK    0x4u
#define T06_EV_ARBLOST 0x8u
#define T06_EV_ALL     0xFu

typedef struct {
    uint32_t (*msr)(void *reg);                 /* T06_MSR_* */
    uint32_t (*events)(void *reg);              /* T06_EV_* raw, not cleared */
    void (*clear_events)(void *reg, uint32_t ev);
    void (*start)(void *reg, uint8_t addr7, bool read, uint16_t len);
    bool (*txfifo_full)(void *reg);
    bool (*txfifo_empty)(void *reg);
    bool (*rxfifo_empty)(void *reg);
    void (*tx)(void *reg, uint8_t b);
    uint8_t (*rx)(void *reg);
    void (*flush_begin)(void *reg);
    void (*flush_end)(void *reg);
    void (*controller_enable)(void *reg, bool on);
    void (*mctr_clear)(void *reg);
} t06_i2c_raw_t;

typedef struct {
    const t06_i2c_raw_t *raw;
    void *reg;
    bool active;     /* start_transfer called, end not yet observed */
    bool hw_started; /* BURSTRUN issued */
    bool read;
    bool ended;      /* end event latched */
    bool nack;       /* latched until take_nack */
    bool error;      /* latched until abort_flush */
    bool flushing;
    uint8_t addr7;
    uint16_t len;
    uint16_t queued;
} t06_i2c_mspm0_t;

/* Fill hal with callbacks bound to st. Touches no register. */
void t06_i2c_mspm0_bind(t06_i2c_mspm0_t *st, const t06_i2c_raw_t *raw,
                        void *reg, t06_i2c_hal_t *hal);

#endif /* T06_I2C_MSPM0_H */
