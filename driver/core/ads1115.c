/*
 * ads1115.c - portable ADS1115 register/conversion core.
 *
 * Task T02.  Contract K4.  Source lock: TI SBAS444E (MAY 2009 - REVISED
 * DECEMBER 2024).  See driver/include/ads1115.h for the full source and
 * scope declaration.
 *
 * This file must remain free of: MCU SDK includes, dynamic allocation,
 * pin numbers, power control, bus recovery and unbounded retry loops.
 */

#include "ads1115.h"

/* ------------------------------------------------------------------ */
/* Field positions - SBAS444E Figure 8-5                               */
/* ------------------------------------------------------------------ */

#define CFG_OS_SHIFT 15
#define CFG_MUX_SHIFT 12
#define CFG_PGA_SHIFT 9
#define CFG_MODE_SHIFT 8
#define CFG_DR_SHIFT 5
#define CFG_COMP_MODE_SHIFT 4
#define CFG_COMP_POL_SHIFT 3
#define CFG_COMP_LAT_SHIFT 2
#define CFG_COMP_QUE_SHIFT 0

#define CFG_OS_MASK 0x8000u
#define CFG_MUX_MASK 0x7000u
#define CFG_PGA_MASK 0x0E00u
#define CFG_MODE_MASK 0x0100u
#define CFG_DR_MASK 0x00E0u
#define CFG_COMP_MODE_MASK 0x0010u
#define CFG_COMP_POL_MASK 0x0008u
#define CFG_COMP_LAT_MASK 0x0004u
#define CFG_COMP_QUE_MASK 0x0003u

/* Table 8-3: single-ended MUX encodings are 100b..111b for AIN0..AIN3. */
#define MUX_SINGLE_ENDED_BASE 4u

/* Address Pointer register: bits 7:2 RESERVED, always written 000000b
 * (Table 8-1). */
#define POINTER_RESERVED_MASK 0x03u

/* ------------------------------------------------------------------ */
/* Internal helpers                                                    */
/* ------------------------------------------------------------------ */

static ads1115_status_t map_bus(ads1115_bus_status_t status)
{
    /* Fail-closed: an adapter returning an undefined value is treated as a
     * bus fault, never as success. */
    switch (status) {
    case ADS1115_BUS_OK:
        return ADS1115_OK;
    case ADS1115_BUS_NACK:
        return ADS1115_ERR_NACK;
    case ADS1115_BUS_SHORT:
        return ADS1115_ERR_SHORT_TRANSFER;
    case ADS1115_BUS_ERROR:
    case ADS1115_BUS_TIMEOUT:
        return ADS1115_ERR_BUS;
    default:
        return ADS1115_ERR_BUS;
    }
}

/* A complete adapter vtable is required for every operation, including those
 * that do not currently consult the clock.  The contract is "the adapter
 * supplies transfers and a monotonic clock"; accepting a partial vtable would
 * let a later bounded call fail deep inside a run instead of at setup. */
static ads1115_status_t validate_dev(const ads1115_dev_t *dev)
{
    if (dev == NULL || dev->bus.write == NULL || dev->bus.read == NULL ||
        dev->bus.now_us == NULL) {
        return ADS1115_ERR_ARG;
    }
    if (dev->addr7 > 0x7Fu) {
        return ADS1115_ERR_ARG; /* not a 7-bit address at all */
    }
    if (dev->addr7 < ADS1115_ADDR_GND || dev->addr7 > ADS1115_ADDR_SCL) {
        /* Legal 7-bit address, but Table 7-2 enumerates exactly four
         * addresses an ADS111x can occupy.  Anything else cannot be this
         * part, so refuse rather than transact with an unknown device. */
        return ADS1115_ERR_UNSUPPORTED;
    }
    return ADS1115_OK;
}

static bool config_fields_in_range(const ads1115_config_t *cfg)
{
    return cfg->channel >= ADS1115_CH_AIN0 && cfg->channel <= ADS1115_CH_AIN3 &&
           cfg->pga >= ADS1115_PGA_6_144V && cfg->pga <= ADS1115_PGA_0_256V &&
           (cfg->mode == ADS1115_MODE_CONTINUOUS ||
            cfg->mode == ADS1115_MODE_SINGLE_SHOT) &&
           cfg->rate >= ADS1115_DR_8SPS && cfg->rate <= ADS1115_DR_860SPS &&
           (cfg->comp_mode == ADS1115_COMP_MODE_TRADITIONAL ||
            cfg->comp_mode == ADS1115_COMP_MODE_WINDOW) &&
           (cfg->comp_pol == ADS1115_COMP_POL_ACTIVE_LOW ||
            cfg->comp_pol == ADS1115_COMP_POL_ACTIVE_HIGH) &&
           (cfg->comp_lat == ADS1115_COMP_LAT_NONLATCHING ||
            cfg->comp_lat == ADS1115_COMP_LAT_LATCHING) &&
           cfg->comp_que >= ADS1115_COMP_QUE_1 &&
           cfg->comp_que <= ADS1115_COMP_QUE_DISABLE;
}

static void config_zero(ads1115_config_t *cfg)
{
    cfg->channel = ADS1115_CH_AIN0;
    cfg->pga = ADS1115_PGA_6_144V;
    cfg->mode = ADS1115_MODE_CONTINUOUS;
    cfg->rate = ADS1115_DR_8SPS;
    cfg->comp_mode = ADS1115_COMP_MODE_TRADITIONAL;
    cfg->comp_pol = ADS1115_COMP_POL_ACTIVE_LOW;
    cfg->comp_lat = ADS1115_COMP_LAT_NONLATCHING;
    cfg->comp_que = ADS1115_COMP_QUE_1;
}

/* ------------------------------------------------------------------ */
/* Status names                                                        */
/* ------------------------------------------------------------------ */

const char *ads1115_status_name(ads1115_status_t status)
{
    switch (status) {
    case ADS1115_OK:
        return "OK";
    case ADS1115_ERR_ARG:
        return "ERR_ARG";
    case ADS1115_ERR_UNSUPPORTED:
        return "ERR_UNSUPPORTED";
    case ADS1115_ERR_NACK:
        return "ERR_NACK";
    case ADS1115_ERR_SHORT_TRANSFER:
        return "ERR_SHORT_TRANSFER";
    case ADS1115_ERR_BUS:
        return "ERR_BUS";
    case ADS1115_ERR_TIMEOUT:
        return "ERR_TIMEOUT";
    case ADS1115_ERR_CONFIG_MISMATCH:
        return "ERR_CONFIG_MISMATCH";
    case ADS1115_ERR_CLOCK:
        return "ERR_CLOCK";
    case ADS1115_ERR_POLL_LIMIT:
        return "ERR_POLL_LIMIT";
    case ADS1115_ERR_BUSY:
        return "ERR_BUSY";
    default:
        return "ERR_UNKNOWN";
    }
}

/* ------------------------------------------------------------------ */
/* Project gain policy only                                            */
/* ------------------------------------------------------------------ */

ads1115_status_t ads1115_project_gain_check(const ads1115_config_t *cfg)
{
    if (cfg == NULL) {
        return ADS1115_ERR_ARG;
    }
    if (!config_fields_in_range(cfg)) {
        return ADS1115_ERR_ARG;
    }
    /* moduleate.md section 3 freezes the full-scale range at +-4.096 V and
     * calls other gain combinations extensions.  Data rate is NOT restricted
     * here: section 6 requires all eight rate settings to be exercised during
     * qualification, and both single-shot and continuous mode are needed for
     * that work. */
    if (cfg->pga != ADS1115_PGA_4_096V) {
        return ADS1115_ERR_UNSUPPORTED;
    }
    return ADS1115_OK;
}

/* ------------------------------------------------------------------ */
/* Pure encoding / decoding                                            */
/* ------------------------------------------------------------------ */

ads1115_status_t ads1115_encode_config(const ads1115_config_t *cfg,
                                       uint16_t *out)
{
    uint16_t raw;

    if (out == NULL) {
        return ADS1115_ERR_ARG;
    }
    *out = 0u;
    if (cfg == NULL || !config_fields_in_range(cfg)) {
        return ADS1115_ERR_ARG;
    }

    /* OS (bit 15) is left 0 here: this encodes a configuration, not a
     * conversion start.  ads1115_start_single_shot() sets it explicitly. */
    raw = 0u;
    raw |= (uint16_t)(((uint16_t)cfg->channel + MUX_SINGLE_ENDED_BASE)
                      << CFG_MUX_SHIFT);
    raw |= (uint16_t)((uint16_t)cfg->pga << CFG_PGA_SHIFT);
    raw |= (uint16_t)((uint16_t)cfg->mode << CFG_MODE_SHIFT);
    raw |= (uint16_t)((uint16_t)cfg->rate << CFG_DR_SHIFT);
    raw |= (uint16_t)((uint16_t)cfg->comp_mode << CFG_COMP_MODE_SHIFT);
    raw |= (uint16_t)((uint16_t)cfg->comp_pol << CFG_COMP_POL_SHIFT);
    raw |= (uint16_t)((uint16_t)cfg->comp_lat << CFG_COMP_LAT_SHIFT);
    raw |= (uint16_t)((uint16_t)cfg->comp_que << CFG_COMP_QUE_SHIFT);

    *out = raw;
    return ADS1115_OK;
}

ads1115_status_t ads1115_decode_config(uint16_t raw, ads1115_config_t *cfg)
{
    uint16_t mux;
    uint16_t pga;

    if (cfg == NULL) {
        return ADS1115_ERR_ARG;
    }
    config_zero(cfg);

    mux = (uint16_t)((raw & CFG_MUX_MASK) >> CFG_MUX_SHIFT);
    if (mux < MUX_SINGLE_ENDED_BASE) {
        /* 000b..011b are differential pairs (Table 8-3), which this core
         * does not represent.  Reported, never silently coerced. */
        return ADS1115_ERR_UNSUPPORTED;
    }
    pga = (uint16_t)((raw & CFG_PGA_MASK) >> CFG_PGA_SHIFT);
    if (pga > (uint16_t)ADS1115_PGA_0_256V) {
        /* 110b and 111b are also +-0.256 V but are duplicate encodings; the
         * enum offers exactly one encoding per setting so that a readback
         * comparison is unambiguous. */
        return ADS1115_ERR_UNSUPPORTED;
    }

    cfg->channel = (ads1115_channel_t)(mux - MUX_SINGLE_ENDED_BASE);
    cfg->pga = (ads1115_pga_t)pga;
    cfg->mode = (ads1115_mode_t)((raw & CFG_MODE_MASK) >> CFG_MODE_SHIFT);
    cfg->rate = (ads1115_rate_t)((raw & CFG_DR_MASK) >> CFG_DR_SHIFT);
    cfg->comp_mode =
        (ads1115_comp_mode_t)((raw & CFG_COMP_MODE_MASK) >> CFG_COMP_MODE_SHIFT);
    cfg->comp_pol =
        (ads1115_comp_pol_t)((raw & CFG_COMP_POL_MASK) >> CFG_COMP_POL_SHIFT);
    cfg->comp_lat =
        (ads1115_comp_lat_t)((raw & CFG_COMP_LAT_MASK) >> CFG_COMP_LAT_SHIFT);
    cfg->comp_que =
        (ads1115_comp_que_t)((raw & CFG_COMP_QUE_MASK) >> CFG_COMP_QUE_SHIFT);
    return ADS1115_OK;
}

ads1115_status_t ads1115_decode_conversion(uint16_t raw, int16_t *code)
{
    if (code == NULL) {
        return ADS1115_ERR_ARG;
    }
    /* SBAS444E section 7.5.4: binary two's complement.  Converting a
     * uint16_t above 32767 directly to int16_t is implementation-defined
     * before C23, so the negative half is computed in int32_t first. */
    if ((raw & 0x8000u) != 0u) {
        *code = (int16_t)((int32_t)raw - 65536);
    } else {
        *code = (int16_t)raw;
    }
    return ADS1115_OK;
}

ads1115_status_t ads1115_lsb_picovolts(ads1115_pga_t pga, int32_t *lsb_pv)
{
    /* FSR / 2^15, FSR from Table 8-3.  Picovolts because +-0.256 V yields
     * 7.8125 uV, which is not an integer number of nanovolts.  Values:
     *   6.144 V / 32768 = 187.5   uV = 187500000 pV
     *   4.096 V / 32768 = 125     uV = 125000000 pV
     *   2.048 V / 32768 =  62.5   uV =  62500000 pV
     *   1.024 V / 32768 =  31.25  uV =  31250000 pV
     *   0.512 V / 32768 =  15.625 uV =  15625000 pV
     *   0.256 V / 32768 =   7.8125 uV =  7812500 pV
     * All fit in int32_t (max 187500000 < 2147483647). */
    static const int32_t table[6] = {187500000, 125000000, 62500000,
                                     31250000,  15625000,  7812500};
    if (lsb_pv == NULL) {
        return ADS1115_ERR_ARG;
    }
    *lsb_pv = 0;
    if (pga < ADS1115_PGA_6_144V || pga > ADS1115_PGA_0_256V) {
        return ADS1115_ERR_ARG;
    }
    *lsb_pv = table[(int)pga];
    return ADS1115_OK;
}

ads1115_status_t ads1115_code_to_picovolts(ads1115_pga_t pga, int16_t code,
                                           int64_t *pv)
{
    int32_t lsb_pv;
    ads1115_status_t status;

    if (pv == NULL) {
        return ADS1115_ERR_ARG;
    }
    *pv = 0;
    status = ads1115_lsb_picovolts(pga, &lsb_pv);
    if (status != ADS1115_OK) {
        return status;
    }
    /* |code| <= 32768 and lsb_pv <= 187500000, so the product is at most
     * 6.144e12, well inside int64_t. */
    *pv = (int64_t)code * (int64_t)lsb_pv;
    return ADS1115_OK;
}

ads1115_status_t ads1115_rate_sps(ads1115_rate_t rate, uint16_t *sps)
{
    /* Table 8-3, DR[2:0]. */
    static const uint16_t table[8] = {8, 16, 32, 64, 128, 250, 475, 860};
    if (sps == NULL) {
        return ADS1115_ERR_ARG;
    }
    *sps = 0u;
    if (rate < ADS1115_DR_8SPS || rate > ADS1115_DR_860SPS) {
        return ADS1115_ERR_ARG;
    }
    *sps = table[(int)rate];
    return ADS1115_OK;
}

ads1115_status_t ads1115_conversion_deadline_us(ads1115_rate_t rate,
                                                uint32_t *deadline_us)
{
    uint16_t sps;
    ads1115_status_t status;
    uint32_t two_periods_us;

    if (deadline_us == NULL) {
        return ADS1115_ERR_ARG;
    }
    *deadline_us = 0u;
    status = ads1115_rate_sps(rate, &sps);
    if (status != ADS1115_OK) {
        return status;
    }
    /* 2 / rate seconds, in microseconds, rounded UP so the deadline is never
     * shorter than the project formula intends (475 SPS is not an exact
     * divisor).  Then + 10 ms.  moduleate.md section 4 / contract K6. */
    two_periods_us = (2000000u + (uint32_t)sps - 1u) / (uint32_t)sps;
    *deadline_us = two_periods_us + 10000u;
    return ADS1115_OK;
}

/* ------------------------------------------------------------------ */
/* Register access                                                     */
/* ------------------------------------------------------------------ */

ads1115_status_t ads1115_write_register(const ads1115_dev_t *dev,
                                        ads1115_reg_t reg, uint16_t value)
{
    uint8_t frame[3];
    ads1115_status_t status;

    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }
    if (reg < ADS1115_REG_CONVERSION || reg > ADS1115_REG_HI_THRESH) {
        return ADS1115_ERR_ARG;
    }
    if (reg == ADS1115_REG_CONVERSION) {
        return ADS1115_ERR_UNSUPPORTED; /* SBAS444E Table 8-2: read only */
    }
    /* Section 7.5.2.1: address+W, Address Pointer byte, then the register
     * bytes most significant first. */
    frame[0] = (uint8_t)((uint8_t)reg & POINTER_RESERVED_MASK);
    frame[1] = (uint8_t)((value >> 8) & 0xFFu);
    frame[2] = (uint8_t)(value & 0xFFu);
    return map_bus(dev->bus.write(dev->bus.ctx, dev->addr7, frame, 3u));
}

ads1115_status_t ads1115_read_register(const ads1115_dev_t *dev,
                                       ads1115_reg_t reg, uint16_t *value)
{
    uint8_t pointer;
    uint8_t data[2];
    ads1115_status_t status;

    if (value == NULL) {
        return ADS1115_ERR_ARG;
    }
    *value = 0u;
    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }
    if (reg < ADS1115_REG_CONVERSION || reg > ADS1115_REG_HI_THRESH) {
        return ADS1115_ERR_ARG;
    }

    pointer = (uint8_t)((uint8_t)reg & POINTER_RESERVED_MASK);
    status = map_bus(dev->bus.write(dev->bus.ctx, dev->addr7, &pointer, 1u));
    if (status != ADS1115_OK) {
        return status;
    }
    /* Section 7.5.2.2: the target transmits the most significant byte first. */
    data[0] = 0u;
    data[1] = 0u;
    status = map_bus(dev->bus.read(dev->bus.ctx, dev->addr7, data, 2u));
    if (status != ADS1115_OK) {
        return status;
    }
    *value = (uint16_t)(((uint16_t)data[0] << 8) | (uint16_t)data[1]);
    return ADS1115_OK;
}

/* ------------------------------------------------------------------ */
/* Operations                                                          */
/* ------------------------------------------------------------------ */

ads1115_status_t ads1115_write_config(const ads1115_dev_t *dev,
                                      const ads1115_config_t *cfg)
{
    uint16_t raw;
    ads1115_status_t status;

    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }
    status = ads1115_encode_config(cfg, &raw);
    if (status != ADS1115_OK) {
        return status;
    }
    return ads1115_write_register(dev, ADS1115_REG_CONFIG, raw);
}

ads1115_status_t ads1115_verify_config(const ads1115_dev_t *dev,
                                       const ads1115_config_t *cfg,
                                       uint16_t *raw_out)
{
    uint16_t expected;
    uint16_t actual;
    ads1115_status_t status;

    if (raw_out != NULL) {
        *raw_out = 0u;
    }
    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }
    status = ads1115_encode_config(cfg, &expected);
    if (status != ADS1115_OK) {
        return status;
    }
    status = ads1115_read_register(dev, ADS1115_REG_CONFIG, &actual);
    if (status != ADS1115_OK) {
        return status;
    }
    if (raw_out != NULL) {
        /* Always surface the bytes actually read, so a mismatch can be
         * investigated from the record rather than re-run. */
        *raw_out = actual;
    }
    if ((actual & ADS1115_CONFIG_STABLE_MASK) !=
        (expected & ADS1115_CONFIG_STABLE_MASK)) {
        return ADS1115_ERR_CONFIG_MISMATCH;
    }
    return ADS1115_OK;
}

ads1115_status_t ads1115_start_single_shot(const ads1115_dev_t *dev,
                                           const ads1115_config_t *cfg)
{
    uint16_t raw;
    uint16_t current;
    ads1115_status_t status;

    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }
    status = ads1115_encode_config(cfg, &raw);
    if (status != ADS1115_OK) {
        return status;
    }
    if (cfg->mode != ADS1115_MODE_SINGLE_SHOT) {
        /* Section 7.4.2.1: OS starts a conversion only from the power-down
         * state, which is the single-shot mode.  Refuse rather than write a
         * bit that would have no defined single-shot meaning. */
        return ADS1115_ERR_UNSUPPORTED;
    }
    /* OS=1 while busy is ignored (SBAS444E 7.4.2.1). Never label an old
     * conversion as a new one. The caller exclusively owns this device. */
    status = ads1115_read_register(dev, ADS1115_REG_CONFIG, &current);
    if (status != ADS1115_OK) {
        return status;
    }
    if ((current & CFG_OS_MASK) == 0u || (current & CFG_MODE_MASK) == 0u) {
        return ADS1115_ERR_BUSY;
    }
    raw |= CFG_OS_MASK;
    return ads1115_write_register(dev, ADS1115_REG_CONFIG, raw);
}

ads1115_status_t ads1115_conversion_ready(const ads1115_dev_t *dev, bool *ready)
{
    uint16_t raw;
    ads1115_status_t status;

    if (ready == NULL) {
        return ADS1115_ERR_ARG;
    }
    *ready = false;
    status = ads1115_read_register(dev, ADS1115_REG_CONFIG, &raw);
    if (status != ADS1115_OK) {
        return status;
    }
    /* Table 8-3, OS when reading: 0 = conversion in progress,
     * 1 = not currently performing a conversion. */
    *ready = ((raw & CFG_OS_MASK) != 0u);
    return ADS1115_OK;
}

ads1115_status_t ads1115_read_conversion(const ads1115_dev_t *dev,
                                         int16_t *code)
{
    uint16_t raw;
    ads1115_status_t status;

    if (code == NULL) {
        return ADS1115_ERR_ARG;
    }
    *code = 0;
    status = ads1115_read_register(dev, ADS1115_REG_CONVERSION, &raw);
    if (status != ADS1115_OK) {
        return status;
    }
    return ads1115_decode_conversion(raw, code);
}

ads1115_status_t ads1115_read_single_shot(const ads1115_dev_t *dev,
                                          const ads1115_config_t *cfg,
                                          uint32_t timeout_us, int16_t *code,
                                          uint32_t *polls_out)
{
    ads1115_status_t status;
    uint32_t start;
    uint32_t polls;
    uint32_t elapsed;
    int16_t result = 0;

    if (polls_out != NULL) {
        *polls_out = 0u;
    }
    if (code == NULL) {
        return ADS1115_ERR_ARG;
    }
    *code = 0;
    if (timeout_us == 0u || timeout_us > ADS1115_MAX_TIMEOUT_US) {
        return ADS1115_ERR_ARG;
    }
    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }

    start = dev->bus.now_us(dev->bus.ctx);
    status = ads1115_start_single_shot(dev, cfg);
    if (status != ADS1115_OK) {
        return status;
    }

    polls = 0u;
    for (;;) {
        bool ready = false;

        elapsed = (uint32_t)(dev->bus.now_us(dev->bus.ctx) - start);
        if (elapsed >= timeout_us) {
            return ADS1115_ERR_TIMEOUT;
        }

        status = ads1115_conversion_ready(dev, &ready);
        if (status != ADS1115_OK) {
            /* No retry: a bus fault is reported to the caller immediately.
             * Retry policy belongs to the fixture layer, not the core. */
            return status;
        }
        polls++;
        if (polls_out != NULL) {
            *polls_out = polls;
        }
        /* Rollover-safe: the unsigned difference is exact across one wrap of
         * the 32-bit microsecond counter, provided no interval reaches
         * 2^31 us.  ADS1115_MAX_TIMEOUT_US enforces that. */
        elapsed = (uint32_t)(dev->bus.now_us(dev->bus.ctx) - start);
        if (elapsed >= timeout_us) {
            return ADS1115_ERR_TIMEOUT;
        }
        if (ready) {
            break;
        }
        if (polls >= ADS1115_MAX_READY_POLLS) {
            /* Exhaustion alone is not proof of a stopped clock. */
            return elapsed == 0u ? ADS1115_ERR_CLOCK : ADS1115_ERR_POLL_LIMIT;
        }
        if (dev->bus.yield != NULL) {
            dev->bus.yield(dev->bus.ctx);
        }
    }

    status = ads1115_read_conversion(dev, &result);
    if (status != ADS1115_OK) {
        return status;
    }
    elapsed = (uint32_t)(dev->bus.now_us(dev->bus.ctx) - start);
    if (elapsed >= timeout_us) {
        return ADS1115_ERR_TIMEOUT;
    }
    *code = result;
    return ADS1115_OK;
}

/* ------------------------------------------------------------------ */
/* Conversion-ready (ALERT/RDY) thresholds                             */
/* ------------------------------------------------------------------ */

ads1115_status_t ads1115_enable_conversion_ready(const ads1115_dev_t *dev,
                                                 const ads1115_config_t *cfg)
{
    ads1115_status_t status;

    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }
    if (cfg == NULL || !config_fields_in_range(cfg)) {
        return ADS1115_ERR_ARG;
    }
    if (cfg->comp_que == ADS1115_COMP_QUE_DISABLE) {
        /* Table 8-3: COMP_QUE = 11b disables the comparator and puts
         * ALERT/RDY in a high-impedance state, so no ready signal can be
         * produced.  Refuse instead of writing thresholds that would have no
         * observable effect. */
        return ADS1115_ERR_UNSUPPORTED;
    }
    /* Section 8.1.4: conversion-ready needs Hi_thresh MSB = 1 and
     * Lo_thresh MSB = 0. */
    status = ads1115_write_register(dev, ADS1115_REG_LO_THRESH,
                                    ADS1115_LO_THRESH_RDY);
    if (status != ADS1115_OK) {
        return status;
    }
    return ads1115_write_register(dev, ADS1115_REG_HI_THRESH,
                                  ADS1115_HI_THRESH_RDY);
}

ads1115_status_t ads1115_restore_default_thresholds(const ads1115_dev_t *dev)
{
    ads1115_status_t status;

    status = validate_dev(dev);
    if (status != ADS1115_OK) {
        return status;
    }
    /* Section 8.1.4 reset values: Lo_thresh 8000h, Hi_thresh 7FFFh. */
    status = ads1115_write_register(dev, ADS1115_REG_LO_THRESH, 0x8000u);
    if (status != ADS1115_OK) {
        return status;
    }
    return ads1115_write_register(dev, ADS1115_REG_HI_THRESH, 0x7FFFu);
}
