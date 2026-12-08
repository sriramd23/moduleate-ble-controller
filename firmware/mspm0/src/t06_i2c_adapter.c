/*
 * t06_i2c_adapter.c - bounded K4 bus adapter for the T06-D1 diagnostic.
 *
 * See t06_i2c_adapter.h for the bound and precedence rules.  Pure C over the
 * t06_i2c_hal_t boundary; no SDK include, no global state.
 */
#include "t06_i2c_adapter.h"

/* Internal "keep polling" result; never stored in stats. */
#define T06_WAIT_PENDING ((t06_wait_result_t)99)

typedef enum {
    T06_PRED_ADMIT = 0, /* idle, not busy, RX empty: safe to start */
    T06_PRED_TX,        /* room for a transmit byte */
    T06_PRED_RX,        /* a received byte is available */
    T06_PRED_IDLE       /* transfer sequence finished */
} t06_pred_t;

/* One transaction's shared budget. */
typedef struct {
    uint32_t start_us;
    uint32_t timeout_us;
    uint32_t polls_left;
    uint32_t polls_used;
} t06_budget_t;

static void t06_budget_begin(t06_i2c_adapter_t *ad, t06_budget_t *b,
                             uint32_t polls)
{
    b->start_us = ad->now_us(ad->now_ctx);
    b->timeout_us = ad->cfg.transaction_timeout_us;
    b->polls_left = polls;
    b->polls_used = 0u;
}

/* Spend one poll; GUARD/DEADLINE if a bound is exhausted, else PENDING. */
static t06_wait_result_t t06_budget_spend(t06_i2c_adapter_t *ad, t06_budget_t *b)
{
    if (b->polls_left == 0u) {
        return T06_WAIT_GUARD;
    }
    b->polls_left--;
    b->polls_used++;
    if ((uint32_t)(ad->now_us(ad->now_ctx) - b->start_us) >= b->timeout_us) {
        return T06_WAIT_DEADLINE;
    }
    return T06_WAIT_PENDING;
}

/* One poll: NACK > ERROR > bounds > readiness. */
static t06_wait_result_t t06_poll(t06_i2c_adapter_t *ad, t06_budget_t *b,
                                  t06_pred_t pred)
{
    void *hw = ad->hal.hw;
    t06_wait_result_t r;

    if (b->polls_left == 0u) {
        return T06_WAIT_GUARD;
    }
    if (ad->hal.take_nack(hw)) {
        return T06_WAIT_NACK;
    }
    if (ad->hal.has_error(hw)) {
        return T06_WAIT_ERROR;
    }
    r = t06_budget_spend(ad, b);
    if (r != T06_WAIT_PENDING) {
        return r;
    }
    switch (pred) {
    case T06_PRED_ADMIT:
        if (ad->hal.is_idle(hw) && !ad->hal.is_busy(hw) &&
            !ad->hal.rx_available(hw)) {
            return T06_WAIT_OK;
        }
        return T06_WAIT_PENDING;
    case T06_PRED_TX: {
        bool idle = ad->hal.is_idle(hw); /* sampled before readiness */
        if (ad->hal.tx_ready(hw) && !idle) {
            return T06_WAIT_OK;
        }
        return idle ? T06_WAIT_ENDED : T06_WAIT_PENDING;
    }
    case T06_PRED_RX: {
        bool idle = ad->hal.is_idle(hw); /* sampled before readiness */
        if (ad->hal.rx_available(hw)) {
            return T06_WAIT_OK;
        }
        return idle ? T06_WAIT_ENDED : T06_WAIT_PENDING;
    }
    case T06_PRED_IDLE:
    default:
        return ad->hal.is_idle(hw) ? T06_WAIT_OK : T06_WAIT_PENDING;
    }
}

static t06_wait_result_t t06_wait(t06_i2c_adapter_t *ad, t06_budget_t *b,
                                  t06_pred_t pred)
{
    t06_wait_result_t r;
    do {
        r = t06_poll(ad, b, pred); /* each call spends a poll or returns */
    } while (r == T06_WAIT_PENDING);
    return r;
}

/* Bounded local cleanup with its own budget.  An abort always latches the
 * physical-recovery lockout: disabling I2C resets local MSR status (TRM
 * 25.2.5/Table 25-14), which cannot prove a STOP occurred or that SDA/SCL
 * were released.  The polling below only drains/settles controller-local
 * state; it never clears bus_unresolved. */
static void t06_cleanup(t06_i2c_adapter_t *ad)
{
    void *hw = ad->hal.hw;
    t06_budget_t b;

    ad->bus_unresolved = true;
    ad->stats.recovery_lockouts++;
    ad->hal.abort_flush(hw);
    (void)ad->hal.take_nack(hw); /* drop a latched flag so it cannot leak */
    t06_budget_begin(ad, &b, ad->cfg.cleanup_iterations);
    while (t06_budget_spend(ad, &b) == T06_WAIT_PENDING) {
        if (ad->hal.rx_available(hw)) {
            (void)ad->hal.rx_byte(hw);
            continue;
        }
        if (ad->hal.is_idle(hw) && !ad->hal.is_busy(hw) &&
            !ad->hal.has_error(hw)) {
            return;
        }
    }
    ad->stats.cleanup_incomplete++;
}

/* Admission: clear stale state, then require a settled controller.  Runs
 * inside the transaction budget.  Never calls start_transfer. */
static t06_wait_result_t t06_admit(t06_i2c_adapter_t *ad, t06_budget_t *b)
{
    void *hw = ad->hal.hw;
    bool stale = false;
    t06_wait_result_t r;

    if (ad->bus_unresolved) {
        return T06_WAIT_ERROR; /* no local-status retry after an abort */
    }
    if (ad->hal.take_nack(hw)) {
        stale = true;
    }
    if (ad->hal.has_error(hw)) {
        stale = true;
    }
    while (ad->hal.rx_available(hw)) {
        r = t06_budget_spend(ad, b);
        if (r != T06_WAIT_PENDING) {
            return r; /* drain exhausted: do not proceed */
        }
        (void)ad->hal.rx_byte(hw);
        stale = true;
    }
    if (stale) {
        t06_cleanup(ad);
        ad->stats.stale_flushes++;
        return T06_WAIT_ERROR; /* a prior unknown transfer is not recoverable */
    }
    return t06_wait(ad, b, T06_PRED_ADMIT);
}

static ads1115_bus_status_t t06_map_wait(t06_wait_result_t r)
{
    switch (r) {
    case T06_WAIT_OK:
        return ADS1115_BUS_OK;
    case T06_WAIT_NACK:
        return ADS1115_BUS_NACK;
    case T06_WAIT_ENDED:
        return ADS1115_BUS_SHORT;
    case T06_WAIT_DEADLINE:
    case T06_WAIT_GUARD:
        return ADS1115_BUS_TIMEOUT;
    case T06_WAIT_ERROR:
    case T06_WAIT_REJECTED:
    default:
        return ADS1115_BUS_ERROR;
    }
}

/* The I2C binding documents automatic STOP on NACK.  Give BUSY a bounded
 * opportunity to clear before disabling the controller, without changing the
 * NACK classification already observed.  This is only a local controller
 * observation; t06_cleanup still latches the physical-recovery lockout. */
static void t06_wait_nack_stop(t06_i2c_adapter_t *ad, t06_budget_t *b)
{
    while (t06_budget_spend(ad, b) == T06_WAIT_PENDING) {
        if (!ad->hal.is_busy(ad->hal.hw)) {
            return;
        }
    }
}

static ads1115_bus_status_t t06_finish(t06_i2c_adapter_t *ad,
                                       t06_budget_t *b,
                                       t06_wait_result_t wait, bool started)
{
    ads1115_bus_status_t status = t06_map_wait(wait);

    if (started && wait == T06_WAIT_NACK) {
        t06_wait_nack_stop(ad, b);
    }
    ad->stats.last_wait = wait;
    ad->stats.last_status = status;
    ad->stats.polls = b->polls_used;
    ad->stats.last_observed_us = (uint32_t)(ad->now_us(ad->now_ctx) - b->start_us);
    switch (wait) {
    case T06_WAIT_NACK:
        ad->stats.nacks++;
        break;
    case T06_WAIT_ERROR:
        ad->stats.errors++;
        break;
    case T06_WAIT_ENDED:
        ad->stats.short_transfers++;
        break;
    case T06_WAIT_GUARD:
        ad->stats.guard_trips++;
        break;
    case T06_WAIT_DEADLINE:
        ad->stats.deadline_trips++;
        break;
    default:
        break;
    }
    if (!started && wait != T06_WAIT_OK) {
        ad->stats.rejected++;
    }
    if (started && wait != T06_WAIT_OK) {
        t06_cleanup(ad);
    }
    return status;
}

bool t06_i2c_adapter_init(t06_i2c_adapter_t *ad, const t06_i2c_hal_t *hal,
                          const t06_i2c_cfg_t *cfg,
                          uint32_t (*now_us)(void *ctx), void *now_ctx)
{
    if (ad == NULL) {
        return false;
    }
    {
        uint8_t *p = (uint8_t *)ad;
        size_t i;
        for (i = 0u; i < sizeof(*ad); ++i) {
            p[i] = 0u;
        }
    }
    if (hal == NULL || cfg == NULL || now_us == NULL) {
        return false;
    }
    if (hal->is_idle == NULL || hal->is_busy == NULL || hal->has_error == NULL ||
        hal->take_nack == NULL || hal->start_transfer == NULL ||
        hal->tx_ready == NULL || hal->tx_byte == NULL ||
        hal->rx_available == NULL || hal->rx_byte == NULL ||
        hal->abort_flush == NULL) {
        return false;
    }
    if (cfg->transaction_timeout_us == 0u || cfg->max_iterations == 0u ||
        cfg->cleanup_iterations == 0u) {
        return false;
    }
    if (cfg->transaction_timeout_us >= 0x80000000u) {
        return false; /* K4: no interval may reach 2^31 us */
    }
    ad->hal = *hal;
    ad->cfg = *cfg;
    ad->now_us = now_us;
    ad->now_ctx = now_ctx;
    ad->ready = true;
    return true;
}

/* Arguments are validated before any HAL or clock call. */
static bool t06_args_ok(const t06_i2c_adapter_t *ad, uint8_t addr7,
                        const void *data, size_t len)
{
    return ad != NULL && ad->ready && addr7 <= 0x7Fu && data != NULL &&
           len >= 1u && len <= T06_I2C_MAX_LEN;
}

ads1115_bus_status_t t06_i2c_write(void *ctx, uint8_t addr7,
                                   const uint8_t *data, size_t len)
{
    t06_i2c_adapter_t *ad = (t06_i2c_adapter_t *)ctx;
    t06_budget_t b;
    t06_wait_result_t w;
    size_t sent = 0u;

    if (!t06_args_ok(ad, addr7, data, len)) {
        if (ad != NULL) {
            ad->stats.rejected++;
        }
        return ADS1115_BUS_ERROR; /* inert: no bus or clock activity */
    }
    t06_budget_begin(ad, &b, ad->cfg.max_iterations);
    w = t06_admit(ad, &b);
    if (w != T06_WAIT_OK) {
        return t06_finish(ad, &b, w, false);
    }
    ad->stats.transfers++;
    ad->hal.start_transfer(ad->hal.hw, addr7, false, len);
    while (sent < len) {
        w = t06_wait(ad, &b, T06_PRED_TX);
        if (w != T06_WAIT_OK) {
            return t06_finish(ad, &b, w, true);
        }
        ad->hal.tx_byte(ad->hal.hw, data[sent]);
        sent++;
    }
    w = t06_wait(ad, &b, T06_PRED_IDLE);
    return t06_finish(ad, &b, w, true);
}

ads1115_bus_status_t t06_i2c_read(void *ctx, uint8_t addr7, uint8_t *data,
                                  size_t len)
{
    t06_i2c_adapter_t *ad = (t06_i2c_adapter_t *)ctx;
    t06_budget_t b;
    t06_wait_result_t w;
    ads1115_bus_status_t s;
    size_t got = 0u;
    size_t i;

    if (!t06_args_ok(ad, addr7, data, len)) {
        if (ad != NULL) {
            ad->stats.rejected++;
        }
        return ADS1115_BUS_ERROR;
    }
    for (i = 0u; i < len; ++i) {
        data[i] = 0u;
    }
    t06_budget_begin(ad, &b, ad->cfg.max_iterations);
    w = t06_admit(ad, &b);
    if (w != T06_WAIT_OK) {
        return t06_finish(ad, &b, w, false);
    }
    ad->stats.transfers++;
    ad->hal.start_transfer(ad->hal.hw, addr7, true, len);
    while (got < len) {
        w = t06_wait(ad, &b, T06_PRED_RX);
        if (w != T06_WAIT_OK) {
            break;
        }
        data[got] = ad->hal.rx_byte(ad->hal.hw);
        got++;
    }
    if (w == T06_WAIT_OK) {
        w = t06_wait(ad, &b, T06_PRED_IDLE);
    }
    s = t06_finish(ad, &b, w, true);
    if (s != ADS1115_BUS_OK) {
        for (i = 0u; i < len; ++i) {
            data[i] = 0u; /* a failed read never leaves plausible data */
        }
    }
    return s;
}

static uint32_t t06_bus_now_us(void *ctx)
{
    t06_i2c_adapter_t *ad = (t06_i2c_adapter_t *)ctx;
    return ad->now_us(ad->now_ctx);
}

void t06_i2c_bind(t06_i2c_adapter_t *ad, ads1115_bus_t *bus)
{
    if (ad == NULL || bus == NULL) {
        return;
    }
    bus->write = t06_i2c_write;
    bus->read = t06_i2c_read;
    bus->now_us = t06_bus_now_us;
    bus->yield = NULL; /* permitted by K4; nothing useful to do while waiting */
    bus->ctx = ad;
}
