/*
 * t06_diag.h - the T06-D1 non-protocol bring-up diagnostic (RQ01 / D27).
 *
 * WHAT THIS IS: a separate, deliberately human-started entry point that
 * produces UNQUALIFIED hardware observations for the bring-up log.
 *
 * WHAT THIS IS NOT: it emits no RUN_START, no selftest result, no DUT PASS, no
 * protocol frame, no UART output, and adds no protocol flag, boot epoch or
 * profile.  Q18 gates real protocol sessions and is untouched.  There is no
 * diagnostic-to-normal-protocol shortcut (batch-9 review item 5).
 *
 * INERTNESS (batch-9 review item 6, and the dispatch): on reset the state is
 * T06_DIAG_UNCONFIGURED.  t06_diag_step() then performs NO bus activity and
 * returns a refusal.  Three separate things must be true before any transfer
 * happens:
 *   1. a supported clock (t06_clock_t.supported) - currently false, so the
 *      diagnostic cannot run on the target at all today;
 *   2. hw_config_reviewed set true by a human after an electrical review;
 *   3. an explicit t06_diag_trigger() call, made by a human at the debugger.
 * None of these defaults to true, and none is inferred.
 *
 * The address and bus speed are PROPOSED DESIGN CHOICES, never measured facts.
 */
#ifndef T06_DIAG_H
#define T06_DIAG_H

#include <stdbool.h>
#include <stdint.h>

#include "ads1115.h"
#include "t06_clock.h"
#include "t06_i2c_adapter.h"

typedef enum {
    T06_DIAG_UNCONFIGURED = 0, /* reset state; refuses everything */
    T06_DIAG_REFUSED = 1,      /* a precondition was missing at trigger time */
    T06_DIAG_ARMED = 2,        /* configured and triggered, nothing done yet */
    T06_DIAG_PROBE = 3,
    T06_DIAG_CONFIGURE = 4,
    T06_DIAG_START = 5,
    T06_DIAG_POLL = 6,
    T06_DIAG_RESULT = 7,
    T06_DIAG_DONE = 8,         /* terminal: one conversion observed */
    T06_DIAG_ABSENT = 9,       /* terminal: address NACKed */
    T06_DIAG_BUS_FAULT = 10,   /* terminal: bus error/timeout/short */
    T06_DIAG_CONFIG_FAULT = 11,/* terminal: config readback mismatch */
    T06_DIAG_BUSY_FAULT = 12,  /* terminal: ERR_BUSY at checked start */
    T06_DIAG_CLOCK_FAULT = 13, /* terminal: ERR_CLOCK (no observed elapsed) */
    T06_DIAG_POLL_FAULT = 14,  /* terminal: ERR_POLL_LIMIT */
    T06_DIAG_TIMEOUT_FAULT = 15/* terminal: ERR_TIMEOUT */
} t06_diag_state_t;

/* Everything a human reads in the debugger's Expressions view.  Requested and
 * observed timing are separate fields, as K4 requires. */
typedef struct {
    t06_diag_state_t state;
    ads1115_status_t last_status;      /* last driver-core status */
    ads1115_bus_status_t last_bus;     /* last adapter classification */
    uint16_t config_written;
    uint16_t config_readback;
    int16_t code;                      /* signed conversion code, 0 unless DONE */
    int32_t microvolts;                /* ideal arithmetic only, not calibrated */
    uint32_t requested_budget_us;      /* what was asked for */
    uint32_t observed_elapsed_us;      /* what the clock actually reported */
    uint32_t polls;                    /* successful readiness reads */
    uint32_t steps;                    /* state-machine steps taken */
    bool clock_supported;
    bool config_reviewed;
    bool triggered;
} t06_diag_obs_t;

typedef struct {
    /* PROPOSED, not measured: 7-bit address the module is expected to answer
     * on once ADDR is confirmed by inspection.  ADS1115_ADDR_GND (0x48) is the
     * intended arrangement, not an observed fact. */
    uint8_t addr7;
    ads1115_config_t config;
    uint32_t budget_us;
    /* Set true ONLY by a human after the wiring/electrical review passes. */
    bool hw_config_reviewed;
} t06_diag_cfg_t;

typedef struct {
    t06_diag_cfg_t cfg;
    ads1115_dev_t dev;
    t06_i2c_adapter_t *bus_adapter;
    t06_diag_obs_t obs;
    bool trigger;
} t06_diag_t;

/* Fill cfg with the proposed profile: 0x48, AIN0, +-4.096 V, single-shot,
 * 128 SPS, comparator disabled, budget from the project formula.
 * hw_config_reviewed is left FALSE.  Design choice, not measurement. */
void t06_diag_proposed_config(t06_diag_cfg_t *cfg);

/* Bind a diagnostic to an initialised adapter and clock.  Never starts
 * anything.  Leaves state UNCONFIGURED unless every precondition holds, in
 * which case it becomes ARMED-on-trigger only. */
void t06_diag_init(t06_diag_t *d, const t06_diag_cfg_t *cfg,
                   t06_i2c_adapter_t *adapter, const t06_clock_t *clock);

/* The deliberate human action.  Call from the debugger (set d->trigger, or
 * call this from a watch expression / button handler). */
void t06_diag_trigger(t06_diag_t *d);

/* Advance one step.  Returns the new state.  Performs no bus activity unless
 * the state machine has legitimately started.  Terminal states are sticky:
 * stepping a terminal state changes nothing and starts no retry. */
t06_diag_state_t t06_diag_step(t06_diag_t *d);

/* Run to a terminal state, bounded by max_steps.  Returns the final state. */
t06_diag_state_t t06_diag_run(t06_diag_t *d, uint32_t max_steps);

const char *t06_diag_state_name(t06_diag_state_t s);
bool t06_diag_is_terminal(t06_diag_state_t s);

#endif /* T06_DIAG_H */
