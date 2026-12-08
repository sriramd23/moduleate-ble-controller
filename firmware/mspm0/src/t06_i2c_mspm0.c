/*
 * t06_i2c_mspm0.c - software state mapping for the MSPM0 I2C HAL binding.
 * See t06_i2c_mspm0.h for pinned semantics. Every callback does a bounded
 * number of register operations and never waits.
 */
#include "t06_i2c_mspm0.h"

#include <stddef.h>

static void t06m_latch(t06_i2c_mspm0_t *s)
{
    uint32_t ev = s->raw->events(s->reg) & T06_EV_ALL;
    if (ev == 0u) {
        return;
    }
    s->raw->clear_events(s->reg, ev);
    if (!s->active) {
        return; /* stale event outside a transfer: discarded */
    }
    if ((ev & T06_EV_NACK) != 0u) {
        s->nack = true;
        s->ended = true;
    }
    if ((ev & T06_EV_ARBLOST) != 0u) {
        s->error = true;
        s->ended = true;
    }
    if ((ev & (T06_EV_TXDONE | T06_EV_RXDONE)) != 0u && s->hw_started) {
        s->ended = true;
    }
}

/* Finish a pending flush once both FIFOs report empty. One check per call. */
static void t06m_service_flush(t06_i2c_mspm0_t *s)
{
    if (s->flushing && s->raw->txfifo_empty(s->reg) &&
        s->raw->rxfifo_empty(s->reg)) {
        s->raw->flush_end(s->reg);
        s->raw->clear_events(s->reg, T06_EV_ALL);
        s->raw->controller_enable(s->reg, true);
        s->flushing = false;
    }
}

static bool t06m_is_idle(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    bool busy;

    t06m_service_flush(s);
    if (s->flushing) {
        return false;
    }
    t06m_latch(s);
    busy = (s->raw->msr(s->reg) & T06_MSR_BUSY) != 0u;
    if (!s->active) {
        return !busy;
    }
    if (!s->hw_started || !s->ended || busy) {
        return false; /* raw !BUSY before a latched end is not "done" */
    }
    s->active = false;
    return true;
}

static bool t06m_is_busy(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    t06m_service_flush(s);
    if (s->flushing) {
        return true;
    }
    return (s->raw->msr(s->reg) & (T06_MSR_BUSY | T06_MSR_BUSBSY)) != 0u;
}

static bool t06m_has_error(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    t06m_latch(s);
    return s->error;
}

static bool t06m_take_nack(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    t06m_latch(s);
    if (s->nack) {
        s->nack = false;
        return true;
    }
    return false;
}

static void t06m_start(void *hw, uint8_t addr7, bool read, size_t len)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    if (s->active || s->flushing || addr7 > 0x7Fu || len == 0u || len > 8u) {
        s->error = true; /* contract violation: surfaces as ERROR, no start */
        return;
    }
    s->raw->clear_events(s->reg, T06_EV_ALL);
    s->active = true;
    s->ended = false;
    s->nack = false;
    s->read = read;
    s->addr7 = addr7;
    s->len = (uint16_t)len;
    s->queued = 0u;
    s->hw_started = false;
    if (read) {
        s->raw->start(s->reg, addr7, true, s->len);
        s->hw_started = true;
    }
}

static bool t06m_tx_ready(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    return s->active && !s->read && !s->hw_started && s->queued < s->len &&
           !s->raw->txfifo_full(s->reg);
}

static void t06m_tx_byte(void *hw, uint8_t value)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    if (!t06m_tx_ready(hw)) {
        s->error = true;
        return;
    }
    s->raw->tx(s->reg, value);
    s->queued++;
    if (s->queued == s->len) {
        s->raw->start(s->reg, s->addr7, false, s->len);
        s->hw_started = true;
    }
}

static bool t06m_rx_available(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    return !s->flushing && !s->raw->rxfifo_empty(s->reg);
}

static uint8_t t06m_rx_byte(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    return s->raw->rx(s->reg);
}

static void t06m_abort_flush(void *hw)
{
    t06_i2c_mspm0_t *s = (t06_i2c_mspm0_t *)hw;
    s->raw->controller_enable(s->reg, false);
    s->raw->mctr_clear(s->reg);
    s->raw->clear_events(s->reg, T06_EV_ALL);
    s->raw->flush_begin(s->reg);
    s->flushing = true;
    s->active = false;
    s->hw_started = false;
    s->ended = false;
    s->nack = false;
    s->error = false;
    s->queued = 0u;
    s->len = 0u;
}

void t06_i2c_mspm0_bind(t06_i2c_mspm0_t *st, const t06_i2c_raw_t *raw,
                        void *reg, t06_i2c_hal_t *hal)
{
    if (st == NULL || raw == NULL || hal == NULL) {
        return;
    }
    st->raw = raw;
    st->reg = reg;
    st->active = false;
    st->hw_started = false;
    st->read = false;
    st->ended = false;
    st->nack = false;
    st->error = false;
    st->flushing = false;
    st->addr7 = 0u;
    st->len = 0u;
    st->queued = 0u;
    hal->is_idle = t06m_is_idle;
    hal->is_busy = t06m_is_busy;
    hal->has_error = t06m_has_error;
    hal->take_nack = t06m_take_nack;
    hal->start_transfer = t06m_start;
    hal->tx_ready = t06m_tx_ready;
    hal->tx_byte = t06m_tx_byte;
    hal->rx_available = t06m_rx_available;
    hal->rx_byte = t06m_rx_byte;
    hal->abort_flush = t06m_abort_flush;
    hal->hw = st;
}
