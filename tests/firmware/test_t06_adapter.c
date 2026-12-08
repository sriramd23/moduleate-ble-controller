/* T06-D1 native mocked tests: bounded adapter + inert diagnostic.
 * SOFTWARE evidence only (native_test, synthetic).  No hardware. */
#include <stdio.h>
#include <string.h>

#include "mock_i2c.h"
#include "t06_clock.h"
#include "t06_diag.h"
#include "t06_i2c_adapter.h"

static int g_checks;
static int g_fail;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(cond)) {                                                         \
            g_fail++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);               \
        }                                                                      \
    } while (0)

typedef struct {
    mock_i2c_t hw;
    t06_i2c_hal_t hal;
    mock_clock_t clk;
    t06_i2c_adapter_t ad;
} fx_t;

static void fx(fx_t *f, uint32_t tick, uint32_t timeout, uint32_t iters)
{
    t06_i2c_cfg_t cfg;
    memset(f, 0, sizeof(*f));
    mock_i2c_reset(&f->hw);
    mock_i2c_bind(&f->hw, &f->hal);
    f->clk.tick_us = tick;
    cfg.transaction_timeout_us = timeout;
    cfg.max_iterations = iters;
    cfg.cleanup_iterations = 16u;
    CHECK(t06_i2c_adapter_init(&f->ad, &f->hal, &cfg, mock_clock_now, &f->clk),
          "fixture init");
}

static const uint8_t k_cfg3[3] = {0x01u, 0x85u, 0x83u};

static void test_write_read_ok(void)
{
    fx_t f;
    uint8_t rx[2] = {0};
    fx(&f, 1u, 10000u, 1000u);
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_OK, "write ok");
    CHECK(f.hw.last_addr7 == 0x48u && !f.hw.last_read && f.hw.tx_len == 3u,
          "write passthrough");
    CHECK(t06_i2c_read(&f.ad, 0x48u, rx, 2u) == ADS1115_BUS_OK, "read ok");
    CHECK(rx[0] == 0x85u && rx[1] == 0x83u, "read bytes");
    CHECK(f.ad.stats.transfers == 2u && f.ad.stats.cleanup_incomplete == 0u,
          "counters");
}

static void test_invalid_args_touch_nothing(void)
{
    fx_t f;
    uint8_t rx[2];
    uint8_t big[T06_I2C_MAX_LEN + 1u] = {0};
    t06_i2c_adapter_t cold;
    fx(&f, 1u, 10000u, 1000u);
    CHECK(t06_i2c_write(&f.ad, 0x80u, k_cfg3, 3u) == ADS1115_BUS_ERROR, "addr7>0x7F");
    CHECK(t06_i2c_write(&f.ad, 0x48u, NULL, 3u) == ADS1115_BUS_ERROR, "NULL data");
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 0u) == ADS1115_BUS_ERROR, "len 0");
    CHECK(t06_i2c_write(&f.ad, 0x48u, big, sizeof big) == ADS1115_BUS_ERROR, "len>max");
    CHECK(t06_i2c_read(&f.ad, 0x48u, rx, (size_t)-1) == ADS1115_BUS_ERROR, "huge len");
    CHECK(t06_i2c_read(&f.ad, 0xFFu, rx, 2u) == ADS1115_BUS_ERROR, "read bad addr");
    CHECK(f.hw.hal_calls == 0u && f.clk.reads == 0u, "no HAL/clock before validation");
    CHECK(f.ad.stats.rejected == 6u, "rejections counted");
    CHECK(t06_i2c_write(NULL, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR, "NULL ctx");
    memset(&cold, 0, sizeof cold);
    CHECK(t06_i2c_read(&cold, 0x48u, rx, 2u) == ADS1115_BUS_ERROR, "unready adapter");
}

static void test_init_validation(void)
{
    fx_t f;
    t06_i2c_cfg_t cfg = {1000u, 10u, 10u};
    t06_i2c_hal_t h;
    fx(&f, 1u, 1000u, 10u);
    h = f.hal;
    h.abort_flush = NULL;
    CHECK(!t06_i2c_adapter_init(&f.ad, &h, &cfg, mock_clock_now, &f.clk), "NULL cb");
    CHECK(!f.ad.ready, "not ready after failed init");
    cfg.transaction_timeout_us = 0x80000000u;
    CHECK(!t06_i2c_adapter_init(&f.ad, &f.hal, &cfg, mock_clock_now, &f.clk), ">=2^31");
    cfg.transaction_timeout_us = 1000u;
    cfg.cleanup_iterations = 0u;
    CHECK(!t06_i2c_adapter_init(&f.ad, &f.hal, &cfg, mock_clock_now, &f.clk), "0 cleanup");
    CHECK(!t06_i2c_adapter_init(&f.ad, &f.hal, &cfg, NULL, &f.clk), "NULL clock");
}

/* Readiness observed exactly at expiry is not success. */
static void test_ready_at_expiry_is_timeout(void)
{
    fx_t f;
    uint32_t used;
    fx(&f, 10u, 1000000u, 100000u);
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_OK, "calibrate");
    used = f.clk.reads; /* clock reads for a successful write, tick 10 each */
    fx(&f, 10u, 10u * (used - 2u), 100000u);
    /* last in-transaction read is at elapsed 10*(used-2): exactly expiry */
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_TIMEOUT,
          "ready at expiry must time out");
    CHECK(f.ad.stats.last_wait == T06_WAIT_DEADLINE, "deadline reason");
    fx(&f, 10u, 10u * (used - 2u) + 1u, 100000u);
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_OK,
          "ready 1us before expiry is ok");
}

/* Each phase individually fast, but together over the single budget. */
static void test_phases_share_one_deadline(void)
{
    fx_t f;
    uint8_t rx[2];
    /* each poll 100us; polls at 100,200,300 ok, final idle poll at 400 */
    fx(&f, 100u, 350u, 100000u);
    CHECK(t06_i2c_read(&f.ad, 0x48u, rx, 2u) == ADS1115_BUS_TIMEOUT,
          "sum of fast phases exceeds transaction deadline");
    CHECK(f.ad.stats.last_wait == T06_WAIT_DEADLINE, "deadline, not per-phase reset");
    CHECK(rx[0] == 0u && rx[1] == 0u, "failed read leaves no data");
    CHECK(f.ad.stats.cleanup_incomplete == 0u && f.ad.bus_unresolved &&
          f.ad.stats.recovery_lockouts == 1u,
          "local cleanup does not clear physical-recovery lockout");
}

/* Frozen clock with always-ready predicates: poll budget still bounds work. */
static void test_frozen_clock_ready_bounded(void)
{
    fx_t f;
    fx(&f, 0u, 1000u, 3u);
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_TIMEOUT,
          "poll budget covers successful polls too");
    CHECK(f.ad.stats.last_wait == T06_WAIT_GUARD && f.ad.stats.polls == 3u,
          "guard after exactly max_iterations polls");
    fx(&f, 0u, 1000u, 50u);
    f.hw.never_idle = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_TIMEOUT,
          "frozen clock + never idle terminates");
    CHECK(f.ad.stats.guard_trips == 1u && f.ad.stats.deadline_trips == 0u, "guard");
    CHECK(f.hw.starts == 0u, "never started when admission not idle");
}

static void test_clock_wrap(void)
{
    fx_t f;
    fx(&f, 100u, 1000u, 100000u);
    f.clk.now = 0xFFFFFF00u;
    f.hw.tx_never_ready = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_TIMEOUT, "wrap");
    CHECK(f.ad.stats.last_wait == T06_WAIT_DEADLINE, "deadline across wrap");
}

static void test_busy_rejected_before_start(void)
{
    fx_t f;
    fx(&f, 1u, 1000u, 20u);
    f.hw.stuck_busy = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_TIMEOUT,
          "busy bus bounded");
    CHECK(f.hw.starts == 0u && f.ad.stats.transfers == 0u, "no start while busy");
    CHECK(f.ad.stats.rejected == 1u, "rejected counted");
}

static void test_stale_drain(void)
{
    fx_t f;
    fx(&f, 1u, 10000u, 1000u);
    f.hw.stale_rx = 3u;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR,
          "stale state is rejected rather than locally recovered");
    CHECK(f.ad.stats.stale_flushes == 1u && f.hw.starts == 0u &&
          f.ad.bus_unresolved, "stale abort latches no-retry lockout");
    fx(&f, 0u, 10000u, 40u);
    f.hw.stale_endless = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_TIMEOUT,
          "endless stale RX does not silently proceed");
    CHECK(f.hw.starts == 0u, "no start after drain exhaustion");
}

static void test_nack_error_precedence(void)
{
    fx_t f;
    fx(&f, 1u, 10000u, 1000u);
    f.hw.raise_nack = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_NACK, "nack");
    CHECK(f.ad.stats.nacks == 1u && f.ad.stats.errors == 0u, "nack distinct");
    CHECK(f.ad.bus_unresolved && f.ad.stats.recovery_lockouts == 1u,
          "NACK cleanup locks the diagnostic bus");
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR,
          "no retry after NACK without a fresh reset");
    fx(&f, 1u, 10000u, 1000u);
    f.hw.nack_and_error = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_NACK,
          "NACK outranks ERROR");
    fx(&f, 1u, 10000u, 1000u);
    f.hw.raise_error = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR, "error");
    CHECK(f.ad.bus_unresolved, "error cleanup cannot claim physical recovery");
}

static void test_nack_gets_bounded_stop_window(void)
{
    fx_t f;
    /* A target NACK is documented to generate STOP.  If local BUSY does not
     * clear, the adapter spends only the existing independent iteration cap
     * before local cleanup and the reset-required lockout. */
    fx(&f, 0u, 10000u, 5u);
    f.hw.raise_nack = true;
    f.hw.busy_after_nack = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_NACK,
          "NACK classification survives bounded STOP window");
    CHECK(f.ad.stats.polls == 5u && f.ad.bus_unresolved &&
          f.ad.stats.recovery_lockouts == 1u,
          "NACK STOP window is guard-bounded then locked");
}

static void test_short_vs_active_timeout(void)
{
    fx_t f;
    uint8_t rx[2] = {0xAAu, 0xAAu};
    fx(&f, 1u, 10000u, 1000u);
    f.hw.rx_grant = 0u;
    CHECK(t06_i2c_read(&f.ad, 0x48u, rx, 2u) == ADS1115_BUS_SHORT,
          "zero-byte completed transfer is SHORT");
    CHECK(f.ad.stats.last_wait == T06_WAIT_ENDED, "ended reason");
    fx(&f, 1u, 10000u, 1000u);
    f.hw.rx_grant = 1u;
    CHECK(t06_i2c_read(&f.ad, 0x48u, rx, 2u) == ADS1115_BUS_SHORT, "one-byte short");
    CHECK(rx[0] == 0u, "short read leaves no data");
    fx(&f, 1u, 500u, 1000u);
    f.hw.rx_grant = 1u;
    f.hw.hold_open = true;
    CHECK(t06_i2c_read(&f.ad, 0x48u, rx, 2u) == ADS1115_BUS_TIMEOUT,
          "still-active transfer is TIMEOUT, not SHORT");
}

static void test_unresolved_blocks_reuse(void)
{
    fx_t f;
    fx(&f, 1u, 10000u, 1000u);
    f.hw.tx_never_ready = true;
    f.hw.raise_error = true;
    f.hw.error_sticky = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR, "fault");
    CHECK(f.ad.bus_unresolved && f.ad.stats.cleanup_incomplete == 1u &&
          f.ad.stats.recovery_lockouts == 1u, "sticky fault leaves bus unresolved");
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR,
          "unresolved bus refused");
    CHECK(f.hw.starts == 1u, "no second start while unresolved");
    f.hw.error_sticky = false;
    f.hw.tx_never_ready = false;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR,
          "changed local status cannot clear reset-required lockout");
    CHECK(f.ad.bus_unresolved && f.hw.starts == 1u,
          "no second start after any aborted diagnostic transfer");
}

static void test_cleanup_frozen_clock_bounded(void)
{
    fx_t f;
    fx(&f, 0u, 10000u, 5u);
    f.hw.tx_never_ready = true;
    f.hw.hold_open = true;
    f.hw.stuck_busy = false;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_TIMEOUT, "bounded");
    f.hw.stuck_busy = true;
    CHECK(t06_i2c_write(&f.ad, 0x48u, k_cfg3, 3u) == ADS1115_BUS_ERROR,
          "lockout refuses before a second frozen-clock admission");
}

/* ---------------- diagnostic ---------------- */

typedef struct {
    fx_t f;
    t06_clock_t clock;
    t06_diag_cfg_t cfg;
    t06_diag_t d;
} dfx_t;

static void dfx(dfx_t *x, bool supported, bool reviewed)
{
    fx(&x->f, 1u, 100000u, 10000u);
    x->clock.now_us = mock_clock_now;
    x->clock.ctx = &x->f.clk;
    x->clock.supported = supported;
    t06_diag_proposed_config(&x->cfg);
    x->cfg.hw_config_reviewed = reviewed;
}

static void test_real_clock_backend_unsupported(void)
{
    t06_clock_t c;
    CHECK(t06_clock_init(&c) == T06_CLOCK_UNSUPPORTED_PLATFORM, "unsupported");
    CHECK(!c.supported && c.now_us == NULL, "never faked");
    CHECK(t06_clock_init(NULL) == T06_CLOCK_BAD_ARG, "bad arg");
}

static void test_diag_inert_gates(void)
{
    dfx_t x;
    t06_clock_t real;

    dfx(&x, true, true);
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_UNCONFIGURED, "untriggered is inert");
    CHECK(x.f.hw.hal_calls == 0u, "no bus access without trigger");

    dfx(&x, true, true);
    (void)t06_clock_init(&real);
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &real);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_REFUSED, "real clock unsupported");
    CHECK(x.f.hw.hal_calls == 0u, "refused: no bus access");

    dfx(&x, true, false);
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_REFUSED, "default not reviewed");

    dfx(&x, true, true);
    x.clock.ctx = NULL; /* adapter measures a different clock */
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_REFUSED, "clock mismatch refused");

    dfx(&x, true, true);
    x.cfg.addr7 = 0x50u;
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_REFUSED, "bad address refused");

    dfx(&x, true, true);
    x.cfg.budget_us = 0u;
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_REFUSED, "zero budget refused");

    dfx(&x, true, true);
    x.cfg.config.mode = ADS1115_MODE_CONTINUOUS;
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_REFUSED, "continuous refused");
    CHECK(x.f.hw.hal_calls == 0u, "no bus access on any refusal");

    t06_diag_proposed_config(&x.cfg);
    CHECK(!x.cfg.hw_config_reviewed, "proposed config is not reviewed by default");
}

static void test_diag_terminal_paths(void)
{
    dfx_t x;
    t06_diag_state_t s;

    dfx(&x, true, true);
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    s = t06_diag_run(&x.d, 100u);
    printf("  diag mock run: %s last_status=%s code=%d\n", t06_diag_state_name(s),
           ads1115_status_name(x.d.obs.last_status), x.d.obs.code);
    CHECK(s == T06_DIAG_DONE, "mock ADS1115 conversion reaches DONE");
    CHECK(t06_diag_is_terminal(s), "terminal");
    CHECK(t06_diag_step(&x.d) == s, "terminal is sticky");

    dfx(&x, true, true);
    x.f.hw.addr_absent = true;
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_ABSENT, "NACK -> ABSENT");

    dfx(&x, true, true);
    x.f.hw.stuck_busy = true;
    t06_diag_init(&x.d, &x.cfg, &x.f.ad, &x.clock);
    t06_diag_trigger(&x.d);
    CHECK(t06_diag_run(&x.d, 100u) == T06_DIAG_BUS_FAULT, "stuck bus -> BUS_FAULT");
    CHECK(x.f.hw.starts == 0u, "stuck bus never started");
}

int main(void)
{
    test_write_read_ok();
    test_invalid_args_touch_nothing();
    test_init_validation();
    test_ready_at_expiry_is_timeout();
    test_phases_share_one_deadline();
    test_frozen_clock_ready_bounded();
    test_clock_wrap();
    test_busy_rejected_before_start();
    test_stale_drain();
    test_nack_error_precedence();
    test_nack_gets_bounded_stop_window();
    test_short_vs_active_timeout();
    test_unresolved_blocks_reuse();
    test_cleanup_frozen_clock_bounded();
    test_real_clock_backend_unsupported();
    test_diag_inert_gates();
    test_diag_terminal_paths();
    printf("T06-D1 native: %d checks, %d failed (synthetic, not hardware)\n",
           g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
