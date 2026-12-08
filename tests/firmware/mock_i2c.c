/* Mock I2C controller for T06-D1 native tests.  Synthetic only. */
#include "mock_i2c.h"

#include <string.h>

void mock_i2c_reset(mock_i2c_t *m)
{
    memset(m, 0, sizeof(*m));
    m->rx_grant = 0xFFFFu;
    m->reg[1] = 0x8583u; /* ADS1115 config reset value, SBAS444E Table 8-3 */
}

#define M(hw) ((mock_i2c_t *)(hw))

static bool m_is_idle(void *hw)
{
    M(hw)->hal_calls++;
    return !M(hw)->never_idle && !M(hw)->open;
}

static bool m_is_busy(void *hw)
{
    M(hw)->hal_calls++;
    return M(hw)->stuck_busy ||
           (M(hw)->busy_after_nack && M(hw)->starts != 0u) || M(hw)->open;
}

static bool m_has_error(void *hw)
{
    M(hw)->hal_calls++;
    return M(hw)->error;
}

static bool m_take_nack(void *hw)
{
    bool n = M(hw)->nack;
    M(hw)->hal_calls++;
    M(hw)->nack = false;
    return n;
}

static void m_start(void *hw, uint8_t addr7, bool read, size_t len)
{
    mock_i2c_t *m = M(hw);
    m->hal_calls++;
    m->starts++;
    m->last_addr7 = addr7;
    m->last_read = read;
    m->last_len = len;
    m->tx_len = 0u;
    m->rx_served = 0u;
    m->open = !(read && m->rx_grant == 0u && !m->hold_open);
    if (m->raise_error || m->nack_and_error) {
        m->error = true;
    }
    if (m->raise_nack || m->nack_and_error || m->addr_absent) {
        m->nack = true;
        m->raise_nack = false;
        if (!m->nack_and_error) {
            m->open = false;
        }
    }
}

static bool m_tx_ready(void *hw)
{
    M(hw)->hal_calls++;
    return !M(hw)->tx_never_ready && M(hw)->tx_len < MOCK_FIFO;
}

static void m_tx_byte(void *hw, uint8_t v)
{
    mock_i2c_t *m = M(hw);
    m->hal_calls++;
    m->tx[m->tx_len++] = v;
    if (m->tx_len == m->last_len) {
        m->ptr = (uint8_t)(m->tx[0] & 3u);
        if (m->tx_len == 3u) {
            uint16_t val = (uint16_t)((m->tx[1] << 8) | m->tx[2]);
            if (m->ptr == 1u) {
                val |= 0x8000u; /* model: conversion completes instantly */
            }
            m->reg[m->ptr] = val;
        }
        m->open = false;
    }
}

static bool m_rx_available(void *hw)
{
    mock_i2c_t *m = M(hw);
    m->hal_calls++;
    if (!m->last_read || m->starts == 0u) {
        return m->stale_endless || m->stale_rx > 0u;
    }
    return m->open && m->rx_served < m->last_len && m->rx_served < m->rx_grant;
}

static uint8_t m_rx_byte(void *hw)
{
    mock_i2c_t *m = M(hw);
    uint16_t r;
    m->hal_calls++;
    if (!m->last_read || m->starts == 0u) {
        if (m->stale_rx > 0u) {
            m->stale_rx--;
        }
        return 0xEEu;
    }
    r = m->reg[m->ptr];
    r = (m->rx_served == 0u) ? (uint16_t)(r >> 8) : (uint16_t)(r & 0xFFu);
    m->rx_served++;
    if (m->rx_served == m->last_len ||
        (m->rx_served >= m->rx_grant && !m->hold_open)) {
        m->open = false;
    }
    return (uint8_t)r;
}

static void m_abort_flush(void *hw)
{
    mock_i2c_t *m = M(hw);
    m->hal_calls++;
    m->flushes++;
    m->open = false;
    m->stale_rx = 0u;
    if (!m->error_sticky) {
        m->error = false;
        m->raise_error = false;
        m->nack_and_error = false;
    }
}

void mock_i2c_bind(mock_i2c_t *m, t06_i2c_hal_t *hal)
{
    hal->is_idle = m_is_idle;
    hal->is_busy = m_is_busy;
    hal->has_error = m_has_error;
    hal->take_nack = m_take_nack;
    hal->start_transfer = m_start;
    hal->tx_ready = m_tx_ready;
    hal->tx_byte = m_tx_byte;
    hal->rx_available = m_rx_available;
    hal->rx_byte = m_rx_byte;
    hal->abort_flush = m_abort_flush;
    hal->hw = m;
}

uint32_t mock_clock_now(void *ctx)
{
    mock_clock_t *c = (mock_clock_t *)ctx;
    uint32_t v = c->now;
    c->now += c->tick_us;
    c->reads++;
    return v;
}
