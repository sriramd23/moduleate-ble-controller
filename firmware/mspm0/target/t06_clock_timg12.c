/*
 * t06_clock_timg12.c - TARGET-ONLY t06_clock_t backend on TIMG12 (32-bit).
 *
 * Replaces src/t06_clock_mspm0.c in the target link only; the host build keeps
 * that stub, which stays explicitly unsupported. Decisions and citations are
 * in include/t06_timebase.h. No interrupt is used; now_us() is one register
 * read of TIMG12.CTR. Starts no external output.
 *
 * Unresolved (reported, not assumed): SYSOSC/MFCLK frequency tolerance and
 * TIMG12 debug-halt behaviour. Values observed across a breakpoint are not
 * wall-clock time. No PDBGCTL write is made: the pinned TRM's handler text is
 * TIMA-specific and does not establish a TIMG12 write/effect.
 */
#include <ti/devices/msp/msp.h>
#include <ti/driverlib/driverlib.h>

#include "t06_clock.h"
#include "t06_timebase.h"

static uint32_t t06_timg12_now(void *ctx)
{
    (void)ctx;
    return DL_Timer_getTimerCount(TIMG12);
}

t06_clock_status_t t06_clock_init(t06_clock_t *out)
{
    uint32_t div = 0u;
    DL_Timer_ClockConfig cc;
    DL_Timer_TimerConfig tc;

    if (out == NULL) {
        return T06_CLOCK_BAD_ARG;
    }
    out->now_us = NULL;
    out->ctx = NULL;
    out->supported = false;
    out->nominal_configured = false;
    if (!t06_tb_exact_div(T06_TB_MFCLK_HZ, &div) || div != 4u) {
        return T06_CLOCK_UNSUPPORTED_PLATFORM;
    }
    /* SDK 2.11.00.07 g1x0x/g3x0x dl_sysctl: MDIV must be disabled before
     * setting SYSOSC.  Explicitly request the documented BASE nominal (32
     * MHz) then MFCLK; this is not an accuracy measurement. */
    DL_SYSCTL_setMCLKDivider(DL_SYSCTL_MCLK_DIVIDER_DISABLE);
    DL_SYSCTL_setSYSOSCFreq(DL_SYSCTL_SYSOSC_FREQ_BASE);
    DL_SYSCTL_enableMFCLK();
    /* The target source is intentionally not switched here: the SDK exposes
     * source transitions as source-specific routines.  Refuse if startup did
     * not leave MCLK on SYSOSC instead of assuming the reset default. */
    if (DL_SYSCTL_getMCLKSource() != DL_SYSCTL_MCLK_SOURCE_SYSOSC ||
        DL_SYSCTL_getMCLKDivider() != DL_SYSCTL_MCLK_DIVIDER_DISABLE ||
        DL_SYSCTL_getTargetSYSOSCFreq() != DL_SYSCTL_SYSOSC_FREQ_BASE ||
        (SYSCTL->SOCLOCK.MCLKCFG & SYSCTL_MCLKCFG_USEMFTICK_ENABLE) == 0u) {
        return T06_CLOCK_UNSUPPORTED_PLATFORM;
    }
    out->nominal_configured = true;

    DL_Timer_reset(TIMG12);
    DL_Timer_enablePower(TIMG12);
    {
        volatile uint32_t n; /* power-up settle, as SysConfig POWER_STARTUP_DELAY */
        for (n = 0u; n < 16u; ++n) {
        }
    }
    cc.clockSel = DL_TIMER_CLOCK_MFCLK;
    cc.divideRatio = DL_TIMER_CLOCK_DIVIDE_4;
    cc.prescale = 0u; /* TIMG12 has no prescaler (TRM Table 35-1) */
    DL_Timer_setClockConfig(TIMG12, &cc);

    tc.timerMode = DL_TIMER_TIMER_MODE_PERIODIC_UP;
    tc.period = T06_TB_LOAD;
    tc.startTimer = DL_TIMER_STOP;
    tc.genIntermInt = DL_TIMER_INTERM_INT_DISABLED;
    tc.counterVal = 0u;
    DL_Timer_initTimerMode(TIMG12, &tc);
    DL_Timer_enableClock(TIMG12);
    DL_Timer_startCounter(TIMG12);

    out->now_us = t06_timg12_now;
    out->supported = true;
    return T06_CLOCK_OK;
}

const char *t06_clock_status_name(t06_clock_status_t s)
{
    switch (s) {
    case T06_CLOCK_OK:
        return "T06_CLOCK_OK";
    case T06_CLOCK_UNSUPPORTED_PLATFORM:
        return "T06_CLOCK_UNSUPPORTED_PLATFORM";
    case T06_CLOCK_BAD_ARG:
        return "T06_CLOCK_BAD_ARG";
    default:
        return "T06_CLOCK_UNKNOWN";
    }
}
