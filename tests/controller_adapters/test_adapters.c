/* Native synthetic tests for controller adapters. Evidence origin:
 * native_test against FAKE SDK shims; never hardware/host evidence. */
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "nvs_flash.h"
#include "ctrl_gpio_input.h"
#include "ctrl_nvs_settings.h"
#include "ctrl_ble_core.h"
#include "controller_report.h"

static int failures;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static ctrl_gpio_input_config good_gpio(void)
{
    ctrl_gpio_input_config c;
    const int32_t pins[6] = {1, 2, 3, 4, 5, 6};
    memset(&c, 0, sizeof(c));
    for (int i = 0; i < 6; ++i) {
        c.pins[i].gpio = pins[i];
        c.pins[i].polarity = CTRL_GPIO_ACTIVE_LOW;
        c.pins[i].pull = CTRL_GPIO_PULL_UP;
    }
    c.allowed_mask = 0x7Eu | (1ULL << 19) | (1ULL << 20) | (1ULL << 30);
    return c;
}

static void test_gpio(void)
{
    ctrl_gpio_input in;
    ctrl_gpio_input_config c;
    ctrl_gpio_detail d;
    ctrl_gpio_sample s;

    fake_gpio_reset();
    memset(&in, 0, sizeof(in));
    memset(&c, 0, sizeof(c));
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_NO_ALLOWED_MASK); /* zero config */

    c = good_gpio(); c.pins[2].polarity = 0;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_INVALID_POLARITY && d.index == 2);
    c = good_gpio(); c.pins[1].pull = 9;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_INVALID_PULL);
    c = good_gpio(); c.pins[0].gpio = 23; c.allowed_mask |= 1ULL << 23;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_PIN_NOT_GPIO);
    c = good_gpio(); c.pins[0].gpio = 64;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_PIN_NOT_GPIO);
    c = good_gpio(); c.pins[3].gpio = 19;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_PIN_RESERVED_USB && d.index == 3);
    c = good_gpio(); c.pins[3].gpio = 20;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_PIN_RESERVED_USB);
    c = good_gpio(); c.pins[4].gpio = 7;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_PIN_NOT_ALLOWED);
    c = good_gpio(); c.pins[5].gpio = 1;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_PIN_DUPLICATE && d.index == 5);
    CHECK(fake_gpio_log_count == 0); /* no SDK side effect before validation */
    CHECK(ctrl_gpio_input_read(&in, &s) == CTRL_GPIO_NOT_CONFIGURED && !s.valid);

    /* gpio_config fails on 4th pin: exactly pins 0..3 reset, nothing else. */
    c = good_gpio(); fake_gpio_fail_config_call = 3;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_SDK_ERROR && d.index == 3);
    CHECK(fake_gpio_log_count == 8);
    for (int i = 0; i < 4; ++i) {
        CHECK(fake_gpio_log[4 + i].kind == 2 && fake_gpio_log[4 + i].gpio == c.pins[i].gpio);
    }
    CHECK(ctrl_gpio_input_read(&in, &s) == CTRL_GPIO_NOT_CONFIGURED);

    fake_gpio_reset();
    c = good_gpio(); c.pins[4].polarity = CTRL_GPIO_ACTIVE_HIGH; c.pins[4].pull = CTRL_GPIO_PULL_DOWN;
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_OK);
    CHECK(fake_gpio_log[4].cfg.mode == GPIO_MODE_INPUT && fake_gpio_log[4].cfg.pull_down_en == GPIO_PULLDOWN_ENABLE &&
          fake_gpio_log[4].cfg.pull_up_en == GPIO_PULLUP_DISABLE && fake_gpio_log[4].cfg.intr_type == GPIO_INTR_DISABLE);
    CHECK(ctrl_gpio_input_configure(&in, &c, &d) == CTRL_GPIO_ALREADY_CONFIGURED);
    fake_gpio_levels[1] = 1; fake_gpio_levels[2] = 0; fake_gpio_levels[5] = 1;
    for (int g = 3; g <= 6; ++g) { if (g != 5) fake_gpio_levels[g] = 1; }
    CHECK(ctrl_gpio_input_read(&in, &s) == CTRL_GPIO_OK && s.valid);
    CHECK(s.raw_mask == 0x3Du && s.active_mask == 0x12u);
    fake_gpio_levels[3] = 7; /* undocumented level: no sample */
    CHECK(ctrl_gpio_input_read(&in, &s) == CTRL_GPIO_SDK_ERROR && !s.valid && s.active_mask == 0u);
    fake_gpio_fail_reset_gpio = 4;
    CHECK(ctrl_gpio_input_deconfigure(&in, &d) == CTRL_GPIO_ROLLBACK_FAILED);
    CHECK(ctrl_gpio_input_read(&in, &s) == CTRL_GPIO_FAULTED);
    fake_gpio_fail_reset_gpio = -1;
    CHECK(ctrl_gpio_input_deconfigure(&in, &d) == CTRL_GPIO_OK);
    CHECK(ctrl_gpio_input_read(&in, &s) == CTRL_GPIO_NOT_CONFIGURED);
}

static int all_zero(const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; ++i) { if (b[i] != 0u) return 0; }
    return 1;
}

static void test_nvs(void)
{
    ctrl_nvs_settings_store st;
    ctrl_nvs_detail d;
    controller_settings s;

    fake_nvs_reset();
    memset(&st, 0, sizeof(st));
    CHECK(ctrl_nvs_settings_load(&st, &s, &d) == CTRL_NVS_NOT_INITIALIZED && fake_nvs.open_ro == 0);
    fake_nvs.init_rc = ESP_ERR_NVS_NO_FREE_PAGES;
    CHECK(ctrl_nvs_settings_init(&st, &d) == CTRL_NVS_INIT_NEEDS_OPERATOR && d.sdk_err == ESP_ERR_NVS_NO_FREE_PAGES);
    fake_nvs.init_rc = ESP_ERR_NVS_NEW_VERSION_FOUND;
    CHECK(ctrl_nvs_settings_init(&st, &d) == CTRL_NVS_INIT_NEEDS_OPERATOR);
    fake_nvs.init_rc = ESP_FAIL;
    CHECK(ctrl_nvs_settings_init(&st, &d) == CTRL_NVS_STORAGE_ERROR);
    CHECK(fake_nvs.erase_calls == 0); /* never erased automatically */
    fake_nvs.init_rc = ESP_OK;
    CHECK(ctrl_nvs_settings_init(&st, &d) == CTRL_NVS_OK);

    memset(&s, 0xA5, sizeof(s));
    CHECK(ctrl_nvs_settings_load(&st, &s, &d) == CTRL_NVS_NOT_FOUND && all_zero(&s, sizeof(s))); /* namespace */
    fake_nvs.ns_exists = true;
    CHECK(ctrl_nvs_settings_load(&st, &s, &d) == CTRL_NVS_NOT_FOUND); /* key */
    fake_nvs.key_exists = true; fake_nvs.key_is_blob = false;
    CHECK(ctrl_nvs_settings_load(&st, &s, &d) == CTRL_NVS_CORRUPT);
    fake_nvs.key_is_blob = true; fake_nvs.blob_len = 59;
    CHECK(ctrl_nvs_settings_load(&st, &s, &d) == CTRL_NVS_CORRUPT && d.stored_length == 59u);
    fake_nvs.blob_len = 60; memset(fake_nvs.blob, 0, 60);
    memset(&s, 0xA5, sizeof(s));
    CHECK(ctrl_nvs_settings_load(&st, &s, &d) == CTRL_NVS_CORRUPT && d.codec == CONTROLLER_SETTINGS_BAD_MAGIC);
    CHECK(all_zero(&s, sizeof(s)));
    fake_nvs.get_rc = ESP_FAIL;
    CHECK(ctrl_nvs_settings_load(&st, &s, &d) == CTRL_NVS_STORAGE_ERROR && d.sdk_err == ESP_FAIL);
    fake_nvs.get_rc = ESP_OK;
    CHECK(fake_nvs.open_rw == 0 && fake_nvs.open_handles == 0); /* readonly, closed */

    /* Rejected (zero = invalid) settings never touch storage. */
    memset(&s, 0, sizeof(s));
    CHECK(ctrl_nvs_settings_save(&st, &s, &d) == CTRL_NVS_REJECTED_SETTINGS);
    CHECK(fake_nvs.open_rw == 0 && fake_nvs.set_calls == 0 && fake_nvs.commit_calls == 0);
    CHECK(fake_nvs.erase_calls == 0);
    /* NOT AUTHORED (see DELIVERY.md): save OK / commit failure / INVALID_VERSION
     * need a valid settings fixture or codec magic not read in this session. */
}

/* Descriptor parser: derives the input field layout from the map bytes. */
typedef struct { int offset, size, count; long lmin, lmax; int flags, page; } field;

static long sval(const uint8_t *p, int n)
{
    if (n == 1) return (int8_t)p[0];
    if (n == 2) return (int16_t)(uint16_t)(p[0] | (p[1] << 8));
    return 0;
}

static void test_descriptor(void)
{
    field f[8];
    int nf = 0, bits = 0, size = 0, count = 0, page = 0, depth = 0, report_id = -1;
    long lmin = 0, lmax = 0;
    size_t i = 0;
    const controller_report r = {0x05u, -32767, 12345, -127};
    uint8_t packed[6];

    while (i < CTRL_HID_REPORT_MAP_SIZE) {
        uint8_t pre = ctrl_hid_report_map[i];
        int n = (pre & 3) == 3 ? 4 : (pre & 3);
        const uint8_t *d = &ctrl_hid_report_map[i + 1];
        uint8_t tag = (uint8_t)(pre & 0xFC);
        if (tag == 0x04) page = d[0];
        else if (tag == 0x14) lmin = sval(d, n);
        else if (tag == 0x24) lmax = sval(d, n);
        else if (tag == 0x74) size = d[0];
        else if (tag == 0x94) count = d[0];
        else if (tag == 0x84) report_id = d[0];
        else if (tag == 0xA0) depth++;
        else if (tag == 0xC0) depth--;
        else if (tag == 0x80 && nf < 8) {
            f[nf].offset = bits; f[nf].size = size; f[nf].count = count;
            f[nf].lmin = lmin; f[nf].lmax = lmax; f[nf].flags = d[0]; f[nf].page = page;
            nf++; bits += size * count;
        }
        i += 1u + (size_t)n;
    }
    CHECK(i == CTRL_HID_REPORT_MAP_SIZE && depth == 0);
    CHECK(report_id == (int)CTRL_HID_REPORT_ID && ctrl_hid_report_reference[0] == CTRL_HID_REPORT_ID);
    CHECK(ctrl_hid_report_reference[1] == 0x01u);
    CHECK(bits == (int)(CONTROLLER_REPORT_SIZE * 8u) && nf == 4);
    CHECK(f[0].page == 0x09 && f[0].offset == 0 && f[0].size == 1 && f[0].count == 3 && f[0].flags == 0x02);
    CHECK((1u << f[0].count) - 1u == CONTROLLER_REPORT_BUTTON_MASK);
    CHECK(f[1].offset == 3 && f[1].size * f[1].count == 5 && (f[1].flags & 1));
    CHECK(f[2].offset == 8 && f[2].size == 16 && f[2].count == 2 && f[2].flags == 0x06);
    CHECK(f[2].lmin == -CONTROLLER_REPORT_XY_MAX && f[2].lmax == CONTROLLER_REPORT_XY_MAX);
    CHECK(f[3].offset == 40 && f[3].size == 8 && f[3].count == 1 && f[3].flags == 0x06);
    CHECK(f[3].lmin == -CONTROLLER_REPORT_WHEEL_MAX && f[3].lmax == CONTROLLER_REPORT_WHEEL_MAX);
    /* Extract fields at descriptor-derived offsets from the portable packer. */
    CHECK(controller_report_pack(&r, packed, sizeof(packed)) == CONTROLLER_REPORT_OK);
    CHECK((packed[f[0].offset / 8] & 0x07u) == 0x05u && (packed[0] & 0xF8u) == 0u);
    CHECK(sval(&packed[f[2].offset / 8], 2) == -32767 && sval(&packed[f[2].offset / 8 + 2], 2) == 12345);
    CHECK(sval(&packed[f[3].offset / 8], 1) == -127);
}

static ctrl_ble_readiness rd;
static void make_ready(uint16_t h, ctrl_ble_transition *t)
{
    ctrl_ble_transition_begin(&rd, t);
    CHECK(ctrl_ble_readiness_on_connect(&rd, h, true, t) == CTRL_RD_OK);
    CHECK(!t->ready);
    CHECK(ctrl_ble_readiness_on_encryption(&rd, h, true, t) == CTRL_RD_OK && !t->ready);
    CHECK(ctrl_ble_readiness_on_subscribe(&rd, h, true, t) == CTRL_RD_OK);
    CHECK(ctrl_ble_readiness_set_intent(&rd, true, t) == CTRL_RD_OK && t->ready);
}

static void test_readiness(void)
{
    ctrl_ble_transition t;
    ctrl_ble_readiness_init(&rd);
    CHECK(!ctrl_ble_readiness_ready(&rd));
    make_ready(7, &t);
    CHECK(t.generation == 1u && t.link_reset);
    /* Each gate removal clears readiness and signals reset. */
    ctrl_ble_transition_begin(&rd, &t);
    CHECK(ctrl_ble_readiness_on_subscribe(&rd, 7, false, &t) == CTRL_RD_OK && !t.ready && t.link_reset);
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_subscribe(&rd, 7, true, &t);
    CHECK(t.ready && !t.link_reset);
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_suspend(&rd, 7, true, &t);
    CHECK(!t.ready && t.link_reset);
    (void)ctrl_ble_readiness_on_suspend(&rd, 7, false, &t);
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_protocol(&rd, 7, false, &t);
    CHECK(!t.ready && t.link_reset);
    (void)ctrl_ble_readiness_on_protocol(&rd, 7, true, &t);
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_set_intent(&rd, false, &t);
    CHECK(!t.ready && t.link_reset);
    (void)ctrl_ble_readiness_set_intent(&rd, true, &t);
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_encryption(&rd, 7, false, &t);
    CHECK(!t.ready);
    (void)ctrl_ble_readiness_on_encryption(&rd, 7, true, &t);
    CHECK(ctrl_ble_readiness_ready(&rd));
    /* Wrong handle and second connection are ignored/rejected. */
    CHECK(ctrl_ble_readiness_on_subscribe(&rd, 8, false, &t) == CTRL_RD_IGNORED && t.ready);
    CHECK(ctrl_ble_readiness_on_connect(&rd, 8, true, &t) == CTRL_RD_ALREADY_CONNECTED && t.ready);
    /* Lost-then-regained within one poll still signals reset. */
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_subscribe(&rd, 7, false, &t);
    (void)ctrl_ble_readiness_on_subscribe(&rd, 7, true, &t);
    CHECK(t.was_ready && t.ready && t.link_reset);
    /* Disconnect clears everything; reconnect needs all gates again. */
    ctrl_ble_transition_begin(&rd, &t);
    CHECK(ctrl_ble_readiness_on_disconnect(&rd, 7, &t) == CTRL_RD_OK && !t.ready && !rd.encrypted && !rd.subscribed);
    ctrl_ble_transition_begin(&rd, &t);
    CHECK(ctrl_ble_readiness_on_connect(&rd, 7, true, &t) == CTRL_RD_OK && !t.ready && t.generation == 2u);
    (void)ctrl_ble_readiness_on_encryption(&rd, 7, true, &t);
    (void)ctrl_ble_readiness_on_subscribe(&rd, 7, true, &t);
    CHECK(t.ready && rd.intent); /* intent persists until explicitly cleared */
    /* Event loss: not ready until a fresh connection. */
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_event_loss(&rd, &t);
    CHECK(!t.ready && t.link_reset);
    CHECK(ctrl_ble_readiness_on_connect(&rd, 9, true, &t) == CTRL_RD_OK && t.generation == 3u);
    /* Generation exhaustion fails closed. */
    (void)ctrl_ble_readiness_on_host_reset(&rd, &t);
    rd.generation = UINT32_MAX;
    CHECK(ctrl_ble_readiness_on_connect(&rd, 1, true, &t) == CTRL_RD_GENERATION_EXHAUSTED && !rd.connected);
}

typedef struct { int calls; ctrl_tx_status result; uint32_t gen; uint8_t last[6]; } fake_tx;
static ctrl_tx_status tx_fn(void *ctx, const uint8_t report[6], uint32_t generation, int *rc)
{
    fake_tx *f = (fake_tx *)ctx;
    f->calls++; f->gen = generation; memcpy(f->last, report, 6);
    *rc = f->result == CTRL_TX_OK ? 0 : 6;
    return f->result;
}

static void test_bridge(void)
{
    controller_owner o;
    ctrl_owner_bridge b;
    fake_tx f;
    ctrl_ble_transition t;
    static const uint8_t neutral[6] = {0};

    memset(&f, 0, sizeof(f));
    CHECK(controller_owner_init(&o, 4) == CONTROLLER_OWNER_OK);
    CHECK(ctrl_owner_bridge_init(&b, &o, tx_fn, &f) == CONTROLLER_OWNER_OK);
    CHECK(ctrl_owner_bridge_service(&b) == CONTROLLER_OWNER_NOT_CONNECTED && f.calls == 0);
    ctrl_ble_readiness_init(&rd);
    make_ready(3, &t);
    CHECK(ctrl_owner_bridge_apply(&b, &t) == CONTROLLER_OWNER_OK && o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    CHECK(controller_owner_push_button(&o, CONTROLLER_REPORT_BUTTON_LEFT, true) == CONTROLLER_OWNER_GATED);
    CHECK(ctrl_owner_bridge_rearm(&b) == CONTROLLER_OWNER_REARM_REJECTED); /* neutral first */
    CHECK(ctrl_owner_bridge_service(&b) == CONTROLLER_OWNER_OK && f.calls == 1 && f.gen == 1u);
    CHECK(memcmp(f.last, neutral, 6) == 0);
    CHECK(ctrl_owner_bridge_rearm(&b) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_push_button(&o, CONTROLLER_REPORT_BUTTON_LEFT, true) == CONTROLLER_OWNER_OK);
    CHECK(ctrl_owner_bridge_service(&b) == CONTROLLER_OWNER_OK && f.last[0] == 0x01u);
    /* Subscription loss: owner disconnected, nothing sent. */
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_subscribe(&rd, 3, false, &t);
    CHECK(ctrl_owner_bridge_apply(&b, &t) == CONTROLLER_OWNER_OK && o.phase == CONTROLLER_OWNER_PHASE_DISCONNECTED);
    CHECK(ctrl_owner_bridge_service(&b) == CONTROLLER_OWNER_NOT_CONNECTED && f.calls == 2);
    /* Reconnect (generation 2) starts with neutral again. */
    ctrl_ble_transition_begin(&rd, &t);
    (void)ctrl_ble_readiness_on_disconnect(&rd, 3, &t);
    (void)ctrl_owner_bridge_apply(&b, &t);
    make_ready(4, &t);
    CHECK(ctrl_owner_bridge_apply(&b, &t) == CONTROLLER_OWNER_OK && o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    f.result = CTRL_TX_STALE;
    CHECK(ctrl_owner_bridge_service(&b) == CONTROLLER_OWNER_SUBMIT_FAILED && f.gen == 2u && b.tx_fail_count == 1u);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_NEUTRAL_REQUIRED);
    f.result = CTRL_TX_OK;
    CHECK(ctrl_owner_bridge_service(&b) == CONTROLLER_OWNER_OK && memcmp(f.last, neutral, 6) == 0);
    CHECK(o.phase == CONTROLLER_OWNER_PHASE_AWAITING_REARM);
}

static void test_root_regressions(void)
{
    ctrl_gpio_input input = {0};
    ctrl_gpio_input_config pins = good_gpio();
    ctrl_gpio_detail gd;
    fake_gpio_reset();
    fake_gpio_fail_config_call = 1; /* only pins1,2 touched */
    fake_gpio_fail_reset_gpio = 1;
    CHECK(ctrl_gpio_input_configure(&input, &pins, &gd) == CTRL_GPIO_ROLLBACK_FAILED);
    CHECK(input.owned_count == 2u);
    fake_gpio_log_count = 0;
    fake_gpio_fail_reset_gpio = -1;
    CHECK(ctrl_gpio_input_deconfigure(&input, &gd) == CTRL_GPIO_OK);
    CHECK(fake_gpio_log_count == 2 && fake_gpio_log[0].gpio == 1 && fake_gpio_log[1].gpio == 2);

    ctrl_nvs_settings_store store = {0};
    ctrl_nvs_detail detail;
    controller_settings cfg = {0}, loaded;
    cfg.axes.x = (controller_axis_config){-1000,0,1000,100,200};
    cfg.axes.y = cfg.axes.x;
    cfg.axes.maximum_age_ms = 100u;
    cfg.motion = (controller_motion_config){1000,1000,100,50};
    cfg.button = (controller_button_config){5,7,50};
    cfg.encoder = (controller_encoder_config){4,0};
    fake_nvs_reset();
    CHECK(ctrl_nvs_settings_init(&store, &detail) == CTRL_NVS_OK);
    CHECK(fake_nvs.set_calls == 0 && fake_nvs.commit_calls == 0);
    CHECK(ctrl_nvs_settings_save(&store, &cfg, &detail) == CTRL_NVS_OK);
    CHECK(fake_nvs.set_calls == 1 && fake_nvs.commit_calls == 1 && fake_nvs.open_handles == 0);
    CHECK(ctrl_nvs_settings_load(&store, &loaded, &detail) == CTRL_NVS_OK);
    CHECK(loaded.axes.x.minimum == -1000 && loaded.button.release_ms == 7);
    fake_nvs.commit_rc = ESP_FAIL;
    CHECK(ctrl_nvs_settings_save(&store, &cfg, &detail) == CTRL_NVS_COMMIT_FAILED);
    CHECK(detail.sdk_err == ESP_FAIL && fake_nvs.open_handles == 0);
    fake_nvs.commit_rc = ESP_OK;
    fake_nvs.set_rc = ESP_FAIL;
    int commits = fake_nvs.commit_calls;
    CHECK(ctrl_nvs_settings_save(&store, &cfg, &detail) == CTRL_NVS_STORAGE_ERROR);
    CHECK(fake_nvs.commit_calls == commits && fake_nvs.open_handles == 0);
    fake_nvs.set_rc = ESP_OK;
    fake_nvs.blob[4] = 2u; /* unsupported version checked before CRC */
    CHECK(ctrl_nvs_settings_load(&store, &loaded, &detail) == CTRL_NVS_INVALID_VERSION);
    CHECK(all_zero(&loaded, sizeof loaded) && fake_nvs.open_handles == 0);
    CHECK(fake_nvs.erase_calls == 0);
}

int main(void)
{
    test_gpio();
    test_nvs();
    test_descriptor();
    test_readiness();
    test_bridge();
    test_root_regressions();
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
