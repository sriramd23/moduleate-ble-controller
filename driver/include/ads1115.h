/*
 * ads1115.h - portable ADS1115 register/conversion core.
 *
 * Task T02. Contract K4 (docs/contracts.md).
 *
 * SOURCE LOCK
 *   Every register field, encoding, reset value and data format below is taken
 *   from Texas Instruments SBAS444E, "ADS1113, ADS1114, ADS1115 Ultra-Small,
 *   Low-Power, I2C-Compatible, 860SPS, 16-Bit ADCs", MAY 2009 - REVISED
 *   DECEMBER 2024.  Sections cited per declaration.  See docs/sources.md for
 *   the pinned file and its SHA-256.  Nothing here is recalled from memory.
 *
 * SCOPE AND NON-SCOPE
 *   This header is the *portable core* only.  It contains no MCU SDK include,
 *   no dynamic allocation, no pin number, no power control, no bus recovery
 *   and no unbounded retry.  Actual I2C transfers, the monotonic clock and
 *   bounded cancellation belong to the platform adapter supplied by the
 *   caller.  Power cycling and fixture recovery belong to the fixture layer
 *   (T06/T07), never here.
 *
 *   Native compilation and native tests do NOT establish behaviour on real
 *   silicon.  Integration on an actual ADS1115 is task T06 and is not implied
 *   by any result produced from this file.
 *
 * OUTPUT VALIDITY
 *   Every function documents its outputs.  On any status other than ADS1115_OK
 *   each output parameter is written to a defined, explicitly documented value
 *   (never left indeterminate) unless the pointer itself was NULL.
 */

#ifndef ADS1115_H
#define ADS1115_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Status codes                                                        */
/* ------------------------------------------------------------------ */

/*
 * Bus failures, deadline expiry and clock faults are deliberately distinct
 * (K4: "Return bus errors distinctly from deadline").  A caller must be able
 * to tell "the device did not answer" from "the device answered but was never
 * ready in time" from "the supplied clock did not advance".
 */
typedef enum {
    ADS1115_OK = 0,

    /* Caller error: NULL pointer, out-of-range enum, zero-length buffer,
     * timeout above ADS1115_MAX_TIMEOUT_US, incomplete adapter vtable. */
    ADS1115_ERR_ARG = 1,

    /* Unsupported operation or configuration in this API. This is not a
     * statement that a configuration has passed hardware qualification. */
    ADS1115_ERR_UNSUPPORTED = 2,

    /* Adapter reported the target did not acknowledge (absent device, wrong
     * address, held bus).  ADS1115_BUS_NACK. */
    ADS1115_ERR_NACK = 3,

    /* Adapter transferred fewer bytes than requested.  ADS1115_BUS_SHORT. */
    ADS1115_ERR_SHORT_TRANSFER = 4,

    /* Adapter-level bus fault: arbitration loss, stuck line, peripheral error,
     * or the adapter's own transaction timeout.  ADS1115_BUS_ERROR /
     * ADS1115_BUS_TIMEOUT. */
    ADS1115_ERR_BUS = 5,

    /* The caller's deadline was reached before a result could be accepted,
     * including a readiness/result transfer that finished too late. */
    ADS1115_ERR_TIMEOUT = 6,

    /* Config read back differs from the value written, compared under
     * ADS1115_CONFIG_STABLE_MASK.  Indicates a wrong device, a corrupted
     * transfer or an unexpected part. */
    ADS1115_ERR_CONFIG_MISMATCH = 7,

    /* Poll budget exhausted with zero observed elapsed time. Diagnostic
     * observation, not proof of the physical cause of a clock failure. */
    ADS1115_ERR_CLOCK = 8,
    /* Poll budget exhausted with nonzero elapsed time below the deadline. */
    ADS1115_ERR_POLL_LIMIT = 9,
    /* Checked start found OS=0 or current MODE=continuous; no start written. */
    ADS1115_ERR_BUSY = 10
} ads1115_status_t;

/* Stable, human-readable name for a status.  Never NULL. */
const char *ads1115_status_name(ads1115_status_t status);

/* ------------------------------------------------------------------ */
/* Platform adapter contract                                           */
/* ------------------------------------------------------------------ */

/* Result of one adapter transfer.  The adapter classifies; the core maps. */
typedef enum {
    ADS1115_BUS_OK = 0,
    ADS1115_BUS_NACK = 1,    /* address or data byte not acknowledged */
    ADS1115_BUS_SHORT = 2,   /* fewer bytes moved than requested */
    ADS1115_BUS_ERROR = 3,   /* arbitration loss / peripheral fault / stuck line */
    ADS1115_BUS_TIMEOUT = 4  /* the adapter's own transaction timeout elapsed */
} ads1115_bus_status_t;

/*
 * Clock contract (K4 requires width, units, horizon and rollover rule stated):
 *
 *   width    : uint32_t
 *   units    : microseconds
 *   origin   : arbitrary; only differences are meaningful
 *   monotonic: must never step backwards
 *   rollover : free-running modulo 2^32 us (~4294.97 s ~= 71.6 min).  The core
 *              only ever evaluates (uint32_t)(now - start), which is exact
 *              across a single wrap.  Therefore no elapsed interval may be
 *              allowed to reach 2^31 us, or the comparison becomes ambiguous.
 *   horizon  : callers may request at most ADS1115_MAX_TIMEOUT_US.
 *
 * Transfer contract:
 *   - Addresses are 7-bit, right-aligned (0x48, not 0x90).  The adapter adds
 *     the R/W bit.  SBAS444E section 7.5.1.1, Table 7-2.
 *   - write() issues START, address+W, then len bytes, then STOP.
 *   - read() issues START, address+R, then reads len bytes, NACKs the last,
 *     then STOP.  The register pointer is whatever was last written
 *     (SBAS444E section 7.5.3: the device retains P[1:0] until changed).
 *   - Calls use separate STOP-terminated transactions. This API does not
 *     express a combined repeated-START transfer. One owner must hold the
 *     device across pointer-write/read and start/poll/result sequences;
 *     no other task, ISR, or controller may change its pointer/configuration.
 *   - Each call MUST return within the adapter's own transaction timeout.
 *     A deadline enforced by this core cannot rescue a blocking SDK call that
 *     never returns (K4).
 *   - now_us and yield must also return within documented adapter bounds.
 *     yield may be NULL and must not perform I2C or re-enter the driver.
 *     Polling/yield alone must not feed a watchdog: feed requires expected
 *     application progress. Production firmware uses cooperative steps so
 *     host-loss and cancellation remain actionable (K6).
 */
typedef struct {
    ads1115_bus_status_t (*write)(void *ctx, uint8_t addr7,
                                  const uint8_t *data, size_t len);
    ads1115_bus_status_t (*read)(void *ctx, uint8_t addr7,
                                 uint8_t *data, size_t len);
    uint32_t (*now_us)(void *ctx);
    void (*yield)(void *ctx); /* optional; may be NULL */
    void *ctx;                /* opaque adapter state; may be NULL */
} ads1115_bus_t;

/* Largest deadline a caller may request, in microseconds.
 *
 * Design choice (not a datasheet value): 2 000 000 us.  Rationale - the
 * slowest supported conversion is 8 SPS, whose project deadline under
 * moduleate.md section 4 is 2/8 s + 10 ms = 260 ms; 2 s leaves ample margin
 * while staying an order of magnitude below the 2^31 us rollover ambiguity
 * edge.  Recorded in docs/decision-register.md as D10. */
#define ADS1115_MAX_TIMEOUT_US 2000000u

/* Finite poll guard, conditional on every callback returning. Exhaustion
 * returns ERR_CLOCK for zero elapsed time, otherwise ERR_POLL_LIMIT. This
 * is not a prompt wall-clock safety guarantee or a watchdog replacement.
 * Design choice D10, corrected by D16. */
#define ADS1115_MAX_READY_POLLS 100000u

/* ------------------------------------------------------------------ */
/* Device handle                                                       */
/* ------------------------------------------------------------------ */

/* Caller-owned.  No allocation is performed by this core. */
typedef struct {
    ads1115_bus_t bus;
    uint8_t addr7; /* 7-bit target address, 0x48..0x4B per Table 7-2 */
} ads1115_dev_t;

/* Valid 7-bit addresses.  SBAS444E section 7.5.1.1, Table 7-2:
 *   ADDR->GND 1001000b, ADDR->VDD 1001001b, ADDR->SDA 1001010b,
 *   ADDR->SCL 1001011b.
 * Which one applies to a given board is a hardware inspection result (T05),
 * not a driver assumption. */
#define ADS1115_ADDR_GND 0x48u
#define ADS1115_ADDR_VDD 0x49u
#define ADS1115_ADDR_SDA 0x4Au
#define ADS1115_ADDR_SCL 0x4Bu

/* ------------------------------------------------------------------ */
/* Registers - SBAS444E section 8.1, Table 8-1                         */
/* ------------------------------------------------------------------ */

/* Address Pointer register P[1:0].  Bits 7:2 are RESERVED and must be written
 * 000000b (Table 8-1), which this core always does. */
typedef enum {
    ADS1115_REG_CONVERSION = 0x00, /* 00b, section 8.1.2, reset 0000h */
    ADS1115_REG_CONFIG = 0x01,     /* 01b, section 8.1.3, reset 8583h */
    ADS1115_REG_LO_THRESH = 0x02,  /* 10b, section 8.1.4, reset 8000h */
    ADS1115_REG_HI_THRESH = 0x03   /* 11b, section 8.1.4, reset 7FFFh */
} ads1115_reg_t;

/* Config register reset value, SBAS444E section 8.1.3 heading and Figure 8-5.
 * Independently reconstructible from the per-field reset column of Table 8-3:
 * OS=1, MUX=000, PGA=010, MODE=1, DR=100, COMP_MODE=0, COMP_POL=0,
 * COMP_LAT=0, COMP_QUE=11  ->  0x8000|0x0000|0x0400|0x0100|0x0080|0x0003. */
#define ADS1115_CONFIG_RESET 0x8583u

/*
 * Bits that read back exactly as written, for config verification.
 *
 * Bit 15 (OS) is excluded: Table 8-3 states OS reads device status
 * (0 = conversion in progress, 1 = not currently converting), so it is a
 * status-containing bit and must not be compared against what was written.
 * All of bits 14:0 are defined R/W fields on the ADS1115 (Figure 8-5), so the
 * mask is 0x7FFF.  NOTE: this mask is correct for the ADS1115 only; the
 * ADS1113/ADS1114 have RESERVED bits in that range (Figures 8-3, 8-4).
 */
#define ADS1115_CONFIG_STABLE_MASK 0x7FFFu

/* ------------------------------------------------------------------ */
/* Config fields - SBAS444E Figure 8-5 and Table 8-3                   */
/* ------------------------------------------------------------------ */

/* Single-ended inputs.  Enum values are the channel index, NOT the MUX
 * encoding; ads1115_encode_config() performs the mapping from Table 8-3:
 *   AIN0/GND 100b, AIN1/GND 101b, AIN2/GND 110b, AIN3/GND 111b.
 * Differential modes (MUX 000b..011b) are out of the frozen profile and are
 * intentionally not expressible through this enum. */
typedef enum {
    ADS1115_CH_AIN0 = 0,
    ADS1115_CH_AIN1 = 1,
    ADS1115_CH_AIN2 = 2,
    ADS1115_CH_AIN3 = 3
} ads1115_channel_t;

/* PGA[2:0], Table 8-3.  Enum value == field encoding. */
typedef enum {
    ADS1115_PGA_6_144V = 0, /* 000b */
    ADS1115_PGA_4_096V = 1, /* 001b */
    ADS1115_PGA_2_048V = 2, /* 010b, device default */
    ADS1115_PGA_1_024V = 3, /* 011b */
    ADS1115_PGA_0_512V = 4, /* 100b */
    ADS1115_PGA_0_256V = 5  /* 101b; 110b and 111b are also +-0.256V and are
                             * deliberately not offered - one encoding per
                             * setting keeps readback comparison exact. */
} ads1115_pga_t;

/* MODE, bit 8, Table 8-3. */
typedef enum {
    ADS1115_MODE_CONTINUOUS = 0, /* 0b */
    ADS1115_MODE_SINGLE_SHOT = 1 /* 1b, device default */
} ads1115_mode_t;

/* DR[2:0], Table 8-3.  Enum value == field encoding. */
typedef enum {
    ADS1115_DR_8SPS = 0,
    ADS1115_DR_16SPS = 1,
    ADS1115_DR_32SPS = 2,
    ADS1115_DR_64SPS = 3,
    ADS1115_DR_128SPS = 4, /* device default */
    ADS1115_DR_250SPS = 5,
    ADS1115_DR_475SPS = 6,
    ADS1115_DR_860SPS = 7
} ads1115_rate_t;

/* COMP_MODE bit 4, COMP_POL bit 3, COMP_LAT bit 2, COMP_QUE[1:0] bits 1:0. */
typedef enum {
    ADS1115_COMP_MODE_TRADITIONAL = 0,
    ADS1115_COMP_MODE_WINDOW = 1
} ads1115_comp_mode_t;

typedef enum {
    ADS1115_COMP_POL_ACTIVE_LOW = 0,
    ADS1115_COMP_POL_ACTIVE_HIGH = 1
} ads1115_comp_pol_t;

typedef enum {
    ADS1115_COMP_LAT_NONLATCHING = 0,
    ADS1115_COMP_LAT_LATCHING = 1
} ads1115_comp_lat_t;

typedef enum {
    ADS1115_COMP_QUE_1 = 0,       /* assert after one conversion */
    ADS1115_COMP_QUE_2 = 1,       /* assert after two conversions */
    ADS1115_COMP_QUE_4 = 2,       /* assert after four conversions */
    ADS1115_COMP_QUE_DISABLE = 3  /* comparator off, ALERT/RDY high-Z (default) */
} ads1115_comp_que_t;

typedef struct {
    ads1115_channel_t channel;
    ads1115_pga_t pga;
    ads1115_mode_t mode;
    ads1115_rate_t rate;
    ads1115_comp_mode_t comp_mode;
    ads1115_comp_pol_t comp_pol;
    ads1115_comp_lat_t comp_lat;
    ads1115_comp_que_t comp_que;
} ads1115_config_t;

/* ------------------------------------------------------------------ */
/* Project gain policy (not a complete hardware profile)                */
/* ------------------------------------------------------------------ */

/*
 * moduleate.md section 3 freezes the first supported profile as: 3.3 V DUT
 * supply, 100 kHz I2C, address 0x48, four single-ended inputs, +-4.096 V
 * full scale, single-shot, 128 SPS default.  The companion controller
 * (ble-controller-plan.md section 2) additionally requires 860 SPS.
 *
 * ads1115_encode_config() encodes representable single-ended configurations
 * with six distinct PGA encodings. Differential/duplicate PGA encodings are
 * deliberately unsupported. ads1115_project_gain_check() checks field ranges
 * and PGA=+-4.096 V ONLY; it does not inspect address, mode/rate policy,
 * supply, wiring, bus speed, or evidence. It is not called automatically by
 * register operations. T04/T06 must validate their complete named profile
 * before enabling acquisition. No software check proves physical setup.
 */
ads1115_status_t ads1115_project_gain_check(const ads1115_config_t *cfg);

/* ------------------------------------------------------------------ */
/* Pure encoding / decoding (no bus, no clock)                         */
/* ------------------------------------------------------------------ */

/* Encode cfg into the 16-bit Config register value.
 * out is set to 0 on any error.  ADS1115_ERR_ARG if cfg or out is NULL, or if
 * any field is outside its enum range. */
ads1115_status_t ads1115_encode_config(const ads1115_config_t *cfg,
                                       uint16_t *out);

/* Decode a 16-bit Config register value into cfg, ignoring bit 15 (OS).
 * Returns ADS1115_ERR_UNSUPPORTED if the MUX field encodes a differential
 * pair (000b..011b) or PGA is 110b/111b, since neither is representable in
 * ads1115_config_t.  cfg is zeroed on any error. */
ads1115_status_t ads1115_decode_config(uint16_t raw, ads1115_config_t *cfg);

/* Interpret a raw 16-bit Conversion register value as a signed code.
 * SBAS444E section 7.5.4: binary two's complement, +FS -> 7FFFh,
 * -FS -> 8000h.  Implemented without relying on implementation-defined
 * unsigned-to-signed narrowing.  *code is 0 on error. */
ads1115_status_t ads1115_decode_conversion(uint16_t raw, int16_t *code);

/* Exact LSB size in picovolts for a PGA setting.
 * FSR/2^15 with FSR from Table 8-3.  Picovolts are used because +-0.256 V
 * gives 7.8125 uV, which is not an integer number of nanovolts.  All six
 * supported settings are integral in picovolts and fit in int32_t.
 * *lsb_pv is 0 on error. */
ads1115_status_t ads1115_lsb_picovolts(ads1115_pga_t pga, int32_t *lsb_pv);

/* Signed code -> picovolts, exact integer arithmetic.  *pv is 0 on error.
 * This is the ideal transfer function of Table 7-3 and excludes offset, gain
 * and noise errors; it is not a calibrated measurement. */
ads1115_status_t ads1115_code_to_picovolts(ads1115_pga_t pga, int16_t code,
                                           int64_t *pv);

/* ------------------------------------------------------------------ */
/* Register access                                                     */
/* ------------------------------------------------------------------ */

/* Write one writable 16-bit register. Conversion is read-only (Table 8-2)
 * and returns ERR_UNSUPPORTED without bus activity. Out-of-range register
 * enums return ERR_ARG before narrowing. Wire form, section 7.5.2.1:
 * [pointer byte][MSB][LSB], most significant byte first. */
ads1115_status_t ads1115_write_register(const ads1115_dev_t *dev,
                                        ads1115_reg_t reg, uint16_t value);

/* Set the pointer, then read one 16-bit register, MSB first
 * (section 7.5.2.2).  *value is 0 on error. */
ads1115_status_t ads1115_read_register(const ads1115_dev_t *dev,
                                       ads1115_reg_t reg, uint16_t *value);

/* ------------------------------------------------------------------ */
/* Operations                                                          */
/* ------------------------------------------------------------------ */

/* Write cfg with OS=0. In single-shot mode this does not request a start;
 * MODE=continuous does enable continuous acquisition (7.4.2.2). */
ads1115_status_t ads1115_write_config(const ads1115_dev_t *dev,
                                      const ads1115_config_t *cfg);

/* Read Config back and compare with cfg under ADS1115_CONFIG_STABLE_MASK.
 * Returns ADS1115_ERR_CONFIG_MISMATCH on difference.  When raw_out is
 * non-NULL it always receives the value actually read (0 if the read
 * failed), so a caller can log the real bytes on mismatch. */
ads1115_status_t ads1115_verify_config(const ads1115_dev_t *dev,
                                       const ads1115_config_t *cfg,
                                       uint16_t *raw_out);

/* Read current Config, require OS=1 and MODE=single-shot, then write cfg
 * with OS=1. ERR_BUSY leaves configuration unchanged. Moving from continuous
 * mode requires an explicit stop/configure/wait-idle sequence in the adapter.
 * SBAS444E section 7.4.2.1: writing 1 to OS starts a conversion only from the
 * power-down state; while a conversion is ongoing it has no effect.
 * Returns ADS1115_ERR_UNSUPPORTED if cfg->mode is not single-shot. */
ads1115_status_t ads1115_start_single_shot(const ads1115_dev_t *dev,
                                           const ads1115_config_t *cfg);

/* Poll the OS bit once.  SBAS444E Table 8-3, reading:
 *   OS = 0 -> device is currently performing a conversion
 *   OS = 1 -> device is not currently performing a conversion
 * so *ready is (OS == 1).  *ready is false on error. */
ads1115_status_t ads1115_conversion_ready(const ads1115_dev_t *dev,
                                          bool *ready);

/* Read the Conversion register as a signed code.  *code is 0 on error. */
ads1115_status_t ads1115_read_conversion(const ads1115_dev_t *dev,
                                         int16_t *code);

/* Synchronous single-shot helper: checked start, readiness polls, result read.
 *
 * timeout_us must be > 0 and <= ADS1115_MAX_TIMEOUT_US.  Choosing it is the
 * caller's responsibility; ads1115_conversion_deadline_us() offers the
 * project formula. Budget starts BEFORE the checked start and covers all
 * preflight/start/poll/result transfers. Success requires final elapsed time
 * strictly LESS than timeout_us. At/after the boundary is ERR_TIMEOUT even
 * if readiness was seen. No new poll starts at/after expiry. Callbacks must
 * return: this helper cannot interrupt them. An in-flight checked start has
 * up to three transfers, a register read two; deadline return may therefore
 * overshoot by one such group plus bounded callback/CPU overhead. Firmware
 * must measure those bounds and use cooperative operation for K6.
 *   - expiry before accepting the result -> ADS1115_ERR_TIMEOUT
 *   - exhausted polls, elapsed=0 -> ADS1115_ERR_CLOCK
 *   - exhausted polls, elapsed>0 -> ADS1115_ERR_POLL_LIMIT
 *   - any transfer failure -> the corresponding bus status, immediately, with
 *     no retry (K4: no "retry forever" in core)
 * *code is 0 unless ADS1115_OK is returned.  When polls_out is non-NULL it
 * receives the number of SUCCESSFUL readiness reads (including late ready),
 * excluding preflight and failed reads. This is a diagnostic count, not an
 * ADC completion timestamp. Cleared even if code is NULL. */
ads1115_status_t ads1115_read_single_shot(const ads1115_dev_t *dev,
                                          const ads1115_config_t *cfg,
                                          uint32_t timeout_us, int16_t *code,
                                          uint32_t *polls_out);

/* Project conversion deadline in microseconds for a data rate.
 *
 * moduleate.md section 4 / contract K6: 2 / configured_rate + 10 ms.  This is
 * a project engineering limit to be verified on hardware, NOT a datasheet
 * guarantee.  SBAS444E section 5.5 does specify data rate variation of -10%
 * to +10% at all data rates, so a deadline of two nominal conversion periods
 * plus a fixed 10 ms allowance covers that tolerance with margin.
 * *deadline_us is 0 on error. */
ads1115_status_t ads1115_conversion_deadline_us(ads1115_rate_t rate,
                                                uint32_t *deadline_us);

/* Nominal samples per second for a rate encoding (Table 8-3).  0 on error. */
ads1115_status_t ads1115_rate_sps(ads1115_rate_t rate, uint16_t *sps);

/* ------------------------------------------------------------------ */
/* Conversion-ready (ALERT/RDY) support                                */
/* ------------------------------------------------------------------ */

/*
 * SBAS444E section 8.1.4: the conversion-ready function of ALERT/RDY is
 * enabled by setting the Hi_thresh MSB to 1 and the Lo_thresh MSB to 0.  The
 * comparator must also be enabled, i.e. COMP_QUE must not be 11b, otherwise
 * ALERT/RDY is high-impedance (Table 8-3).
 *
 * These helpers only write the threshold registers.  Whether an ALERT/RDY
 * line is physically connected, pulled up and readable is hardware review
 * work (T05) and qualification work (T10, F6/F7).  Nothing here asserts that
 * a pin exists.
 */
#define ADS1115_LO_THRESH_RDY 0x0000u
#define ADS1115_HI_THRESH_RDY 0x8000u

/* Write the two threshold values that select conversion-ready behaviour.
 * Returns ADS1115_ERR_UNSUPPORTED if cfg->comp_que is ADS1115_COMP_QUE_DISABLE,
 * because that combination cannot produce a ready signal. */
ads1115_status_t ads1115_enable_conversion_ready(const ads1115_dev_t *dev,
                                                 const ads1115_config_t *cfg);

/* Restore the datasheet reset thresholds (Lo 8000h, Hi 7FFFh, section 8.1.4). */
ads1115_status_t ads1115_restore_default_thresholds(const ads1115_dev_t *dev);

/* ------------------------------------------------------------------ */
/* Deliberately absent                                                 */
/* ------------------------------------------------------------------ */

/*
 * There is no reset(), power_on(), power_off(), bus_recover() or
 * scan_for_device() in this core, by contract:
 *   - Power control is a fixture/hardware property.  moduleate.md section 3
 *     requires DUT power to default OFF as a *circuit* property; a firmware
 *     function must never stand in for it, and AGENTS.md forbids invoking a
 *     stubbed "power off" on manual-power hardware.
 *   - Nine-clock bus recovery is explicitly out of scope: moduleate.md
 *     section 6 records that a permanent SDA/SCL clamp demonstrates bounded
 *     handling, not successful bus clear.
 *   - The I2C general-call reset (06h, section 7.4.1) affects every device on
 *     the bus and is therefore a fixture-level decision, not a driver call.
 */

#ifdef __cplusplus
}
#endif

#endif /* ADS1115_H */
