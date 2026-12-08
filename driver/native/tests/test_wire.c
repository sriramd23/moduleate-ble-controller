/*
 * test_wire.c - byte-level transactions, byte order, readback and bus faults.
 *
 * Expected frames are written as literals derived from SBAS444E sections
 * 7.5.2.1, 7.5.2.2 and 7.5.3 (pointer byte, then most significant byte
 * first), not by calling the production encoder.
 */

#include "test_harness.h"

#include <string.h>

#include "ads1115.h"
#include "mock_bus.h"

static ads1115_config_t bench_config(ads1115_channel_t channel)
{
    ads1115_config_t cfg;
    cfg.channel = channel;
    cfg.pga = ADS1115_PGA_4_096V;
    cfg.mode = ADS1115_MODE_SINGLE_SHOT;
    cfg.rate = ADS1115_DR_128SPS;
    cfg.comp_mode = ADS1115_COMP_MODE_TRADITIONAL;
    cfg.comp_pol = ADS1115_COMP_POL_ACTIVE_LOW;
    cfg.comp_lat = ADS1115_COMP_LAT_NONLATCHING;
    cfg.comp_que = ADS1115_COMP_QUE_DISABLE;
    return cfg;
}

/* ---------------------------------------------------------------- */

static void test_register_write_frame(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    const mock_frame_t *frame;
    /* Pointer byte 01b for Config (Table 8-1), then 0xAB, 0xCD MSB first. */
    static const uint8_t expected[3] = {0x01u, 0xABu, 0xCDu};

    mock_init(&mock);
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_CONFIG, 0xABCDu),
                 ADS1115_OK);
    frame = mock_last_frame(&mock);
    CHECK(frame != NULL);
    if (frame != NULL) {
        CHECK_EQ_U(frame->len, 3u);
        CHECK_EQ_U(frame->addr7, ADS1115_ADDR_GND);
        CHECK_BYTES(frame->bytes, expected, 3u);
    }

    /* Pointer values for the other three registers, Table 8-1. */
    mock_init(&mock);
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_LO_THRESH, 0x0000u),
                 ADS1115_OK);
    frame = mock_last_frame(&mock);
    if (frame != NULL) {
        CHECK_EQ_U(frame->bytes[0], 0x02u);
    }
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_HI_THRESH, 0x8000u),
                 ADS1115_OK);
    frame = mock_last_frame(&mock);
    if (frame != NULL) {
        CHECK_EQ_U(frame->bytes[0], 0x03u);
        CHECK_EQ_U(frame->bytes[1], 0x80u);
        CHECK_EQ_U(frame->bytes[2], 0x00u);
    }
}

static void test_config_write_frames(void)
{
    /* Bench profile words from test_encoding.c, on the wire with the Config
     * pointer byte in front.  OS is clear for a configuration write and set
     * for a single-shot start (section 7.4.2.1). */
    static const uint8_t write_ain0[3] = {0x01u, 0x43u, 0x83u};
    static const uint8_t start_ain0[3] = {0x01u, 0xC3u, 0x83u};
    static const uint8_t start_ain1[3] = {0x01u, 0xD3u, 0x83u};
    static const uint8_t start_ain2[3] = {0x01u, 0xE3u, 0x83u};
    static const uint8_t start_ain3[3] = {0x01u, 0xF3u, 0x83u};
    const uint8_t *starts[4];
    mock_bus_t mock;
    ads1115_dev_t dev;
    const mock_frame_t *frame;
    int i;

    starts[0] = start_ain0;
    starts[1] = start_ain1;
    starts[2] = start_ain2;
    starts[3] = start_ain3;

    mock_init(&mock);
    dev = mock_device(&mock, 0);
    {
        ads1115_config_t cfg = bench_config(ADS1115_CH_AIN0);
        CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_OK);
        frame = mock_last_frame(&mock);
        CHECK(frame != NULL);
        if (frame != NULL) {
            CHECK_BYTES(frame->bytes, write_ain0, 3u);
        }
    }

    for (i = 0; i < 4; i++) {
        ads1115_config_t cfg = bench_config((ads1115_channel_t)i);
        mock_init(&mock);
        dev = mock_device(&mock, 0);
        CHECK_STATUS(ads1115_start_single_shot(&dev, &cfg), ADS1115_OK);
        frame = mock_last_frame(&mock);
        CHECK(frame != NULL);
        if (frame != NULL) {
            CHECK_EQ_U(frame->len, 3u);
            CHECK_BYTES(frame->bytes, starts[i], 3u);
        }
    }
}

static void test_read_byte_order(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    uint16_t value = 0u;
    int16_t code = 0;
    const mock_frame_t *frame;

    /* Force the exact bytes the target would transmit, so the assembled word
     * is pinned at the wire level rather than through the mock's encoder. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0x12u;
    mock.raw_read_bytes[1] = 0x34u;
    dev = mock_device(&mock, 0);

    CHECK_STATUS(ads1115_read_register(&dev, ADS1115_REG_CONVERSION, &value),
                 ADS1115_OK);
    CHECK_EQ_U(value, 0x1234u); /* a byte swap would give 0x3412 */

    /* The pointer write that precedes the read is a single byte (section
     * 7.5.3), and the read requests exactly two bytes. */
    frame = mock_frame(&mock, 0);
    CHECK(frame != NULL);
    if (frame != NULL) {
        CHECK_EQ_U(frame->is_read, 0u);
        CHECK_EQ_U(frame->len, 1u);
        CHECK_EQ_U(frame->bytes[0], 0x00u); /* Conversion register pointer */
    }
    frame = mock_frame(&mock, 1);
    CHECK(frame != NULL);
    if (frame != NULL) {
        CHECK_EQ_U(frame->is_read, 1u);
        CHECK_EQ_U(frame->len, 2u);
    }

    /* Negative full scale on the wire. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0x80u;
    mock.raw_read_bytes[1] = 0x00u;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_read_conversion(&dev, &code), ADS1115_OK);
    CHECK_EQ(code, -32768);

    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0xFFu;
    mock.raw_read_bytes[1] = 0xFFu;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_read_conversion(&dev, &code), ADS1115_OK);
    CHECK_EQ(code, -1);

    /* Asymmetric value: catches a swap that symmetric patterns would hide. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0x01u;
    mock.raw_read_bytes[1] = 0x00u;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_read_conversion(&dev, &code), ADS1115_OK);
    CHECK_EQ(code, 256);
}

static void test_conversion_ready_bit(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    bool ready = true;

    /* Table 8-3: reading OS = 0 means a conversion is in progress. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0x43u; /* bit 15 clear */
    mock.raw_read_bytes[1] = 0x83u;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_conversion_ready(&dev, &ready), ADS1115_OK);
    CHECK_EQ(ready, false);

    /* OS = 1 means the device is not currently converting. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0xC3u; /* bit 15 set */
    mock.raw_read_bytes[1] = 0x83u;
    dev = mock_device(&mock, 0);
    ready = false;
    CHECK_STATUS(ads1115_conversion_ready(&dev, &ready), ADS1115_OK);
    CHECK_EQ(ready, true);
}

static void test_verify_config_stable_mask(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    ads1115_config_t cfg = bench_config(ADS1115_CH_AIN0);
    uint16_t raw = 0u;

    /* Device reports 0xC383: the AIN0 bench word with OS set because it is
     * idle.  OS is excluded from the comparison, so this must verify. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0xC3u;
    mock.raw_read_bytes[1] = 0x83u;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_verify_config(&dev, &cfg, &raw), ADS1115_OK);
    CHECK_EQ_U(raw, 0xC383u);

    /* Same word with OS clear (mid-conversion) must also verify. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0x43u;
    mock.raw_read_bytes[1] = 0x83u;
    dev = mock_device(&mock, 0);
    raw = 0u;
    CHECK_STATUS(ads1115_verify_config(&dev, &cfg, &raw), ADS1115_OK);
    CHECK_EQ_U(raw, 0x4383u);

    /* Device reports the AIN1 word: a genuine mismatch inside the stable
     * mask.  This is the wrong-channel defect class of moduleate.md
     * section 6. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0xD3u;
    mock.raw_read_bytes[1] = 0x83u;
    dev = mock_device(&mock, 0);
    raw = 0u;
    CHECK_STATUS(ads1115_verify_config(&dev, &cfg, &raw),
                 ADS1115_ERR_CONFIG_MISMATCH);
    /* The bytes actually read are still reported, so a mismatch can be
     * investigated from the record. */
    CHECK_EQ_U(raw, 0xD383u);

    /* A single wrong low-order bit (comparator queue) must also be caught. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0xC3u;
    mock.raw_read_bytes[1] = 0x82u;
    dev = mock_device(&mock, 0);
    raw = 0u;
    CHECK_STATUS(ads1115_verify_config(&dev, &cfg, &raw),
                 ADS1115_ERR_CONFIG_MISMATCH);
    CHECK_EQ_U(raw, 0xC382u);

    /* The device reset word is a differential configuration; verifying a
     * single-ended expectation against it must fail, not pass. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0x85u;
    mock.raw_read_bytes[1] = 0x83u;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_verify_config(&dev, &cfg, NULL),
                 ADS1115_ERR_CONFIG_MISMATCH);
}

static void test_threshold_frames(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    ads1115_config_t cfg = bench_config(ADS1115_CH_AIN0);
    const mock_frame_t *frame;
    /* Section 8.1.4: conversion-ready needs Hi_thresh MSB 1, Lo_thresh MSB 0. */
    static const uint8_t lo_rdy[3] = {0x02u, 0x00u, 0x00u};
    static const uint8_t hi_rdy[3] = {0x03u, 0x80u, 0x00u};
    /* Section 8.1.4 reset values. */
    static const uint8_t lo_default[3] = {0x02u, 0x80u, 0x00u};
    static const uint8_t hi_default[3] = {0x03u, 0x7Fu, 0xFFu};

    /* COMP_QUE = 11b disables the comparator and puts ALERT/RDY in
     * high impedance (Table 8-3), so ready mode is refused. */
    cfg.comp_que = ADS1115_COMP_QUE_DISABLE;
    mock_init(&mock);
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_enable_conversion_ready(&dev, &cfg),
                 ADS1115_ERR_UNSUPPORTED);
    CHECK_EQ_U(mock.write_calls, 0u); /* refused before touching the bus */

    cfg.comp_que = ADS1115_COMP_QUE_1;
    mock_init(&mock);
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_enable_conversion_ready(&dev, &cfg), ADS1115_OK);
    CHECK_EQ_U(mock.log_len, 2u);
    frame = mock_frame(&mock, 0);
    if (frame != NULL) {
        CHECK_BYTES(frame->bytes, lo_rdy, 3u);
    }
    frame = mock_frame(&mock, 1);
    if (frame != NULL) {
        CHECK_BYTES(frame->bytes, hi_rdy, 3u);
    }

    mock_init(&mock);
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_restore_default_thresholds(&dev), ADS1115_OK);
    CHECK_EQ_U(mock.log_len, 2u);
    frame = mock_frame(&mock, 0);
    if (frame != NULL) {
        CHECK_BYTES(frame->bytes, lo_default, 3u);
    }
    frame = mock_frame(&mock, 1);
    if (frame != NULL) {
        CHECK_BYTES(frame->bytes, hi_default, 3u);
    }
}

static void test_bus_fault_classification(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    uint16_t value = 0xFFFFu;
    int16_t code = 123;
    ads1115_config_t cfg = bench_config(ADS1115_CH_AIN0);

    /* Absent device: the address byte is not acknowledged (section 7.5.1).
     * This is the F1 fault class of moduleate.md section 6. */
    mock_init(&mock);
    mock.write_status = ADS1115_BUS_NACK;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_NACK);
    CHECK_STATUS(ads1115_read_register(&dev, ADS1115_REG_CONFIG, &value),
                 ADS1115_ERR_NACK);
    CHECK_EQ_U(value, 0u); /* output defined on error */

    /* NACK on the data phase only: the pointer write succeeds, the read does
     * not.  The distinct status must survive. */
    mock_init(&mock);
    mock.read_status = ADS1115_BUS_NACK;
    dev = mock_device(&mock, 0);
    code = 123;
    CHECK_STATUS(ads1115_read_conversion(&dev, &code), ADS1115_ERR_NACK);
    CHECK_EQ(code, 0);

    /* Short transfer must be distinguishable from a NACK. */
    mock_init(&mock);
    mock.read_status = ADS1115_BUS_SHORT;
    dev = mock_device(&mock, 0);
    value = 0xFFFFu;
    CHECK_STATUS(ads1115_read_register(&dev, ADS1115_REG_CONFIG, &value),
                 ADS1115_ERR_SHORT_TRANSFER);
    CHECK_EQ_U(value, 0u);

    mock_init(&mock);
    mock.write_status = ADS1115_BUS_SHORT;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_SHORT_TRANSFER);

    /* A held line or peripheral fault, and the adapter's own transaction
     * timeout, both surface as a bus error - and crucially NOT as
     * ADS1115_ERR_TIMEOUT, which is reserved for the conversion deadline. */
    mock_init(&mock);
    mock.write_status = ADS1115_BUS_ERROR;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_BUS);

    mock_init(&mock);
    mock.write_status = ADS1115_BUS_TIMEOUT;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_BUS);

    /* An adapter returning a value outside the documented enum is treated as
     * a fault, never as success. */
    mock_init(&mock);
    mock.write_status = (ads1115_bus_status_t)99;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_BUS);

    /* Addressing a device that is not there: the mock answers only on its own
     * address, so a different (still legal) ADS111x address NACKs. */
    mock_init(&mock);
    dev = mock_device(&mock, 0);
    dev.addr7 = ADS1115_ADDR_VDD;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_NACK);

    /* Failure that appears only on a later transfer: the pointer write of a
     * read succeeds and the read itself fails. */
    mock_init(&mock);
    mock.write_status = ADS1115_BUS_ERROR;
    mock.write_fail_from_call = 2u;
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_OK);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_BUS);
}

static void test_identical_successive_samples(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    int16_t first = 0;
    int16_t second = 0;

    /* moduleate.md section 5: freshness comes from conversion sequencing, not
     * from requiring successive DC codes to differ.  Two identical readings
     * of a static ladder tap are both valid and must both succeed. */
    mock_init(&mock);
    mock.use_raw_read = 1;
    mock.raw_read_bytes[0] = 0x14u;
    mock.raw_read_bytes[1] = 0xA0u; /* 0x14A0 = 5280 */
    dev = mock_device(&mock, 0);

    CHECK_STATUS(ads1115_read_conversion(&dev, &first), ADS1115_OK);
    CHECK_STATUS(ads1115_read_conversion(&dev, &second), ADS1115_OK);
    CHECK_EQ(first, 5280);
    CHECK_EQ(second, 5280);
    CHECK_EQ(first, second);
}

void register_wire_tests(void)
{
    test_register("wire/register_write_frame", test_register_write_frame);
    test_register("wire/config_write_frames", test_config_write_frames);
    test_register("wire/read_byte_order", test_read_byte_order);
    test_register("wire/conversion_ready_bit", test_conversion_ready_bit);
    test_register("wire/verify_config_stable_mask",
                  test_verify_config_stable_mask);
    test_register("wire/threshold_frames", test_threshold_frames);
    test_register("wire/bus_fault_classification",
                  test_bus_fault_classification);
    test_register("wire/identical_successive_samples",
                  test_identical_successive_samples);
}
