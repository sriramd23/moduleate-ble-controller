/*
 * t06_clock_mspm0.c - MSPM0 clock backend: deliberately unsupported.
 *
 * See t06_clock.h for the five device-documentation questions that block this
 * file, and the batch-9 review item 3 that requires them answered first.
 *
 * AGENTS.md: "No default-to-success: unimplemented backends raise an explicit
 * unsupported error."  That is exactly what this does.  It does not start a
 * timer, does not return a counter, and does not fall back to a loop counter
 * or any other invented time source.
 */
#include "t06_clock.h"

t06_clock_status_t t06_clock_init(t06_clock_t *out)
{
    if (out == NULL) {
        return T06_CLOCK_BAD_ARG;
    }
    out->now_us = NULL;
    out->ctx = NULL;
    out->supported = false;
    out->nominal_configured = false;
    return T06_CLOCK_UNSUPPORTED_PLATFORM;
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
