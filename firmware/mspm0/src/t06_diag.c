/*
 * t06_diag.c - see t06_diag.h.  Uses the accepted driver core unchanged.
 */
#include "t06_diag.h"

void t06_diag_proposed_config(t06_diag_cfg_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    /* moduleate.md section 3 frozen profile.  Every value here is a recorded
     * design choice; none has been measured on a module. */
    cfg->addr7 = ADS1115_ADDR_GND; /* PROPOSED: ADDR strapped to GND.  Table 7-2
                                    * gives the encoding; the actual strap is a
                                    * T05 inspection result, not known here. */
    cfg->config.channel = ADS1115_CH_AIN0;
    cfg->config.pga = ADS1115_PGA_4_096V;
    cfg->config.mode = ADS1115_MODE_SINGLE_SHOT;
    cfg->config.rate = ADS1115_DR_128SPS;
    cfg->config.comp_mode = ADS1115_COMP_MODE_TRADITIONAL;
    cfg->config.comp_pol = ADS1115_COMP_POL_ACTIVE_LOW;
    cfg->config.comp_lat = ADS1115_COMP_LAT_NONLATCHING;
    cfg->config.comp_que = ADS1115_COMP_QUE_DISABLE; /* ALERT/RDY unused */
    cfg->budget_us = 0u;
    if (ads1115_conversion_deadline_us(cfg->config.rate, &cfg->budget_us) !=
        ADS1115_OK) {
        cfg->budget_us = 0u; /* leaves the diagnostic refusing to run */
    }
    cfg->hw_config_reviewed = false; /* a human sets this, after review */
}

void t06_diag_init(t06_diag_t *d, const t06_diag_cfg_t *cfg,
                   t06_i2c_adapter_t *adapter, const t06_clock_t *clock)
{
    if (d == NULL) {
        return;
    }
    {
        uint8_t *p = (uint8_t *)d;
        size_t i;
        for (i = 0u; i < sizeof(*d); ++i) {
            p[i] = 0u;
        }
    }
    d->obs.state = T06_DIAG_UNCONFIGURED;
    if (cfg == NULL || adapter == NULL || clock == NULL) {
        return;
    }
    d->cfg = *cfg;
    d->bus_adapter = adapter;
    /* Supported only if the backend says so AND the adapter measures with
     * that same clock; a clock is never faked here. */
    d->obs.clock_supported = clock->supported && clock->now_us != NULL &&
                             adapter->now_us == clock->now_us &&
                             adapter->now_ctx == clock->ctx;
    d->obs.config_reviewed = cfg->hw_config_reviewed;
    d->obs.requested_budget_us = cfg->budget_us;
    d->dev.addr7 = cfg->addr7;
    t06_i2c_bind(adapter, &d->dev.bus);
}

void t06_diag_trigger(t06_diag_t *d)
{
    if (d != NULL) {
        d->trigger = true;
        d->obs.triggered = true;
    }
}

bool t06_diag_is_terminal(t06_diag_state_t s)
{
    return s >= T06_DIAG_DONE || s == T06_DIAG_REFUSED;
}

static t06_diag_state_t t06_fault_for(ads1115_status_t st)
{
    switch (st) {
    case ADS1115_ERR_NACK:
        return T06_DIAG_ABSENT;
    case ADS1115_ERR_BUSY:
        return T06_DIAG_BUSY_FAULT;
    case ADS1115_ERR_CONFIG_MISMATCH:
        return T06_DIAG_CONFIG_FAULT;
    case ADS1115_ERR_CLOCK:
        return T06_DIAG_CLOCK_FAULT;
    case ADS1115_ERR_POLL_LIMIT:
        return T06_DIAG_POLL_FAULT;
    case ADS1115_ERR_TIMEOUT:
        return T06_DIAG_TIMEOUT_FAULT;
    default:
        return T06_DIAG_BUS_FAULT;
    }
}

static void t06_record(t06_diag_t *d, ads1115_status_t st)
{
    d->obs.last_status = st;
    if (d->bus_adapter != NULL) {
        d->obs.last_bus = d->bus_adapter->stats.last_status;
    }
}

t06_diag_state_t t06_diag_step(t06_diag_t *d)
{
    if (d == NULL) {
        return T06_DIAG_UNCONFIGURED;
    }
    d->obs.steps++;

    /* Terminal states are sticky: no retry loop, no false recovery. */
    if (t06_diag_is_terminal(d->obs.state)) {
        return d->obs.state;
    }

    switch (d->obs.state) {
    case T06_DIAG_UNCONFIGURED:
        /* The inert path.  No bus activity whatsoever. */
        if (!d->trigger) {
            return T06_DIAG_UNCONFIGURED; /* waiting for a human */
        }
        if (!d->obs.clock_supported || !d->cfg.hw_config_reviewed ||
            d->bus_adapter == NULL || !d->bus_adapter->ready ||
            d->cfg.budget_us == 0u ||
            d->cfg.budget_us > ADS1115_MAX_TIMEOUT_US) {
            d->obs.state = T06_DIAG_REFUSED;
            return d->obs.state;
        }
        /* Full profile validation before any transfer (K4 / T06). */
        if (ads1115_project_gain_check(&d->cfg.config) != ADS1115_OK ||
            d->cfg.config.mode != ADS1115_MODE_SINGLE_SHOT ||
            (d->cfg.addr7 != ADS1115_ADDR_GND &&
             d->cfg.addr7 != ADS1115_ADDR_VDD &&
             d->cfg.addr7 != ADS1115_ADDR_SDA &&
             d->cfg.addr7 != ADS1115_ADDR_SCL)) {
            d->obs.state = T06_DIAG_REFUSED;
            return d->obs.state;
        }
        d->obs.state = T06_DIAG_ARMED;
        return d->obs.state;

    case T06_DIAG_ARMED:
        d->obs.state = T06_DIAG_PROBE;
        return d->obs.state;

    case T06_DIAG_PROBE: {
        /* One serialized register read establishes that something answers at
         * this address.  The core owns the pointer write and the read. */
        uint16_t raw = 0u;
        ads1115_status_t st =
            ads1115_read_register(&d->dev, ADS1115_REG_CONFIG, &raw);
        t06_record(d, st);
        if (st != ADS1115_OK) {
            d->obs.state = t06_fault_for(st);
            return d->obs.state;
        }
        d->obs.config_readback = raw;
        d->obs.state = T06_DIAG_CONFIGURE;
        return d->obs.state;
    }

    case T06_DIAG_CONFIGURE: {
        uint16_t encoded = 0u;
        uint16_t raw = 0u;
        ads1115_status_t st = ads1115_encode_config(&d->cfg.config, &encoded);
        if (st != ADS1115_OK) {
            t06_record(d, st);
            d->obs.state = T06_DIAG_REFUSED;
            return d->obs.state;
        }
        d->obs.config_written = encoded;
        st = ads1115_write_config(&d->dev, &d->cfg.config);
        t06_record(d, st);
        if (st != ADS1115_OK) {
            d->obs.state = t06_fault_for(st);
            return d->obs.state;
        }
        st = ads1115_verify_config(&d->dev, &d->cfg.config, &raw);
        d->obs.config_readback = raw;
        t06_record(d, st);
        if (st != ADS1115_OK) {
            d->obs.state = t06_fault_for(st);
            return d->obs.state;
        }
        d->obs.state = T06_DIAG_START;
        return d->obs.state;
    }

    case T06_DIAG_START:
        /* The synchronous helper performs checked start, bounded readiness
         * polling and the result read, with the budget starting before the
         * checked start.  ERR_BUSY, ERR_POLL_LIMIT, ERR_CLOCK and ERR_TIMEOUT
         * all land in distinct terminal states. */
        d->obs.state = T06_DIAG_POLL;
        return d->obs.state;

    case T06_DIAG_POLL: {
        uint32_t t0 = 0u;
        uint32_t t1 = 0u;
        int16_t code = 0;
        uint32_t polls = 0u;
        ads1115_status_t st;

        t0 = d->dev.bus.now_us(d->dev.bus.ctx);
        st = ads1115_read_single_shot(&d->dev, &d->cfg.config,
                                      d->cfg.budget_us, &code, &polls);
        t1 = d->dev.bus.now_us(d->dev.bus.ctx);

        /* Requested and observed are recorded separately and never conflated. */
        d->obs.observed_elapsed_us = (uint32_t)(t1 - t0);
        d->obs.polls = polls;
        t06_record(d, st);
        if (st != ADS1115_OK) {
            d->obs.code = 0;
            d->obs.state = t06_fault_for(st);
            return d->obs.state;
        }
        d->obs.code = code;
        d->obs.state = T06_DIAG_RESULT;
        return d->obs.state;
    }

    case T06_DIAG_RESULT: {
        int64_t pv = 0;
        /* Ideal integer arithmetic only.  Not a calibration or accuracy claim,
         * and with no reviewed input arrangement the number describes whatever
         * the pin happened to be at - it qualifies nothing. */
        if (ads1115_code_to_picovolts(d->cfg.config.pga, d->obs.code, &pv) ==
            ADS1115_OK) {
            d->obs.microvolts = (int32_t)(pv / 1000000); /* |pv| < 6.2e12 */
        }
        d->obs.state = T06_DIAG_DONE;
        return d->obs.state;
    }

    default:
        return d->obs.state;
    }
}

t06_diag_state_t t06_diag_run(t06_diag_t *d, uint32_t max_steps)
{
    uint32_t i;
    if (d == NULL) {
        return T06_DIAG_UNCONFIGURED;
    }
    for (i = 0u; i < max_steps; ++i) {
        t06_diag_state_t s = t06_diag_step(d);
        if (t06_diag_is_terminal(s)) {
            return s;
        }
        if (s == T06_DIAG_UNCONFIGURED) {
            return s; /* not triggered: do not spin */
        }
    }
    return d->obs.state;
}

const char *t06_diag_state_name(t06_diag_state_t s)
{
    switch (s) {
    case T06_DIAG_UNCONFIGURED: return "UNCONFIGURED";
    case T06_DIAG_REFUSED:      return "REFUSED";
    case T06_DIAG_ARMED:        return "ARMED";
    case T06_DIAG_PROBE:        return "PROBE";
    case T06_DIAG_CONFIGURE:    return "CONFIGURE";
    case T06_DIAG_START:        return "START";
    case T06_DIAG_POLL:         return "POLL";
    case T06_DIAG_RESULT:       return "RESULT";
    case T06_DIAG_DONE:         return "DONE";
    case T06_DIAG_ABSENT:       return "ABSENT";
    case T06_DIAG_BUS_FAULT:    return "BUS_FAULT";
    case T06_DIAG_CONFIG_FAULT: return "CONFIG_FAULT";
    case T06_DIAG_BUSY_FAULT:   return "BUSY_FAULT";
    case T06_DIAG_CLOCK_FAULT:  return "CLOCK_FAULT";
    case T06_DIAG_POLL_FAULT:   return "POLL_FAULT";
    case T06_DIAG_TIMEOUT_FAULT:return "TIMEOUT_FAULT";
    default:                    return "UNKNOWN";
    }
}
