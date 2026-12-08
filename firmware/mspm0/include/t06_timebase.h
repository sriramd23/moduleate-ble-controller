/*
 * t06_timebase.h - pinned MSPM0G3507 timebase decisions (pure C, no SDK).
 *
 * Sources (vendor/datasheets/t06-d1/SHA256SUMS.txt):
 *   DS  = SLASEX6C (MSPM0G350x datasheet, Rev. C, Oct 2025)
 *   TRM = SLAU846E (MSPM0 G-Series TRM, Rev. E, Jul 2026)
 *
 *  1. Width: TIMG12 is the only 32-bit timer on this device (DS Table 8-16,
 *     p70; TRM 35.2.1 p2108). It has no prescaler (DS Table 8-16, TRM Table 35-1).
 *  2. Divider: TIMCLK = src / ((CLKDIV.RATIO+1)*(CPS.PCNT+1)) (TRM eq. 35,
 *     p2109); CLKDIV ratio is /1../8. MFCLK is a fixed 4 MHz derived from
 *     SYSOSC (TRM 2.3.2.4 p257), so MFCLK / 4 = 1 MHz = 1 tick per us exactly
 *     in nominal terms. SYSOSC frequency accuracy is NOT claimed here.
 *  3. Modulo 2^32: up-counting, repeat, LOAD = 0xFFFFFFFF counts 0..LOAD then
 *     reloads 0 (TRM 35.2.2.4 p2114): CTR itself is the uint32 us counter.
 *     No wrap extension, no interrupt dependence.
 *  4. Atomic read: CTR is one 32-bit register read; MFCLK edges are synchronised
 *     to MCLK/ULPCLK so peripheral registers "can be read or written to at any
 *     time without any special handling" (TRM 2.3.2.4 p257).
 *  5. Debug halt: TRM 35.2.10 (p2155-2156) documents PDBGCTL "TIMA only",
 *     default stop-on-halt. The SDK GPTIMER register map (hw_gptimer.h, shared
 *     by TIMG) exposes PDBGCTL at 0x1018, but TIMG12 halt behaviour is NOT
 *     pinned by the TRM text. The backend deliberately makes no PDBGCTL write;
 *     observed elapsed time across a breakpoint is UNRESOLVED and must not be
 *     reported as wall time.
 *  6. MFCLK stops in STANDBY / when MCLK is LFCLK (TRM p257, p2108); the
 *     target never enters low-power modes. MFCLK requires MDIV = /1.
 */
#ifndef T06_TIMEBASE_H
#define T06_TIMEBASE_H

#include <stdbool.h>
#include <stdint.h>

#define T06_TB_MFCLK_HZ 4000000u   /* TRM 2.3.2.4 */
#define T06_TB_CLKDIV_MAX 8u       /* TRM 35.2.1.1.1, ratio /1../8 */
#define T06_TB_LOAD 0xFFFFFFFFu    /* TRM 35.2.2.4: period LOAD+1 = 2^32 */

/* Exact integer divider giving a 1 000 000 Hz tick from src_hz with a timer
 * that has no prescaler. Returns false (div untouched) if no exact /1../8
 * divider exists; callers must then refuse, never approximate. */
static inline bool t06_tb_exact_div(uint32_t src_hz, uint32_t *div)
{
    uint32_t d;
    if (div == 0 || src_hz == 0u || (src_hz % 1000000u) != 0u) {
        return false;
    }
    d = src_hz / 1000000u;
    if (d < 1u || d > T06_TB_CLKDIV_MAX) {
        return false;
    }
    *div = d;
    return true;
}

/* Elapsed us between two raw CTR samples. Valid for intervals < 2^31 us (K4). */
static inline uint32_t t06_tb_elapsed(uint32_t earlier, uint32_t later)
{
    return (uint32_t)(later - earlier);
}

#endif /* T06_TIMEBASE_H */
