/*
 * mock_bus.h - scriptable software stand-in for an I2C adapter and clock.
 *
 * This mock exists to exercise driver logic.  It is NOT a model of ADS1115
 * silicon, timing or analog behaviour, and no output produced through it may
 * be recorded as hardware evidence (AGENTS.md: "No mock or synthetic output
 * may be stored or described as physical evidence").
 *
 * It emulates only what the datasheet states about the interface:
 *   - an Address Pointer register with P[1:0] (SBAS444E section 8.1.1)
 *   - four 16-bit registers, transferred most significant byte first
 *     (sections 7.5.2.1, 7.5.2.2)
 *   - the OS bit reading 0 while converting and 1 when not converting
 *     (Table 8-3, section 7.4.2.1)
 */

#ifndef MOCK_BUS_H
#define MOCK_BUS_H

#include <stddef.h>
#include <stdint.h>

#include "ads1115.h"

#define MOCK_LOG_CAPACITY 64
#define MOCK_MAX_FRAME 8

typedef struct {
    uint8_t bytes[MOCK_MAX_FRAME];
    size_t len;
    int is_read; /* 0 = controller wrote, 1 = controller read */
    uint8_t addr7;
} mock_frame_t;

typedef struct {
    /* ---- emulated device state ---- */
    uint8_t pointer;   /* Address Pointer P[1:0] */
    uint16_t reg[4];   /* Conversion, Config, Lo_thresh, Hi_thresh */
    uint8_t addr7;     /* address this mock answers on */

    /* Number of Config reads that report OS = 0 (converting) after a
     * single-shot start.  A test sets busy_polls_on_start; observing a Config
     * write with OS = 1 loads it into busy_polls_remaining, which each Config
     * read then decrements.  0 means the device is ready on the first poll.
     * When always_busy is non-zero the device never reports ready. */
    uint32_t busy_polls_on_start;
    uint32_t busy_polls_remaining;
    int always_busy;

    /* ---- raw wire override ---- */
    /* When use_raw_read is non-zero, every read returns raw_read_bytes
     * verbatim instead of the register file.  Used to pin byte order at the
     * wire level without going through the mock's own encoder. */
    int use_raw_read;
    uint8_t raw_read_bytes[MOCK_MAX_FRAME];

    /* ---- fault injection ---- */
    ads1115_bus_status_t write_status; /* status returned by write() */
    ads1115_bus_status_t read_status;  /* status returned by read() */
    /* Fail only from the Nth call onward (1-based); 0 disables the delay and
     * applies the status from the first call. */
    uint32_t write_fail_from_call;
    uint32_t read_fail_from_call;

    /* ---- clock ---- */
    uint32_t now_us;   /* value returned by the next now_us() call */
    uint32_t step_us;  /* added after each now_us() call; 0 freezes the clock */
    /* Scripted callback durations, independent of clock sampling frequency. */
    uint32_t write_duration_us;
    uint32_t read_duration_us;
    uint32_t yield_duration_us;

    /* ---- counters and capture ---- */
    uint32_t write_calls;
    uint32_t read_calls;
    uint32_t now_calls;
    uint32_t yield_calls;
    mock_frame_t log[MOCK_LOG_CAPACITY];
    size_t log_len;
    int log_overflow;
} mock_bus_t;

/* Initialises a mock in a benign default state: address 0x48, datasheet
 * reset register values, healthy bus, clock stepping 1000 us per call and a
 * device that is ready immediately. */
void mock_init(mock_bus_t *mock);

/* Builds a device handle bound to this mock.  yield_enabled selects whether
 * the optional yield hook is supplied, so both branches are exercised. */
ads1115_dev_t mock_device(mock_bus_t *mock, int yield_enabled);

/* Returns the most recent logged frame, or NULL if none. */
const mock_frame_t *mock_last_frame(const mock_bus_t *mock);

/* Returns the nth logged frame (0-based), or NULL if out of range. */
const mock_frame_t *mock_frame(const mock_bus_t *mock, size_t index);

#endif /* MOCK_BUS_H */
