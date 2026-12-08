/*
 * t06_i2c_adapter.h - bounded K4 bus adapter for the T06-D1 diagnostic.
 *
 * Supplies ads1115_bus_t::write / ads1115_bus_t::read.  The accepted driver
 * core and driver/include/ads1115.h are READ-ONLY to this task; nothing here
 * changes K4 semantics, it only satisfies them.
 *
 * Two independent bounds cover every hardware poll of a transaction, from
 * admission through the final idle wait:
 *
 *   (a) ONE transaction-wide microsecond deadline, measured from the start of
 *       the call with the injected clock (not restarted per byte or phase);
 *   (b) ONE transaction-wide poll budget (max_iterations) that does not
 *       consult the clock, so a frozen clock still terminates.
 *
 * Cleanup after a failure has its own pair: cleanup_iterations polls and
 * transaction_timeout_us measured from cleanup start.  Neither bound is a
 * wall-clock safety guarantee, and neither is a watchdog.
 *
 * Per-poll precedence: NACK > ERROR > DEADLINE > readiness > poll budget.
 * Readiness observed at or after the deadline is NOT success.
 *
 * No retry: every failure classifies once and returns.  This diagnostic never
 * treats controller-disable/reset state as evidence that the physical I2C bus
 * recovered: abort_flush() permanently latches bus_unresolved for this
 * adapter instance.  A fresh target reset and a fresh, human-gated diagnostic
 * start are required before another transfer may be attempted.
 *
 * Single owner (K4): one adapter instance per controller, not re-entrant, not
 * called from interrupts.  No global state.
 */
#ifndef T06_I2C_ADAPTER_H
#define T06_I2C_ADAPTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ads1115.h"
#include "t06_i2c_hal.h"

/* Largest transfer accepted.  The driver core moves at most 3 bytes. */
#define T06_I2C_MAX_LEN 8u

/* Why a wait ended.  Recorded for debugger inspection; the K4 status returned
 * to the core is deliberately coarser. */
typedef enum {
    T06_WAIT_OK = 0,
    T06_WAIT_DEADLINE = 1,  /* (a) tripped: transaction clock budget spent */
    T06_WAIT_GUARD = 2,     /* (b) tripped: poll budget spent, clock suspect */
    T06_WAIT_ERROR = 3,     /* controller error flag observed */
    T06_WAIT_NACK = 4,      /* target NACK observed */
    T06_WAIT_ENDED = 5,     /* controller went idle before the phase finished */
    T06_WAIT_REJECTED = 6   /* refused before start_transfer (args/admission) */
} t06_wait_result_t;

typedef struct {
    uint32_t transaction_timeout_us; /* 1 .. 2^31-1 */
    uint32_t max_iterations;         /* polls per transaction, nonzero */
    uint32_t cleanup_iterations;     /* polls per cleanup, nonzero */
} t06_i2c_cfg_t;

/* Debugger-visible counters.  Diagnostic aids, not evidence of correctness. */
typedef struct {
    uint32_t transfers;          /* start_transfer calls */
    uint32_t rejected;           /* refused before start_transfer */
    uint32_t deadline_trips;
    uint32_t guard_trips;
    uint32_t nacks;
    uint32_t errors;
    uint32_t short_transfers;
    uint32_t stale_flushes;      /* stale FIFO/status cleared before a transfer */
    uint32_t cleanup_incomplete; /* local cleanup itself hit a bound */
    uint32_t recovery_lockouts;  /* abort latched no-retry physical lockout */
    uint32_t polls;              /* polls used by the last transaction */
    t06_wait_result_t last_wait;
    ads1115_bus_status_t last_status;
    uint32_t last_observed_us;   /* observed duration of the last transaction */
} t06_i2c_stats_t;

typedef struct {
    t06_i2c_hal_t hal;
    t06_i2c_cfg_t cfg;
    uint32_t (*now_us)(void *ctx);
    void *now_ctx;
    bool ready;          /* false until t06_i2c_adapter_init() validates */
    bool bus_unresolved; /* abort occurred; only a fresh target reset clears it */
    t06_i2c_stats_t stats;
} t06_i2c_adapter_t;

/* Validate and initialise.  Returns false (leaving ready == false) if any
 * callback is NULL or any bound is zero/out of range.  A non-ready adapter
 * refuses every transfer with ADS1115_BUS_ERROR and performs no bus activity. */
bool t06_i2c_adapter_init(t06_i2c_adapter_t *ad, const t06_i2c_hal_t *hal,
                          const t06_i2c_cfg_t *cfg,
                          uint32_t (*now_us)(void *ctx), void *now_ctx);

/* K4 vtable entry points. */
ads1115_bus_status_t t06_i2c_write(void *ctx, uint8_t addr7,
                                   const uint8_t *data, size_t len);
ads1115_bus_status_t t06_i2c_read(void *ctx, uint8_t addr7, uint8_t *data,
                                  size_t len);

/* Populate an ads1115_bus_t that routes to this adapter.  yield stays NULL. */
void t06_i2c_bind(t06_i2c_adapter_t *ad, ads1115_bus_t *bus);

#endif /* T06_I2C_ADAPTER_H */
