/*
 * t06_clock.h - monotonic microsecond clock for the T06-D1 diagnostic.
 *
 * K4 (driver/include/ads1115.h lines 110-120) requires: uint32_t, microseconds,
 * arbitrary origin, monotonic, free-running modulo 2^32, and no interval may
 * reach 2^31 us.
 *
 * The native host implementation remains explicitly unsupported.  The target
 * link replaces it with the TIMG12 backend, which explicitly requests and
 * reads back the nominal SYSOSC/MCLK/MFCLK conditions before exposing now_us.
 * It does not establish oscillator accuracy.  TIMG12 debug-halt behavior is
 * unresolved, so an interrupted debugger run is discarded by target main and
 * observed tick differences are never reported as wall-clock timing.
 */
#ifndef T06_CLOCK_H
#define T06_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    T06_CLOCK_OK = 0,
    /* No reviewed device-documented timer configuration exists yet. */
    T06_CLOCK_UNSUPPORTED_PLATFORM = 1,
    T06_CLOCK_BAD_ARG = 2
} t06_clock_status_t;

typedef struct {
    uint32_t (*now_us)(void *ctx); /* NULL while unsupported */
    void *ctx;
    bool supported;
    /* Target-only: required nominal clock controls were read back.  This is
     * a register observation, not a frequency measurement. */
    bool nominal_configured;
} t06_clock_t;

/* Attempt to bring up the platform clock.
 *
 * Native host: returns T06_CLOCK_UNSUPPORTED_PLATFORM, leaves now_us NULL and
 * supported false, and starts no timer.  Target: only returns OK after its
 * documented nominal-clock register checks pass. */
t06_clock_status_t t06_clock_init(t06_clock_t *out);

/* Stable name for a clock status.  Never NULL. */
const char *t06_clock_status_name(t06_clock_status_t s);

#endif /* T06_CLOCK_H */
