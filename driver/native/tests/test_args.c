/*
 * test_args.c - malformed and unsupported arguments.
 *
 * Contract K4: "Invalid args leave outputs defined and return a documented
 * status."  Every case here pre-loads each output with a sentinel and checks
 * that the failure path overwrote it with the documented value, so a caller
 * can never act on stale data after an error.
 */

#include "test_harness.h"

#include "ads1115.h"
#include "mock_bus.h"

static ads1115_config_t bench_config(void)
{
    ads1115_config_t cfg;
    cfg.channel = ADS1115_CH_AIN0;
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

static void test_null_arguments(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    ads1115_config_t cfg = bench_config();
    ads1115_config_t decoded;
    uint16_t value = 0xBEEFu;
    int16_t code = 99;
    int32_t lsb = 77;
    int64_t pv = 55;
    uint16_t sps = 33;
    uint32_t deadline = 11u;
    bool ready = true;

    mock_init(&mock);
    dev = mock_device(&mock, 0);

    CHECK_STATUS(ads1115_encode_config(NULL, &value), ADS1115_ERR_ARG);
    CHECK_EQ_U(value, 0u);
    CHECK_STATUS(ads1115_encode_config(&cfg, NULL), ADS1115_ERR_ARG);

    CHECK_STATUS(ads1115_decode_config(0x4383u, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_decode_conversion(0x1234u, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_project_gain_check(NULL), ADS1115_ERR_ARG);

    CHECK_STATUS(ads1115_lsb_picovolts(ADS1115_PGA_4_096V, NULL),
                 ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_code_to_picovolts(ADS1115_PGA_4_096V, 1, NULL),
                 ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_rate_sps(ADS1115_DR_128SPS, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_conversion_deadline_us(ADS1115_DR_128SPS, NULL),
                 ADS1115_ERR_ARG);

    CHECK_STATUS(ads1115_read_register(&dev, ADS1115_REG_CONFIG, NULL),
                 ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_conversion_ready(&dev, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_read_conversion(&dev, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_read_single_shot(&dev, &cfg, 25625u, NULL, NULL),
                 ADS1115_ERR_ARG);

    /* NULL device on every bus-touching entry point. */
    CHECK_STATUS(ads1115_write_register(NULL, ADS1115_REG_CONFIG, 0u),
                 ADS1115_ERR_ARG);
    value = 0xBEEFu;
    CHECK_STATUS(ads1115_read_register(NULL, ADS1115_REG_CONFIG, &value),
                 ADS1115_ERR_ARG);
    CHECK_EQ_U(value, 0u);
    CHECK_STATUS(ads1115_write_config(NULL, &cfg), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_verify_config(NULL, &cfg, &value), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_start_single_shot(NULL, &cfg), ADS1115_ERR_ARG);
    ready = true;
    CHECK_STATUS(ads1115_conversion_ready(NULL, &ready), ADS1115_ERR_ARG);
    CHECK_EQ(ready, false);
    code = 99;
    CHECK_STATUS(ads1115_read_conversion(NULL, &code), ADS1115_ERR_ARG);
    CHECK_EQ(code, 0);
    code = 99;
    CHECK_STATUS(ads1115_read_single_shot(NULL, &cfg, 25625u, &code, NULL),
                 ADS1115_ERR_ARG);
    CHECK_EQ(code, 0);
    CHECK_STATUS(ads1115_enable_conversion_ready(NULL, &cfg), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_restore_default_thresholds(NULL), ADS1115_ERR_ARG);

    /* NULL config where one is required. */
    CHECK_STATUS(ads1115_write_config(&dev, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_verify_config(&dev, NULL, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_start_single_shot(&dev, NULL), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_enable_conversion_ready(&dev, NULL), ADS1115_ERR_ARG);
    code = 99;
    CHECK_STATUS(ads1115_read_single_shot(&dev, NULL, 25625u, &code, NULL),
                 ADS1115_ERR_ARG);
    CHECK_EQ(code, 0);

    /* Nothing above should have reached the bus. */
    CHECK_EQ_U(mock.write_calls, 0u);
    CHECK_EQ_U(mock.read_calls, 0u);

    /* Sentinels that must have been cleared by the failing calls. */
    CHECK_STATUS(ads1115_lsb_picovolts((ads1115_pga_t)9, &lsb),
                 ADS1115_ERR_ARG);
    CHECK_EQ(lsb, 0);
    CHECK_STATUS(ads1115_code_to_picovolts((ads1115_pga_t)9, 1, &pv),
                 ADS1115_ERR_ARG);
    CHECK_EQ(pv, 0);
    CHECK_STATUS(ads1115_rate_sps((ads1115_rate_t)8, &sps), ADS1115_ERR_ARG);
    CHECK_EQ_U(sps, 0u);
    CHECK_STATUS(ads1115_conversion_deadline_us((ads1115_rate_t)8, &deadline),
                 ADS1115_ERR_ARG);
    CHECK_EQ_U(deadline, 0u);
    CHECK_STATUS(ads1115_decode_config(0x0383u, &decoded),
                 ADS1115_ERR_UNSUPPORTED);
    /* Even on the unsupported path the structure is left defined. */
    CHECK_EQ(decoded.channel, ADS1115_CH_AIN0);
    CHECK_EQ(decoded.pga, ADS1115_PGA_6_144V);
}

static void test_incomplete_adapter(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    ads1115_config_t cfg = bench_config();

    /* A partial vtable is rejected at every entry point, including calls
     * that would not themselves consult the missing member.  Failing at
     * setup is better than failing deep inside a run. */
    mock_init(&mock);
    dev = mock_device(&mock, 0);
    dev.bus.write = NULL;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_ARG);

    dev = mock_device(&mock, 0);
    dev.bus.read = NULL;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_ARG);

    dev = mock_device(&mock, 0);
    dev.bus.now_us = NULL;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_CONFIG, 0u),
                 ADS1115_ERR_ARG);

    /* A NULL yield hook is legal and must not be treated as incomplete. */
    dev = mock_device(&mock, 0);
    CHECK(dev.bus.yield == NULL);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_OK);
}

static void test_address_validation(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    ads1115_config_t cfg = bench_config();
    uint8_t addr;

    /* Not a 7-bit address at all. */
    mock_init(&mock);
    dev = mock_device(&mock, 0);
    dev.addr7 = 0x90u; /* the 8-bit form of 0x48, a common mistake */
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_ARG);
    CHECK_EQ_U(mock.write_calls, 0u);

    dev.addr7 = 0xFFu;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_ARG);

    /* Legal 7-bit addresses that no ADS111x can occupy.  Table 7-2 lists
     * exactly four; anything else cannot be this part. */
    dev.addr7 = 0x47u;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_UNSUPPORTED);
    dev.addr7 = 0x4Cu;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_UNSUPPORTED);
    dev.addr7 = 0x00u;
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_UNSUPPORTED);
    CHECK_EQ_U(mock.write_calls, 0u);

    /* All four strap addresses pass validation.  Which one the received
     * breakout actually uses is a hardware inspection result (Q02/Q04), so
     * the driver must not hard-code 0x48. */
    for (addr = ADS1115_ADDR_GND; addr <= ADS1115_ADDR_SCL; addr++) {
        mock_init(&mock);
        mock.addr7 = addr;
        dev = mock_device(&mock, 0);
        CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_OK);
    }
    CHECK_EQ_U(ADS1115_ADDR_GND, 0x48u);
    CHECK_EQ_U(ADS1115_ADDR_VDD, 0x49u);
    CHECK_EQ_U(ADS1115_ADDR_SDA, 0x4Au);
    CHECK_EQ_U(ADS1115_ADDR_SCL, 0x4Bu);
}

static void test_out_of_range_config_fields(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    ads1115_config_t cfg;
    uint16_t raw;

    mock_init(&mock);
    dev = mock_device(&mock, 0);

    /* One out-of-range field at a time; each must be rejected and must not
     * reach the bus. */
    cfg = bench_config();
    cfg.channel = (ads1115_channel_t)4;
    raw = 0xFFFFu;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);
    CHECK_EQ_U(raw, 0u);
    CHECK_STATUS(ads1115_write_config(&dev, &cfg), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.channel = (ads1115_channel_t)-1;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.pga = (ads1115_pga_t)6; /* duplicate +-0.256 V encoding, not offered */
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_project_gain_check(&cfg), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.mode = (ads1115_mode_t)2;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.rate = (ads1115_rate_t)8;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.comp_mode = (ads1115_comp_mode_t)2;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.comp_pol = (ads1115_comp_pol_t)2;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.comp_lat = (ads1115_comp_lat_t)2;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);

    cfg = bench_config();
    cfg.comp_que = (ads1115_comp_que_t)4;
    CHECK_STATUS(ads1115_encode_config(&cfg, &raw), ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_enable_conversion_ready(&dev, &cfg), ADS1115_ERR_ARG);

    CHECK_EQ_U(mock.write_calls, 0u);
}

static void test_invalid_register_pointer(void)
{
    mock_bus_t mock;
    ads1115_dev_t dev;
    uint16_t value = 0xBEEFu;

    /* P[1:0] has four legal values (Table 8-1).  A larger pointer would
     * silently alias after masking, so it is refused instead. */
    mock_init(&mock);
    dev = mock_device(&mock, 0);
    CHECK_STATUS(ads1115_write_register(&dev, (ads1115_reg_t)4, 0u),
                 ADS1115_ERR_ARG);
    CHECK_STATUS(ads1115_read_register(&dev, (ads1115_reg_t)255, &value),
                 ADS1115_ERR_ARG);
    CHECK_EQ_U(value, 0u);
    CHECK_EQ_U(mock.write_calls, 0u);

    /* Validate BEFORE narrowing: these used to alias valid byte pointers. */
    {
        const int invalid[] = {-1, -256, 256, 257, 258, 259, 65536};
        size_t i;
        for (i = 0u; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
            value = 0xBEEFu;
            CHECK_STATUS(ads1115_read_register(&dev, (ads1115_reg_t)invalid[i], &value), ADS1115_ERR_ARG);
            CHECK_EQ_U(value, 0u);
            CHECK_STATUS(ads1115_write_register(&dev, (ads1115_reg_t)invalid[i], 0u), ADS1115_ERR_ARG);
        }
        CHECK_EQ_U(mock.write_calls, 0u);
        CHECK_EQ_U(mock.read_calls, 0u);
    }

    /* Table 8-2: Conversion is a legal READ pointer but read-only. */
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_CONVERSION, 0u),
                 ADS1115_ERR_UNSUPPORTED);
    CHECK_EQ_U(mock.write_calls, 0u);
    CHECK_STATUS(ads1115_read_register(&dev, ADS1115_REG_CONVERSION, &value), ADS1115_OK);
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_CONFIG, 0u),
                 ADS1115_OK);
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_LO_THRESH, 0u),
                 ADS1115_OK);
    CHECK_STATUS(ads1115_write_register(&dev, ADS1115_REG_HI_THRESH, 0u),
                 ADS1115_OK);
}

static void test_status_names(void)
{
    /* Diagnostics must never hand a NULL string to a logger, including for a
     * value outside the enum. */
    CHECK(ads1115_status_name(ADS1115_OK) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_ARG) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_UNSUPPORTED) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_NACK) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_SHORT_TRANSFER) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_BUS) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_TIMEOUT) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_CONFIG_MISMATCH) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_CLOCK) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_POLL_LIMIT) != NULL);
    CHECK(ads1115_status_name(ADS1115_ERR_BUSY) != NULL);
    CHECK(ads1115_status_name((ads1115_status_t)12345) != NULL);

    /* Distinct statuses must have distinct names, or a log cannot tell a bus
     * fault from a deadline. */
    CHECK(ads1115_status_name(ADS1115_ERR_BUS) !=
          ads1115_status_name(ADS1115_ERR_TIMEOUT));
    CHECK(ads1115_status_name(ADS1115_ERR_TIMEOUT) !=
          ads1115_status_name(ADS1115_ERR_CLOCK));
}

void register_argument_tests(void)
{
    test_register("args/null_arguments", test_null_arguments);
    test_register("args/incomplete_adapter", test_incomplete_adapter);
    test_register("args/address_validation", test_address_validation);
    test_register("args/out_of_range_config_fields",
                  test_out_of_range_config_fields);
    test_register("args/invalid_register_pointer",
                  test_invalid_register_pointer);
    test_register("args/status_names", test_status_names);
}
