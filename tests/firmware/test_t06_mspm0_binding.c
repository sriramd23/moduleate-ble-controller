/* test_t06_mspm0_binding.c - native synthetic tests: timebase arithmetic and
 * MSPM0 I2C binding state mapping over a fake register model. NOT hardware. */
#include <stdio.h>
#include <string.h>

#include "t06_i2c_mspm0.h"
#include "t06_timebase.h"

static int g_checks, g_failed;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; \
    printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

typedef struct {
    uint32_t msr, ev;
    int txcnt, rxcnt, starts, flush_begins, flush_ends, enables, disables;
    int flush_stuck;
    uint8_t rxv;
    bool started_read;
    uint16_t start_len;
} fake_t;

static uint32_t f_msr(void *r) { return ((fake_t *)r)->msr; }
static uint32_t f_ev(void *r) { return ((fake_t *)r)->ev; }
static void f_clr(void *r, uint32_t e) { ((fake_t *)r)->ev &= ~e; }
static void f_start(void *r, uint8_t a, bool rd, uint16_t n)
{ fake_t *f = r; (void)a; f->starts++; f->started_read = rd; f->start_len = n; }
static bool f_txfull(void *r) { return ((fake_t *)r)->txcnt >= 8; }
static bool f_txempty(void *r) { fake_t *f = r; return f->flush_stuck == 0 && f->txcnt == 0; }
static bool f_rxempty(void *r) { return ((fake_t *)r)->rxcnt == 0; }
static void f_tx(void *r, uint8_t b) { (void)b; ((fake_t *)r)->txcnt++; }
static uint8_t f_rx(void *r) { fake_t *f = r; f->rxcnt--; return f->rxv; }
static void f_fb(void *r) { fake_t *f = r; f->flush_begins++; f->txcnt = 0; f->rxcnt = 0; }
static void f_fe(void *r) { ((fake_t *)r)->flush_ends++; }
static void f_en(void *r, bool on) { fake_t *f = r; if (on) f->enables++; else f->disables++; }
static void f_mc(void *r) { (void)r; }

static const t06_i2c_raw_t RAW = { f_msr, f_ev, f_clr, f_start, f_txfull,
    f_txempty, f_rxempty, f_tx, f_rx, f_fb, f_fe, f_en, f_mc };

static void setup(fake_t *f, t06_i2c_mspm0_t *s, t06_i2c_hal_t *h)
{
    memset(f, 0, sizeof(*f));
    t06_i2c_mspm0_bind(s, &RAW, f, h);
}

static void test_timebase(void)
{
    uint32_t d = 99u;
    CHECK(t06_tb_exact_div(T06_TB_MFCLK_HZ, &d) && d == 4u);
    d = 99u;
    CHECK(!t06_tb_exact_div(32000000u, &d) && d == 99u); /* /32 > /8: refuse */
    CHECK(!t06_tb_exact_div(4000001u, &d));
    CHECK(!t06_tb_exact_div(0u, &d));
    CHECK(t06_tb_exact_div(8000000u, &d) && d == 8u);
    CHECK(t06_tb_elapsed(0xFFFFFFF0u, 0x10u) == 0x20u); /* across 2^32 wrap */
    CHECK(t06_tb_elapsed(5u, 5u) == 0u);
    CHECK(T06_TB_LOAD == 0xFFFFFFFFu);
}

static void test_write_defers_start_and_latency(void)
{
    fake_t f; t06_i2c_mspm0_t s; t06_i2c_hal_t h;
    setup(&f, &s, &h);
    CHECK(h.is_idle(h.hw) && !h.is_busy(h.hw));
    f.ev = T06_EV_NACK; /* stale event before transfer is discarded */
    CHECK(h.is_idle(h.hw) && !h.take_nack(h.hw));
    h.start_transfer(h.hw, 0x48, false, 3);
    CHECK(f.starts == 0);           /* START deferred until FIFO loaded */
    CHECK(!h.is_idle(h.hw));        /* raw !BUSY before START is not done */
    h.tx_byte(h.hw, 1); h.tx_byte(h.hw, 2);
    CHECK(f.starts == 0 && h.tx_ready(h.hw));
    h.tx_byte(h.hw, 3);
    CHECK(f.starts == 1 && !f.started_read && f.start_len == 3);
    CHECK(!h.tx_ready(h.hw));
    CHECK(!h.is_idle(h.hw));        /* START latency: BUSY not yet set, no event */
    f.msr = T06_MSR_BUSY;
    CHECK(!h.is_idle(h.hw));
    f.ev = T06_EV_TXDONE;           /* done latched while still BUSY */
    CHECK(!h.is_idle(h.hw));
    f.msr = 0u;
    CHECK(h.is_idle(h.hw) && !h.has_error(h.hw));
}

static void test_read_nack_error(void)
{
    fake_t f; t06_i2c_mspm0_t s; t06_i2c_hal_t h;
    setup(&f, &s, &h);
    h.start_transfer(h.hw, 0x48, true, 2);
    CHECK(f.starts == 1 && f.started_read && !h.tx_ready(h.hw));
    f.rxcnt = 1; f.rxv = 0xA5;
    CHECK(h.rx_available(h.hw) && h.rx_byte(h.hw) == 0xA5);
    f.ev = T06_EV_NACK;
    CHECK(h.take_nack(h.hw));
    CHECK(!h.take_nack(h.hw));      /* at most once per event */
    CHECK(h.is_idle(h.hw));         /* NACK ends transfer (auto STOP, TRM p1336) */
    setup(&f, &s, &h);
    h.start_transfer(h.hw, 0x48, true, 1);
    f.ev = T06_EV_ARBLOST;
    CHECK(h.has_error(h.hw) && h.has_error(h.hw)); /* sticky until abort */
    h.start_transfer(h.hw, 0x48, true, 1);          /* while active: refused */
    CHECK(f.starts == 1);
}

static void test_abort_bounded_flush(void)
{
    fake_t f; t06_i2c_mspm0_t s; t06_i2c_hal_t h;
    int i;
    setup(&f, &s, &h);
    h.start_transfer(h.hw, 0x48, false, 2);
    h.tx_byte(h.hw, 1);
    f.flush_stuck = 1;
    h.abort_flush(h.hw);
    CHECK(f.disables == 1 && f.flush_begins == 1 && !h.has_error(h.hw));
    for (i = 0; i < 5; ++i) {       /* finite per call, settles never */
        CHECK(!h.is_idle(h.hw) && h.is_busy(h.hw));
    }
    CHECK(f.enables == 0 && f.flush_ends == 0 && !h.rx_available(h.hw));
    f.flush_stuck = 0;
    CHECK(h.is_idle(h.hw) && f.flush_ends == 1 && f.enables == 1);
    CHECK(!h.is_busy(h.hw));
    /* tx_byte without start is a contract violation -> error, no write */
    h.tx_byte(h.hw, 9);
    CHECK(f.txcnt == 0 && h.has_error(h.hw));
}

int main(void)
{
    test_timebase();
    test_write_defers_start_and_latency();
    test_read_nack_error();
    test_abort_bounded_flush();
    printf("T06 MSPM0 binding native: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
