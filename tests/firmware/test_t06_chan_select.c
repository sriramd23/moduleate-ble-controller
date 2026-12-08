/* T06 next-session channel-select native tests (batch15).
 * SOFTWARE evidence only (native_test, synthetic mock).  No hardware.
 * Oracle for MUX values: SBAS444E Table 8-3 (AINx/GND = 100b..111b at bits
 * 14:12), written as literals here rather than recomputed from the core. */
#include <stdio.h>
#include <string.h>

#include "mock_i2c.h"
#include "t06_chan_select.h"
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

#define GOOD T06_CHAN_GATE_MAGIC

static void test_constants(void)
{
    CHECK(T06_CHAN_GATE_MAGIC == 0x54303647u, "gate magic retained");
    CHECK(T06_CHAN_SELECTOR_INVALID > 3u, "reset selector is not a channel");
    CHECK(!t06_chan_selector_valid(T06_CHAN_SELECTOR_INVALID, NULL),
          "reset selector refused");
}

static void test_selector_values(void)
{
    static const uint32_t bad[] = {4u, 5u, 7u, 8u, 255u, 256u, 257u, 260u,
                                   0xFFFFFF00u, 0x80000000u,
                                   0x7FFFFFFFu, 0xFFFFFFFEu, 0xFFFFFFFFu};
    ads1115_channel_t ch;
    uint32_t i;
    for (i = 0u; i < 4u; ++i) {
        ch = (ads1115_channel_t)99;
        CHECK(t06_chan_selector_valid(i, &ch) && (uint32_t)ch == i,
              "0..3 map to AIN0..AIN3");
    }
    for (i = 0u; i < sizeof bad / sizeof bad[0]; ++i) {
        ch = (ads1115_channel_t)99;
        CHECK(!t06_chan_selector_valid(bad[i], &ch), "out of range refused");
        CHECK((int)ch == 99, "refusal leaves channel untouched");
    }
}

static void test_admission_refusals(void)
{
    t06_diag_cfg_t cfg;
    t06_diag_cfg_t sentinel;
    t06_chan_admission_t r;

    memset(&sentinel, 0xA5, sizeof sentinel);

    cfg = sentinel;
    CHECK(!t06_chan_admit(GOOD, 0u, true, 256u, &cfg, &r), "256 refused");
    CHECK(r.refusal_mask == T06_CHAN_REFUSE_CHANNEL, "only channel reason");
    CHECK(r.selector_snapshot == 256u, "raw selector snapshotted");
    CHECK(r.selected_channel == T06_CHAN_SELECTOR_INVALID, "no channel");
    CHECK(memcmp(&cfg, &sentinel, sizeof cfg) == 0, "cfg untouched on refusal");

    cfg = sentinel;
    CHECK(!t06_chan_admit(GOOD, 0u, true, 0xFFFFFFFFu, &cfg, &r),
          "UINT32_MAX refused");
    CHECK(r.refusal_mask == T06_CHAN_REFUSE_CHANNEL, "UINT32_MAX reason");
    CHECK(r.selector_snapshot == 0xFFFFFFFFu, "UINT32_MAX snapshot");
    CHECK(memcmp(&cfg, &sentinel, sizeof cfg) == 0, "cfg untouched");

    cfg = sentinel;
    CHECK(!t06_chan_admit(GOOD, 0u, true, 4u, &cfg, &r), "4 refused");

    cfg = sentinel;
    CHECK(!t06_chan_admit(0u, 0u, true, 1u, &cfg, &r), "gate 0 refused");
    CHECK(r.refusal_mask == T06_CHAN_REFUSE_GATE && r.selected_channel == 1u,
          "gate reason, valid channel still snapshotted");
    CHECK(memcmp(&cfg, &sentinel, sizeof cfg) == 0, "cfg untouched");

    CHECK(!t06_chan_admit(GOOD + 1u, 0u, true, 1u, &cfg, &r), "near-magic refused");
    CHECK(!t06_chan_admit(GOOD, 1u, true, 2u, &cfg, &r) &&
          r.refusal_mask == T06_CHAN_REFUSE_DISCARD, "discard refused");
    CHECK(!t06_chan_admit(GOOD, 0u, false, 3u, &cfg, &r) &&
          r.refusal_mask == T06_CHAN_REFUSE_CLOCK, "clock refused");
    CHECK(!t06_chan_admit(GOOD, 0u, true, 0u, NULL, &r) &&
          r.refusal_mask == T06_CHAN_REFUSE_CONFIG, "NULL cfg refused");
    CHECK(!t06_chan_admit(0u, 7u, false, 256u, &cfg, &r) &&
          r.refusal_mask == (T06_CHAN_REFUSE_GATE | T06_CHAN_REFUSE_DISCARD |
                             T06_CHAN_REFUSE_CLOCK | T06_CHAN_REFUSE_CHANNEL),
          "all reasons reported together");
    CHECK(memcmp(&cfg, &sentinel, sizeof cfg) == 0, "cfg still untouched");
    CHECK(!t06_chan_admit(GOOD, 0u, true, 256u, &cfg, NULL), "NULL res ok");
}

typedef struct {
    mock_i2c_t hw;
    t06_i2c_hal_t hal;
    mock_clock_t clk;
    t06_i2c_adapter_t ad;
    t06_clock_t clock;
    t06_diag_t d;
} rig_t;

/* Mirrors the target main order: admission first; HAL bind/adapter init and
 * diagnostic only when admitted.  Returns final state or REFUSED. */
static t06_diag_state_t rig_run(rig_t *x, uint32_t gate, uint32_t discard,
                                uint32_t selector, t06_chan_admission_t *r)
{
    t06_diag_cfg_t cfg;
    t06_i2c_cfg_t acfg;
    memset(x, 0, sizeof(*x));
    mock_i2c_reset(&x->hw);
    x->clk.tick_us = 1u;
    x->clock.now_us = mock_clock_now;
    x->clock.ctx = &x->clk;
    x->clock.supported = true;
    if (!t06_chan_admit(gate, discard, x->clock.supported, selector, &cfg, r)) {
        return T06_DIAG_REFUSED;
    }
    mock_i2c_bind(&x->hw, &x->hal);
    acfg.transaction_timeout_us = 50000u;
    acfg.max_iterations = 100000u;
    acfg.cleanup_iterations = 1000u;
    CHECK(t06_i2c_adapter_init(&x->ad, &x->hal, &acfg, mock_clock_now, &x->clk),
          "adapter init");
    t06_diag_init(&x->d, &cfg, &x->ad, &x->clock);
    t06_diag_trigger(&x->d);
    return t06_diag_run(&x->d, 100u);
}

static void test_invalid_selector_no_bus(void)
{
    static const uint32_t bad[] = {4u, 256u, 0xFFFFFFFFu};
    rig_t x;
    t06_chan_admission_t r;
    uint32_t i;
    for (i = 0u; i < 3u; ++i) {
        CHECK(rig_run(&x, GOOD, 0u, bad[i], &r) == T06_DIAG_REFUSED,
              "invalid selector refused");
        CHECK(x.hw.hal_calls == 0u && x.hw.starts == 0u && x.clk.reads == 0u,
              "no HAL call, START or clock read before refusal");
        CHECK(r.refusal_mask == T06_CHAN_REFUSE_CHANNEL, "channel reason");
    }
    CHECK(rig_run(&x, 0u, 0u, 2u, &r) == T06_DIAG_REFUSED &&
          x.hw.hal_calls == 0u, "missing gate: no bus");
}

static void test_valid_channels_mux(void)
{
    /* Encoded config with OS=0 for 128 SPS, +/-4.096 V, single-shot,
     * comparator disabled, per Table 8-3 fields: 0x4383 was also the value
     * displayed on the physical AIN0 observation (17283). */
    static const uint16_t written[4] = {0x4383u, 0x5383u, 0x6383u, 0x7383u};
    static const uint16_t mux[4] = {0x4000u, 0x5000u, 0x6000u, 0x7000u};
    rig_t x;
    t06_chan_admission_t r;
    uint32_t i;
    for (i = 0u; i < 4u; ++i) {
        t06_diag_state_t s = rig_run(&x, GOOD, 0u, i, &r);
        CHECK(r.refusal_mask == 0u && r.selector_snapshot == i &&
              r.selected_channel == i, "admitted snapshot");
        CHECK(s == T06_DIAG_DONE, "one mock conversion reaches DONE");
        CHECK(x.d.obs.config_written == written[i], "config_written MUX");
        CHECK((x.d.obs.config_readback & 0x7000u) == mux[i], "readback MUX");
        CHECK((x.hw.reg[1] & 0x7000u) == mux[i], "mock register MUX");
        CHECK((x.hw.reg[1] & 0x8000u) != 0u, "start wrote OS=1");
        CHECK(x.d.cfg.addr7 == 0x48u && x.d.cfg.config.pga == ADS1115_PGA_4_096V &&
              x.d.cfg.config.rate == ADS1115_DR_128SPS &&
              x.d.cfg.config.mode == ADS1115_MODE_SINGLE_SHOT &&
              x.d.cfg.config.comp_que == ADS1115_COMP_QUE_DISABLE &&
              x.d.cfg.hw_config_reviewed, "rest of first-test profile retained");
        CHECK(t06_diag_step(&x.d) == T06_DIAG_DONE && x.hw.starts > 0u,
              "terminal sticky");
        {
            uint32_t starts = x.hw.starts;
            (void)t06_diag_run(&x.d, 100u);
            CHECK(x.hw.starts == starts, "no retry after terminal");
        }
    }
}

int main(void)
{
    test_constants();
    test_selector_values();
    test_admission_refusals();
    test_invalid_selector_no_bus();
    test_valid_channels_mux();
    printf("T06 channel-select native: %d checks, %d failed (synthetic, not hardware)\n",
           g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
