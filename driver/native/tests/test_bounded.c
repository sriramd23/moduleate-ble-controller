/* Native timing regressions. Scripted transfer durations are independent of
 * how many times production code samples its clock. No hardware evidence. */
#include "test_harness.h"
#include "ads1115.h"
#include "mock_bus.h"

static ads1115_config_t bench_config(ads1115_channel_t channel)
{
    ads1115_config_t cfg = {0};
    cfg.channel = channel;
    cfg.pga = ADS1115_PGA_4_096V;
    cfg.mode = ADS1115_MODE_SINGLE_SHOT;
    cfg.rate = ADS1115_DR_128SPS;
    cfg.comp_que = ADS1115_COMP_QUE_DISABLE;
    return cfg;
}

static void timed_mock(mock_bus_t *mock)
{
    mock_init(mock);
    mock->step_us = 0u;
    mock->read_duration_us = 1000u;
    mock->reg[0] = 100u;
}

static void test_immediate_ready(void)
{
    mock_bus_t m;
    ads1115_dev_t d;
    ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
    int16_t code = -1;
    uint32_t polls = 99u;
    timed_mock(&m);
    d = mock_device(&m, 0);
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, 3001u, &code, &polls), ADS1115_OK);
    CHECK_EQ(code, 100);
    CHECK_EQ_U(polls, 1u);
    CHECK_EQ_U(m.now_us, 3000u); /* preflight + ready + result */
    CHECK_EQ_U(m.read_calls, 3u);
    CHECK_EQ_U(m.write_calls, 4u);
}

static void test_result_deadline_before_at_after(void)
{
    const uint32_t deadlines[3] = {3001u, 3000u, 2999u};
    int i;
    for (i = 0; i < 3; i++) {
        mock_bus_t m;
        ads1115_dev_t d;
        ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
        int16_t code = 77;
        uint32_t polls = 99u;
        timed_mock(&m);
        d = mock_device(&m, 0);
        CHECK_STATUS(ads1115_read_single_shot(&d, &c, deadlines[i], &code, &polls),
                     i == 0 ? ADS1115_OK : ADS1115_ERR_TIMEOUT);
        CHECK_EQ(code, i == 0 ? 100 : 0);
        CHECK_EQ_U(polls, 1u);
        CHECK_EQ_U(m.now_us, 3000u);
    }
}

static void test_ready_at_or_after_deadline_rejected(void)
{
    const uint32_t deadlines[2] = {2000u, 1999u};
    int i;
    for (i = 0; i < 2; i++) {
        mock_bus_t m;
        ads1115_dev_t d;
        ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
        int16_t code = 77;
        uint32_t polls = 0u;
        timed_mock(&m);
        d = mock_device(&m, 0);
        CHECK_STATUS(ads1115_read_single_shot(&d, &c, deadlines[i], &code, &polls),
                     ADS1115_ERR_TIMEOUT);
        CHECK_EQ(code, 0);
        CHECK_EQ_U(polls, 1u);
        CHECK_EQ_U(m.read_calls, 2u); /* no result fetch */
    }
}

static void test_start_time_is_in_budget(void)
{
    mock_bus_t m;
    ads1115_dev_t d;
    ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
    int16_t code = 77;
    uint32_t polls = 99u;
    timed_mock(&m);
    m.write_duration_us = 1000u;
    d = mock_device(&m, 0);
    /* preflight pointer + read + start write = 3000 us */
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, 3000u, &code, &polls), ADS1115_ERR_TIMEOUT);
    CHECK_EQ(code, 0);
    CHECK_EQ_U(polls, 0u);
    CHECK_EQ_U(m.write_calls, 2u);
    CHECK_EQ_U(m.read_calls, 1u);
}

static void test_counter_rollover(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        mock_bus_t m;
        ads1115_dev_t d;
        ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
        int16_t code = 77;
        timed_mock(&m);
        m.now_us = UINT32_MAX - 999u; /* wrap after preflight */
        d = mock_device(&m, 0);
        CHECK_STATUS(ads1115_read_single_shot(&d, &c, i == 0 ? 3001u : 3000u, &code, NULL),
                     i == 0 ? ADS1115_OK : ADS1115_ERR_TIMEOUT);
        CHECK_EQ(code, i == 0 ? 100 : 0);
        CHECK_EQ_U(m.now_us, 2000u);
    }
}

static void test_stuck_busy_expires(void)
{
    mock_bus_t m;
    ads1115_dev_t d;
    ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
    int16_t code = 77;
    uint32_t polls = 0u;
    timed_mock(&m);
    m.busy_polls_on_start = UINT32_MAX;
    d = mock_device(&m, 0);
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, 25625u, &code, &polls), ADS1115_ERR_TIMEOUT);
    CHECK_EQ(code, 0);
    CHECK_EQ_U(polls, 25u);
    CHECK_EQ_U(m.read_calls, 26u); /* includes preflight */
    CHECK_EQ_U(m.now_us, 26000u);
}

static void test_poll_guard_classification(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        mock_bus_t m;
        ads1115_dev_t d;
        ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
        int16_t code = 77;
        uint32_t polls = 0u;
        timed_mock(&m);
        m.read_duration_us = (uint32_t)i; /* 0 frozen; 1 advancing */
        m.busy_polls_on_start = UINT32_MAX;
        d = mock_device(&m, 0);
        CHECK_STATUS(ads1115_read_single_shot(&d, &c, ADS1115_MAX_TIMEOUT_US, &code, &polls),
                     i == 0 ? ADS1115_ERR_CLOCK : ADS1115_ERR_POLL_LIMIT);
        CHECK_EQ(code, 0);
        CHECK_EQ_U(polls, ADS1115_MAX_READY_POLLS);
    }
}

static void test_bus_failure_not_retried(void)
{
    const ads1115_bus_status_t faults[3] = {ADS1115_BUS_NACK, ADS1115_BUS_SHORT, ADS1115_BUS_TIMEOUT};
    const ads1115_status_t expected[3] = {ADS1115_ERR_NACK, ADS1115_ERR_SHORT_TRANSFER, ADS1115_ERR_BUS};
    int i;
    for (i = 0; i < 3; i++) {
        uint32_t failure_at;
        for (failure_at = 1u; failure_at <= 3u; failure_at++) {
            mock_bus_t m;
            ads1115_dev_t d;
            ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
            int16_t code = 77;
            uint32_t polls = 99u;
            timed_mock(&m);
            m.read_status = faults[i];
            m.read_fail_from_call = failure_at; /* preflight, ready, result */
            d = mock_device(&m, 0);
            CHECK_STATUS(ads1115_read_single_shot(&d, &c, 25625u, &code, &polls), expected[i]);
            CHECK_EQ(code, 0);
            CHECK_EQ_U(m.read_calls, failure_at);
            CHECK_EQ_U(polls, failure_at == 3u ? 1u : 0u);
        }
    }
}

static void test_start_write_failure(void)
{
    mock_bus_t m;
    ads1115_dev_t d;
    ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
    int16_t code = 77;
    uint32_t polls = 99u;
    timed_mock(&m);
    m.write_status = ADS1115_BUS_NACK;
    m.write_fail_from_call = 2u;
    d = mock_device(&m, 0);
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, 25625u, &code, &polls), ADS1115_ERR_NACK);
    CHECK_EQ(code, 0);
    CHECK_EQ_U(polls, 0u);
    CHECK_EQ_U(m.write_calls, 2u);
    CHECK_EQ_U(m.read_calls, 1u);
}

static void test_yield_and_late_yield(void)
{
    int i;
    for (i = 0; i < 3; i++) {
        mock_bus_t m;
        ads1115_dev_t d;
        ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
        int16_t code = 77;
        uint32_t polls = 99u;
        timed_mock(&m);
        m.busy_polls_on_start = 3u;
        m.yield_duration_us = i == 2 ? 24000u : 0u;
        d = mock_device(&m, i != 0);
        CHECK_STATUS(ads1115_read_single_shot(&d, &c, 25625u, &code, &polls),
                     i == 2 ? ADS1115_ERR_TIMEOUT : ADS1115_OK);
        CHECK_EQ(code, i == 2 ? 0 : 100);
        CHECK_EQ_U(polls, i == 2 ? 1u : 4u);
        CHECK_EQ_U(m.yield_calls, i == 0 ? 0u : (i == 1 ? 3u : 1u));
    }
}

static void test_timeout_argument_bounds(void)
{
    mock_bus_t m;
    ads1115_dev_t d;
    ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
    int16_t code = 77;
    uint32_t polls = 99u;
    timed_mock(&m);
    d = mock_device(&m, 0);
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, 0u, &code, &polls), ADS1115_ERR_ARG);
    CHECK_EQ(code, 0);
    CHECK_EQ_U(polls, 0u);
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, ADS1115_MAX_TIMEOUT_US + 1u, &code, &polls), ADS1115_ERR_ARG);
    polls = 99u;
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, 25625u, NULL, &polls), ADS1115_ERR_ARG);
    CHECK_EQ_U(polls, 0u);
    CHECK_EQ_U(m.write_calls, 0u);
    CHECK_STATUS(ads1115_read_single_shot(&d, &c, ADS1115_MAX_TIMEOUT_US, &code, NULL), ADS1115_OK);
    CHECK_EQ(code, 100);
}

static void test_busy_and_continuous_preflight(void)
{
    int i;
    for (i = 0; i < 3; i++) {
        mock_bus_t m;
        ads1115_dev_t d;
        ads1115_config_t c = bench_config(ADS1115_CH_AIN0);
        int16_t code = 77;
        uint32_t polls = 99u;
        timed_mock(&m);
        if (i == 0) { m.always_busy = 1; }
        if (i == 1) { m.reg[1] &= 0xFEFFu; }
        if (i == 2) { c.mode = ADS1115_MODE_CONTINUOUS; }
        d = mock_device(&m, 0);
        CHECK_STATUS(ads1115_read_single_shot(&d, &c, 25625u, &code, &polls),
                     i == 2 ? ADS1115_ERR_UNSUPPORTED : ADS1115_ERR_BUSY);
        CHECK_EQ(code, 0);
        CHECK_EQ_U(polls, 0u);
        CHECK_EQ_U(m.write_calls, i == 2 ? 0u : 1u); /* pointer only */
        if (i != 2) { CHECK_EQ_U(mock_frame(&m, 0u)->len, 1u); }
    }
}

static void test_four_channel_sequence(void)
{
    mock_bus_t m;
    ads1115_dev_t d;
    int i;
    const uint16_t codes[4] = {5280u, 10560u, 15840u, 21120u};
    timed_mock(&m);
    m.busy_polls_on_start = 1u;
    d = mock_device(&m, 0);
    for (i = 0; i < 4; i++) {
        ads1115_config_t c = bench_config((ads1115_channel_t)i);
        int16_t code = 0;
        uint16_t raw = 0u;
        m.reg[0] = codes[i];
        CHECK_STATUS(ads1115_read_single_shot(&d, &c, 25625u, &code, NULL), ADS1115_OK);
        CHECK_EQ(code, codes[i]);
        CHECK_STATUS(ads1115_verify_config(&d, &c, &raw), ADS1115_OK);
        CHECK_EQ_U(raw & 0x7FFFu, 0x4383u + ((uint16_t)i << 12));
    }
}

void register_bounded_tests(void)
{
    test_register("bounded/immediate_ready", test_immediate_ready);
    test_register("bounded/result_deadline_before_at_after", test_result_deadline_before_at_after);
    test_register("bounded/late_ready_rejected", test_ready_at_or_after_deadline_rejected);
    test_register("bounded/start_time_in_budget", test_start_time_is_in_budget);
    test_register("bounded/counter_rollover", test_counter_rollover);
    test_register("bounded/stuck_busy_expires", test_stuck_busy_expires);
    test_register("bounded/poll_guard_classification", test_poll_guard_classification);
    test_register("bounded/bus_failure_not_retried", test_bus_failure_not_retried);
    test_register("bounded/start_write_failure", test_start_write_failure);
    test_register("bounded/yield_and_late_yield", test_yield_and_late_yield);
    test_register("bounded/timeout_argument_bounds", test_timeout_argument_bounds);
    test_register("bounded/busy_and_continuous_preflight", test_busy_and_continuous_preflight);
    test_register("bounded/four_channel_sequence", test_four_channel_sequence);
}

