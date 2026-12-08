/*
 * Native tests: production joystick_i2c_adapter.c with minimal fakes of the
 * pinned ESP-IDF v5.5.5 API (sdk_shim/). The fakes return scripted esp_err_t
 * values; they do NOT model real i2c_master.c behaviour (waits, FSM reset,
 * NACK path), which remains hardware-qualification work.
 * GPIO numbers 8/9 below are synthetic test inputs, NOT a pin allocation.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ads1115.h"
#include "joystick_i2c_adapter.h"

static int g_checks, g_failures;
static void check(int ok, int line, const char *text)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("FAIL line %d: %s\n", line, text);
    }
}
#define CHECK(c) check((c) ? 1 : 0, __LINE__, #c)

/* ---- fakes ---------------------------------------------------------- */
struct i2c_master_bus_t { int unused; };
struct i2c_master_dev_t { int unused; };
static struct i2c_master_bus_t g_bus_obj;
static struct i2c_master_dev_t g_dev_obj;

static esp_err_t g_new_bus_err, g_add_err, g_del_err, g_rm_err, g_tx_err, g_rx_err;
static int g_new_bus_calls, g_add_calls, g_del_calls, g_rm_calls, g_tx_calls, g_rx_calls;
static i2c_master_bus_config_t g_bus_cfg;
static i2c_device_config_t g_dev_cfg;
static uint8_t g_tx_buf[8];
static size_t g_tx_len, g_rx_len;
static int g_last_timeout;
static uint8_t g_rx_bytes[2];
static int64_t g_time;

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *bus_config,
                             i2c_master_bus_handle_t *ret_bus_handle)
{
    g_new_bus_calls++;
    g_bus_cfg = *bus_config;
    if (g_new_bus_err != ESP_OK) {
        return g_new_bus_err;
    }
    *ret_bus_handle = &g_bus_obj;
    return ESP_OK;
}
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus_handle,
                                    const i2c_device_config_t *dev_config,
                                    i2c_master_dev_handle_t *ret_handle)
{
    g_add_calls++;
    g_dev_cfg = *dev_config;
    if (bus_handle != &g_bus_obj || g_add_err != ESP_OK) {
        return g_add_err != ESP_OK ? g_add_err : ESP_ERR_INVALID_ARG;
    }
    *ret_handle = &g_dev_obj;
    return ESP_OK;
}
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus_handle)
{
    g_del_calls++;
    return bus_handle == &g_bus_obj ? g_del_err : ESP_ERR_INVALID_ARG;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t handle)
{
    g_rm_calls++;
    return handle == &g_dev_obj ? g_rm_err : ESP_ERR_INVALID_ARG;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t i2c_dev, const uint8_t *write_buffer,
                              size_t write_size, int xfer_timeout_ms)
{
    g_tx_calls++;
    g_tx_len = write_size;
    g_last_timeout = xfer_timeout_ms;
    if (write_size <= sizeof g_tx_buf) {
        memcpy(g_tx_buf, write_buffer, write_size);
    }
    return i2c_dev == &g_dev_obj ? g_tx_err : ESP_ERR_INVALID_ARG;
}
esp_err_t i2c_master_receive(i2c_master_dev_handle_t i2c_dev, uint8_t *read_buffer,
                             size_t read_size, int xfer_timeout_ms)
{
    g_rx_calls++;
    g_rx_len = read_size;
    g_last_timeout = xfer_timeout_ms;
    if (read_size == 2u) {
        read_buffer[0] = g_rx_bytes[0];
        read_buffer[1] = g_rx_bytes[1];
    }
    return i2c_dev == &g_dev_obj ? g_rx_err : ESP_ERR_INVALID_ARG;
}
int64_t esp_timer_get_time(void) { return g_time; }

static void reset_fakes(void)
{
    g_new_bus_err = g_add_err = g_del_err = g_rm_err = g_tx_err = g_rx_err = ESP_OK;
    g_new_bus_calls = g_add_calls = g_del_calls = g_rm_calls = g_tx_calls = g_rx_calls = 0;
    memset(&g_bus_cfg, 0xA5, sizeof g_bus_cfg);
    memset(&g_dev_cfg, 0xA5, sizeof g_dev_cfg);
    g_tx_len = g_rx_len = 0u;
    g_last_timeout = -99;
    g_rx_bytes[0] = g_rx_bytes[1] = 0u;
    g_time = 1000;
}

static joystick_i2c_config_t good_cfg(void)
{
    joystick_i2c_config_t c;
    memset(&c, 0, sizeof c);
    c.port = 0;
    c.sda_gpio = 8;
    c.scl_gpio = 9;
    c.reviewed_pin_mask = (1ULL << 8) | (1ULL << 9);
    c.addr7 = 0x48u;
    c.transfer_timeout_ms = 5;
    c.electrical_reviewed = true;
    return c;
}

static int sdk_calls(void)
{
    return g_new_bus_calls + g_add_calls + g_del_calls + g_rm_calls + g_tx_calls + g_rx_calls;
}

static void ready(joystick_i2c_adapter_t *a, ads1115_dev_t *dev)
{
    joystick_i2c_config_t c = good_cfg();
    memset(a, 0, sizeof *a);
    memset(dev, 0, sizeof *dev);
    CHECK(joystick_i2c_adapter_init(a, &c) == JOYSTICK_I2C_OK);
    CHECK(joystick_i2c_adapter_bind(a, dev) == JOYSTICK_I2C_OK);
}

/* ---- tests ---------------------------------------------------------- */
static void expect_arg(joystick_i2c_config_t c, int line)
{
    joystick_i2c_adapter_t a;
    memset(&a, 0, sizeof a);
    reset_fakes();
    check(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_ARG, line, "init ERR_ARG");
    check(sdk_calls() == 0 && a.state == JOYSTICK_I2C_STATE_UNINIT, line, "no SDK call");
}

static void test_invalid_init(void)
{
    joystick_i2c_config_t c;
    joystick_i2c_adapter_t a;
    c = good_cfg(); c.scl_gpio = 8; expect_arg(c, __LINE__);                 /* same pins */
    c = good_cfg(); c.reviewed_pin_mask = 1ULL << 8; expect_arg(c, __LINE__); /* outside mask */
    c = good_cfg(); c.reviewed_pin_mask = 0u; expect_arg(c, __LINE__);
    c = good_cfg(); c.sda_gpio = 22; c.reviewed_pin_mask |= 1ULL << 22; expect_arg(c, __LINE__);
    c = good_cfg(); c.sda_gpio = 49; c.reviewed_pin_mask |= 1ULL << 49; expect_arg(c, __LINE__);
    c = good_cfg(); c.sda_gpio = -1; expect_arg(c, __LINE__);
    c = good_cfg(); c.sda_gpio = 70; c.reviewed_pin_mask = ~0ULL; expect_arg(c, __LINE__);
    c = good_cfg(); c.addr7 = 0x47u; expect_arg(c, __LINE__);
    c = good_cfg(); c.addr7 = 0x4Cu; expect_arg(c, __LINE__);
    c = good_cfg(); c.transfer_timeout_ms = 0; expect_arg(c, __LINE__);
    c = good_cfg(); c.transfer_timeout_ms = -1; expect_arg(c, __LINE__);
    c = good_cfg(); c.transfer_timeout_ms = 21; expect_arg(c, __LINE__);
    c = good_cfg(); c.port = -1; expect_arg(c, __LINE__);  /* no auto port */
    c = good_cfg(); c.port = 2; expect_arg(c, __LINE__);

    reset_fakes();
    memset(&a, 0, sizeof a);
    c = good_cfg();
    c.electrical_reviewed = false;
    CHECK(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_UNREVIEWED);
    CHECK(sdk_calls() == 0);
    CHECK(joystick_i2c_adapter_init(NULL, &c) == JOYSTICK_I2C_ERR_ARG);
    CHECK(joystick_i2c_adapter_init(&a, NULL) == JOYSTICK_I2C_ERR_ARG);
    CHECK(joystick_i2c_adapter_bind(&a, NULL) == JOYSTICK_I2C_ERR_ARG);
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_ERR_STATE);
}

static void test_init_config_and_core_read(void)
{
    joystick_i2c_adapter_t a;
    ads1115_dev_t dev;
    joystick_i2c_config_t c = good_cfg();
    uint16_t value = 0u;
    reset_fakes();
    ready(&a, &dev);
    CHECK(a.state == JOYSTICK_I2C_STATE_READY);
    CHECK(g_bus_cfg.i2c_port == 0 && g_bus_cfg.sda_io_num == 8 && g_bus_cfg.scl_io_num == 9);
    CHECK(g_bus_cfg.flags.enable_internal_pullup == 0u && g_bus_cfg.flags.allow_pd == 0u);
    CHECK(g_bus_cfg.trans_queue_depth == 0u && g_bus_cfg.glitch_ignore_cnt == 7u);
    CHECK(g_bus_cfg.clk_source == I2C_CLK_SRC_DEFAULT && g_bus_cfg.intr_priority == 0);
    CHECK(g_dev_cfg.dev_addr_length == I2C_ADDR_BIT_LEN_7 && g_dev_cfg.device_address == 0x48u);
    CHECK(g_dev_cfg.scl_speed_hz == 100000u && g_dev_cfg.scl_wait_us == 0u);
    CHECK(g_dev_cfg.flags.disable_ack_check == 0u);
    CHECK(dev.addr7 == 0x48u && dev.bus.yield == NULL && dev.bus.ctx == &a);
    CHECK(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_STATE);

    g_rx_bytes[0] = 0x85u;
    g_rx_bytes[1] = 0x83u;
    CHECK(ads1115_read_register(&dev, ADS1115_REG_CONFIG, &value) == ADS1115_OK);
    CHECK(value == 0x8583u);
    CHECK(g_tx_calls == 1 && g_tx_len == 1u && g_tx_buf[0] == 0x01u);
    CHECK(g_rx_calls == 1 && g_rx_len == 2u && g_last_timeout == 5);
    CHECK(ads1115_write_register(&dev, ADS1115_REG_CONFIG, 0xC3E3u) == ADS1115_OK);
    CHECK(g_tx_len == 3u && g_tx_buf[0] == 0x01u && g_tx_buf[1] == 0xC3u && g_tx_buf[2] == 0xE3u);
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_OK);
    CHECK(g_rm_calls == 1 && g_del_calls == 1 && a.state == JOYSTICK_I2C_STATE_UNINIT);
    CHECK(a.bus == NULL && a.dev == NULL);
}

static void expect_mapping(esp_err_t err, ads1115_bus_status_t expect, int is_read, int line)
{
    joystick_i2c_adapter_t a;
    ads1115_dev_t dev;
    uint8_t one = 0x01u;
    uint8_t buf[2] = {0xEEu, 0xEEu};
    ads1115_bus_status_t st;
    int calls;
    reset_fakes();
    ready(&a, &dev);
    g_rx_bytes[0] = 0x12u;
    g_rx_bytes[1] = 0x34u;
    if (is_read) {
        g_rx_err = err;
        st = dev.bus.read(dev.bus.ctx, 0x48u, buf, 2u);
    } else {
        g_tx_err = err;
        st = dev.bus.write(dev.bus.ctx, 0x48u, &one, 1u);
    }
    check(st == expect, line, "mapped status");
    check(a.last_sdk_err == err, line, "raw esp_err_t retained");
    check(a.state == JOYSTICK_I2C_STATE_FAULTED && a.fault == JOYSTICK_I2C_FAULT_TRANSFER,
          line, "fault latched");
    if (is_read) {
        check(buf[0] == 0u && buf[1] == 0u, line, "failed read zeroed");
    }
    calls = sdk_calls();
    g_tx_err = g_rx_err = ESP_OK;
    check(dev.bus.write(dev.bus.ctx, 0x48u, &one, 1u) == ADS1115_BUS_ERROR, line, "refused");
    check(sdk_calls() == calls, line, "no SDK call while faulted (no retry)");
    check(joystick_i2c_adapter_bind(&a, &dev) == JOYSTICK_I2C_ERR_STATE, line, "bind refused");
    check(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_OK, line, "owner deinit");
}

static void test_error_mapping(void)
{
    expect_mapping(ESP_ERR_TIMEOUT, ADS1115_BUS_TIMEOUT, 0, __LINE__);
    expect_mapping(ESP_ERR_TIMEOUT, ADS1115_BUS_TIMEOUT, 1, __LINE__);
    expect_mapping(ESP_ERR_INVALID_STATE, ADS1115_BUS_ERROR, 0, __LINE__); /* not NACK */
    expect_mapping(ESP_ERR_INVALID_STATE, ADS1115_BUS_ERROR, 1, __LINE__);
    expect_mapping(ESP_FAIL, ADS1115_BUS_ERROR, 0, __LINE__);
    expect_mapping(ESP_ERR_INVALID_ARG, ADS1115_BUS_ERROR, 1, __LINE__);
    {
        /* core view: both classifications are ERR_BUS, never NACK/SHORT */
        joystick_i2c_adapter_t a;
        ads1115_dev_t dev;
        uint16_t v = 1u;
        reset_fakes();
        ready(&a, &dev);
        g_tx_err = ESP_ERR_TIMEOUT;
        CHECK(ads1115_read_register(&dev, ADS1115_REG_CONFIG, &v) == ADS1115_ERR_BUS && v == 0u);
        CHECK(a.last_bus_status == ADS1115_BUS_TIMEOUT && g_rx_calls == 0);
    }
}

static void expect_reject(int line, int is_read, uint8_t addr, size_t len, int null_buf)
{
    joystick_i2c_adapter_t a;
    ads1115_dev_t dev;
    uint8_t buf[4] = {1u, 2u, 3u, 4u};
    ads1115_bus_status_t st;
    reset_fakes();
    ready(&a, &dev);
    if (is_read) {
        st = dev.bus.read(dev.bus.ctx, addr, null_buf ? NULL : buf, len);
    } else {
        st = dev.bus.write(dev.bus.ctx, addr, null_buf ? NULL : buf, len);
    }
    check(st == ADS1115_BUS_ERROR, line, "rejected");
    check(g_tx_calls == 0 && g_rx_calls == 0, line, "no SDK transfer");
    check(a.state == JOYSTICK_I2C_STATE_FAULTED && a.fault == JOYSTICK_I2C_FAULT_CALL_REJECTED,
          line, "rejection latched");
    (void)joystick_i2c_adapter_deinit(&a);
}

static void test_callback_validation(void)
{
    ads1115_dev_t dev;
    joystick_i2c_adapter_t a;
    uint8_t b = 0u;
    expect_reject(__LINE__, 0, 0x49u, 1u, 0); /* wrong address */
    expect_reject(__LINE__, 0, 0x48u, 0u, 0);
    expect_reject(__LINE__, 0, 0x48u, 2u, 0);
    expect_reject(__LINE__, 0, 0x48u, 4u, 0);
    expect_reject(__LINE__, 0, 0x48u, 1u, 1);
    expect_reject(__LINE__, 1, 0x4Au, 2u, 0);
    expect_reject(__LINE__, 1, 0x48u, 1u, 0);
    expect_reject(__LINE__, 1, 0x48u, 3u, 0);
    expect_reject(__LINE__, 1, 0x48u, 2u, 1);
    reset_fakes();
    ready(&a, &dev);
    CHECK(dev.bus.write(NULL, 0x48u, &b, 1u) == ADS1115_BUS_ERROR && g_tx_calls == 0);
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_OK);
    /* stale binding after deinit: refused, no SDK call */
    CHECK(dev.bus.write(dev.bus.ctx, 0x48u, &b, 1u) == ADS1115_BUS_ERROR && g_tx_calls == 0);
}

static void test_cleanup_ownership(void)
{
    joystick_i2c_adapter_t a;
    joystick_i2c_config_t c = good_cfg();
    ads1115_dev_t dev;

    reset_fakes();
    memset(&a, 0, sizeof a);
    g_new_bus_err = ESP_ERR_INVALID_STATE;
    CHECK(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_SDK);
    CHECK(a.state == JOYSTICK_I2C_STATE_UNINIT && a.bus == NULL && g_add_calls == 0);
    CHECK(a.last_sdk_err == ESP_ERR_INVALID_STATE && g_del_calls == 0);

    reset_fakes();
    g_add_err = ESP_FAIL;
    CHECK(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_SDK);
    CHECK(g_del_calls == 1 && a.state == JOYSTICK_I2C_STATE_UNINIT && a.bus == NULL);
    CHECK(a.last_sdk_err == ESP_FAIL);

    reset_fakes();
    g_add_err = ESP_FAIL;
    g_del_err = ESP_ERR_INVALID_STATE;
    CHECK(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_SDK);
    CHECK(a.state == JOYSTICK_I2C_STATE_CLEANUP_FAILED && a.bus == &g_bus_obj && a.dev == NULL);
    CHECK(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_STATE);
    CHECK(joystick_i2c_adapter_bind(&a, &dev) == JOYSTICK_I2C_ERR_STATE);
    g_del_err = ESP_OK;
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_OK);
    CHECK(a.state == JOYSTICK_I2C_STATE_UNINIT && a.bus == NULL && g_rm_calls == 0);

    reset_fakes();
    ready(&a, &dev);
    g_rm_err = ESP_ERR_INVALID_STATE;
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_ERR_SDK);
    CHECK(a.state == JOYSTICK_I2C_STATE_CLEANUP_FAILED && a.dev == &g_dev_obj && a.bus == &g_bus_obj);
    CHECK(g_del_calls == 0); /* bus not deleted under an attached device */
    g_rm_err = ESP_OK;
    g_del_err = ESP_FAIL;
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_ERR_SDK);
    CHECK(a.dev == NULL && a.bus == &g_bus_obj && a.last_sdk_err == ESP_FAIL);
    g_del_err = ESP_OK;
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_OK);
    CHECK(a.bus == NULL && g_rm_calls == 2 && g_del_calls == 2);
}

static void test_clock(void)
{
    joystick_i2c_adapter_t a;
    joystick_i2c_config_t c = good_cfg();
    ads1115_dev_t dev;
    int64_t now = 0;
    uint8_t b = 0x01u;

    reset_fakes();
    ready(&a, &dev);
    g_time = (int64_t)0x100000007LL;
    CHECK(dev.bus.now_us(dev.bus.ctx) == 7u); /* K4 low-32 modulo view */
    CHECK(joystick_i2c_adapter_now64(&a, &now) && now == (int64_t)0x100000007LL);
    g_time = (int64_t)0x100000007LL; /* equal is monotonic */
    CHECK(joystick_i2c_adapter_now64(&a, &now));
    g_time = (int64_t)0x100000006LL;
    CHECK(!joystick_i2c_adapter_now64(&a, &now) && now == 0);
    CHECK(joystick_i2c_adapter_clock_faulted(&a));
    g_time = (int64_t)0x200000000LL; /* sticky even after recovery */
    CHECK(!joystick_i2c_adapter_now64(&a, &now));
    CHECK(dev.bus.now_us(dev.bus.ctx) == 7u); /* frozen last good value */
    CHECK(dev.bus.write(dev.bus.ctx, 0x48u, &b, 1u) == ADS1115_BUS_ERROR && g_tx_calls == 0);
    CHECK(a.state == JOYSTICK_I2C_STATE_FAULTED && a.fault == JOYSTICK_I2C_FAULT_CLOCK);
    CHECK(joystick_i2c_adapter_deinit(&a) == JOYSTICK_I2C_OK);
    CHECK(joystick_i2c_adapter_init(&a, &c) == JOYSTICK_I2C_ERR_STATE); /* clock untrusted */

    reset_fakes();
    memset(&a, 0, sizeof a);
    g_time = -1;
    CHECK(!joystick_i2c_adapter_now64(&a, &now) && a.clock_fault);
    CHECK(!joystick_i2c_adapter_now64(NULL, &now));
    CHECK(!joystick_i2c_adapter_now64(&a, NULL));
    CHECK(joystick_i2c_adapter_clock_faulted(NULL));
}

int main(void)
{
    test_invalid_init();
    test_init_config_and_core_read();
    test_error_mapping();
    test_callback_validation();
    test_cleanup_ownership();
    test_clock();
    printf("joystick_i2c_adapter: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
