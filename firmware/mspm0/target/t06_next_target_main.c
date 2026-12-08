/*
 * t06_next_target_main.c - T06 next-session candidate for LP-MSPM0G3507:
 * the first-test image plus ONE human-selected single-ended channel
 * (batch15). Copied from t06_target_main.c, which remains unchanged.
 *
 * On reset: starts the TIMG12 clock only. Does NOT power or mux I2C1, drive
 * any GPIO/LED, energise a DUT, open UART or emit protocol. The fully linked
 * bus path is reachable only if a human sets THREE debugger variables:
 *   0. g_t06_channel_select = 0, 1, 2 or 3 (AIN0..AIN3). It resets to
 *      T06_CHAN_SELECTOR_INVALID; any other value refuses before I2C init;
 *   1. g_t06_physical_config_gate = T06_PHYSICAL_CONFIG_GATE_MAGIC after the
 *      separate physical/electrical procedure has been completed; and
 *   2. g_t06_trigger = 1.
 * Gate and trigger reset to zero. The selector is read once at trigger and
 * snapshotted in g_t06_watch; later edits do not change an admitted attempt.  The gate records a deliberate action; it is not itself
 * evidence that wiring, pull-ups, address, or AIN0-to-GND are correct.
 * Results are human-read debugger observations in g_t06_watch, never DUT PASS.
 * Proposed 100 kHz / 0x48 remain design choices; wiring/pull-ups unconfirmed.
 * TIMG12 debug-halt behaviour is unresolved: do not break while the test runs.
 * If it is interrupted between PROBE and RESULT, do not resume it.  Discard
 * the attempt and use the separate cold-restart procedure; this image never
 * retries a terminal attempt. g_t06_discard_request only refuses a test before
 * it starts or marks a completed observation discarded; it cannot interrupt
 * the synchronous driver-core call already in progress.
 */
#include <ti/devices/msp/msp.h>
#include <ti/driverlib/driverlib.h>

#include "t06_chan_select.h"
#include "t06_clock.h"
#include "t06_diag.h"
#include "t06_i2c1_dl.h"
#include "t06_i2c_adapter.h"
#include "t06_i2c_mspm0.h"

#define T06_PHYSICAL_CONFIG_GATE_MAGIC T06_CHAN_GATE_MAGIC /* "T06G" */

typedef struct {
    uint32_t image_magic;
    uint32_t phase;
    uint32_t physical_config_gate;
    uint32_t trigger;
    uint32_t abort_requested;
    uint32_t refusals;
    uint32_t discarded;
    uint32_t bus_lockout;
    uint32_t nominal_clock_configured;
    uint32_t ready_epoch;
    uint32_t terminal_epoch;
    uint32_t selector_snapshot;  /* raw g_t06_channel_select read at trigger */
    uint32_t selected_channel;   /* 0..3, or 0xFFFFFFFF if not admitted */
    uint32_t refusal_mask;       /* T06_CHAN_REFUSE_* bits, 0 = admitted */
    t06_diag_obs_t obs;
} t06_watch_t;

/* These are the debugger interface.  They intentionally have storage and
 * volatile qualification so the Expressions view remains useful with target
 * debug symbols.  No watch value starts I2C at reset. */
volatile uint32_t g_t06_physical_config_gate = 0u;
volatile uint32_t g_t06_trigger = 0u;
volatile uint32_t g_t06_discard_request = 0u;
volatile uint32_t g_t06_channel_select = T06_CHAN_SELECTOR_INVALID;
volatile t06_watch_t g_t06_watch;
volatile uint32_t g_t06_ready_epoch = 0u;
volatile uint32_t g_t06_terminal_epoch = 0u;

t06_clock_status_t g_t06_clock_status;
t06_clock_t g_t06_clock;
t06_i2c_mspm0_t g_t06_i2c_state;
t06_i2c_hal_t g_t06_hal;
t06_i2c_adapter_t g_t06_adapter;
t06_diag_t g_t06_diag;
uint32_t g_t06_refusals = 0u;
t06_chan_admission_t g_t06_admission = {
    T06_CHAN_SELECTOR_INVALID, T06_CHAN_SELECTOR_INVALID, 0u
};

enum {
    T06_PHASE_RESET_HOLD = 0u,
    T06_PHASE_REFUSED = 1u,
    T06_PHASE_RUNNING = 2u,
    T06_PHASE_TERMINAL = 3u,
    T06_PHASE_DISCARDED = 4u
};

static void t06_publish(uint32_t phase, bool discarded)
{
    g_t06_watch.image_magic = T06_PHYSICAL_CONFIG_GATE_MAGIC;
    g_t06_watch.phase = phase;
    g_t06_watch.physical_config_gate = g_t06_physical_config_gate;
    g_t06_watch.trigger = g_t06_trigger;
    g_t06_watch.abort_requested = g_t06_discard_request;
    g_t06_watch.refusals = g_t06_refusals;
    g_t06_watch.discarded = discarded ? 1u : 0u;
    g_t06_watch.bus_lockout = g_t06_adapter.bus_unresolved ? 1u : 0u;
    g_t06_watch.nominal_clock_configured =
        g_t06_clock.nominal_configured ? 1u : 0u;
    g_t06_watch.ready_epoch = g_t06_ready_epoch;
    g_t06_watch.terminal_epoch = g_t06_terminal_epoch;
    g_t06_watch.selector_snapshot = g_t06_admission.selector_snapshot;
    g_t06_watch.selected_channel = g_t06_admission.selected_channel;
    g_t06_watch.refusal_mask = g_t06_admission.refusal_mask;
    g_t06_watch.obs = g_t06_diag.obs;
}

/* CCS breakpoint anchors.  `ready_hold` is called only before runtime gate
 * admission, when I2C1 remains unpowered/unmuxed.  `terminal_hold` is called
 * once after the diagnostic becomes terminal.  Neither performs bus access. */
__attribute__((noinline)) void t06_debug_ready_hold(void)
{
    g_t06_ready_epoch++;
}

__attribute__((noinline)) void t06_debug_terminal_hold(void)
{
    g_t06_terminal_epoch++;
}

int main(void)
{
    t06_diag_cfg_t cfg;
    t06_i2c_cfg_t acfg;
    bool armed = false;
    bool terminal = false;
    bool terminal_announced = false;
    uint32_t terminal_phase = T06_PHASE_TERMINAL;

    g_t06_clock_status = t06_clock_init(&g_t06_clock);
    t06_publish(T06_PHASE_RESET_HOLD, false);

    for (;;) {
        if (!armed && !terminal) {
            t06_debug_ready_hold();
            t06_publish(T06_PHASE_RESET_HOLD, false);
        }
        if (!armed && !terminal && g_t06_trigger != 0u) {
            /* All preconditions, including the channel selector (read once),
             * are evaluated before any I2C power/mux/init below. */
            if (!t06_chan_admit(g_t06_physical_config_gate,
                                g_t06_discard_request,
                                g_t06_clock.supported,
                                g_t06_channel_select, &cfg,
                                &g_t06_admission)) {
                g_t06_diag.obs.state = T06_DIAG_REFUSED;
                g_t06_diag.obs.clock_supported = g_t06_clock.supported;
                g_t06_diag.obs.triggered = true;
                g_t06_trigger = 0u;
                g_t06_refusals++;
                terminal = true;
                terminal_phase = g_t06_discard_request != 0u ?
                                 T06_PHASE_DISCARDED : T06_PHASE_REFUSED;
                t06_publish(terminal_phase,
                            g_t06_discard_request != 0u);
            } else {
                /* cfg filled by t06_chan_admit(): proposed profile, selected
                 * channel, hw_config_reviewed=true. */
                acfg.transaction_timeout_us = 50000u;
                acfg.max_iterations = 100000u;
                acfg.cleanup_iterations = 1000u;
                t06_i2c1_hw_init();
                t06_i2c_mspm0_bind(&g_t06_i2c_state, &t06_i2c1_raw,
                                   t06_i2c1_regs(), &g_t06_hal);
                if (!t06_i2c_adapter_init(&g_t06_adapter, &g_t06_hal, &acfg,
                                           g_t06_clock.now_us, g_t06_clock.ctx)) {
                    g_t06_diag.obs.state = T06_DIAG_REFUSED;
                    g_t06_refusals++;
                    terminal = true;
                    terminal_phase = T06_PHASE_REFUSED;
                    t06_publish(terminal_phase, false);
                } else {
                    t06_diag_init(&g_t06_diag, &cfg, &g_t06_adapter, &g_t06_clock);
                    t06_diag_trigger(&g_t06_diag);
                    armed = true;
                    t06_publish(T06_PHASE_RUNNING, false);
                }
            }
        }
        if (armed && !t06_diag_is_terminal(g_t06_diag.obs.state)) {
            (void)t06_diag_step(&g_t06_diag);
            if (g_t06_discard_request != 0u) {
                terminal = true;
                armed = false;
                terminal_phase = T06_PHASE_DISCARDED;
                t06_publish(terminal_phase, true);
            } else if (t06_diag_is_terminal(g_t06_diag.obs.state)) {
                terminal = true;
                armed = false;
                terminal_phase = T06_PHASE_TERMINAL;
                t06_publish(terminal_phase, false);
            } else {
                t06_publish(T06_PHASE_RUNNING, false);
            }
        } else if (armed && t06_diag_is_terminal(g_t06_diag.obs.state)) {
            terminal = true;
            armed = false;
            terminal_phase = g_t06_discard_request != 0u ?
                             T06_PHASE_DISCARDED : T06_PHASE_TERMINAL;
            t06_publish(terminal_phase,
                        g_t06_discard_request != 0u);
        }
        if (terminal && !terminal_announced) {
            t06_debug_terminal_hold();
            terminal_announced = true;
            t06_publish(terminal_phase,
                        g_t06_watch.discarded != 0u);
        }
    }
}
