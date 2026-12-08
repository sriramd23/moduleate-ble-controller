/* Native tests for SETTINGS-22OCT (synthetic inputs; not hardware evidence). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "br_settings.h"
#include "motion_profile.h"

static int g_pass, g_fail;
#define CHECK(c)                                                                   \
    do {                                                                           \
        if (c) {                                                                   \
            g_pass++;                                                              \
        } else {                                                                   \
            g_fail++;                                                              \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                     \
        }                                                                          \
    } while (0)

static br_runtime_config_t measured(void)
{
    br_runtime_config_t c;
    const rm_profile_t p = MOTION_PROFILE_INITIALIZER;
    memset(&c, 0, sizeof c);
    c.profile = p;
    c.pipeline.button.press_ms = 10u;
    c.pipeline.button.release_ms = 10u;
    c.pipeline.button.maximum_gap_ms = 20u;
    c.pipeline.encoder.transitions_per_step = 4u;
    c.pipeline.encoder.invert = 0u;
    return c;
}

static bool cfg_equal(const br_runtime_config_t *a, const br_runtime_config_t *b)
{
    const controller_axis_config *ax[2] = {&a->profile.axes.x, &a->profile.axes.y};
    const controller_axis_config *bx[2] = {&b->profile.axes.x, &b->profile.axes.y};
    int i;
    for (i = 0; i < 2; i++) {
        if (ax[i]->minimum != bx[i]->minimum || ax[i]->centre != bx[i]->centre ||
            ax[i]->maximum != bx[i]->maximum || ax[i]->exit_deadzone != bx[i]->exit_deadzone ||
            ax[i]->enter_deadzone != bx[i]->enter_deadzone)
            return false;
    }
    return a->profile.calibration_valid == b->profile.calibration_valid &&
           a->profile.mapping_valid == b->profile.mapping_valid &&
           a->profile.axes.maximum_age_ms == b->profile.axes.maximum_age_ms &&
           a->profile.motion.x_max_counts_per_second == b->profile.motion.x_max_counts_per_second &&
           a->profile.motion.y_max_counts_per_second == b->profile.motion.y_max_counts_per_second &&
           a->profile.motion.max_delta_per_update == b->profile.motion.max_delta_per_update &&
           a->profile.motion.maximum_interval_ms == b->profile.motion.maximum_interval_ms &&
           a->profile.swap_axes == b->profile.swap_axes &&
           a->profile.invert_x == b->profile.invert_x &&
           a->profile.invert_y == b->profile.invert_y &&
           a->pipeline.button.press_ms == b->pipeline.button.press_ms &&
           a->pipeline.button.release_ms == b->pipeline.button.release_ms &&
           a->pipeline.button.maximum_gap_ms == b->pipeline.button.maximum_gap_ms &&
           a->pipeline.encoder.transitions_per_step == b->pipeline.encoder.transitions_per_step &&
           a->pipeline.encoder.invert == b->pipeline.encoder.invert;
}

static bool all_zero(const void *p, size_t n)
{
    const unsigned char *b = (const unsigned char *)p;
    size_t i;
    for (i = 0; i < n; i++)
        if (b[i] != 0u) return false;
    return true;
}

static void put_crc(uint8_t *env)
{
    uint32_t c = controller_settings_crc32(env, BR_ENV_SIZE - 4u);
    env[69] = (uint8_t)c;
    env[70] = (uint8_t)(c >> 8);
    env[71] = (uint8_t)(c >> 16);
    env[72] = (uint8_t)(c >> 24);
}

static void encode_ok(const br_runtime_config_t *c, uint8_t *env)
{
    size_t w = 99u;
    controller_settings_status in = CONTROLLER_SETTINGS_INVALID_ARGUMENT;
    CHECK(br_env_encode(c, env, BR_ENV_SIZE, &w, &in) == BR_ENV_OK);
    CHECK(w == BR_ENV_SIZE && in == CONTROLLER_SETTINGS_OK);
}

/* Decode must fail with want and leave a zero (invalid) configuration. */
static void expect_decode(const uint8_t *buf, size_t len, br_env_status_t want)
{
    br_runtime_config_t out;
    memset(&out, 0xA5, sizeof out);
    CHECK(br_env_decode(buf, len, &out, NULL) == want);
    CHECK(all_zero(&out, sizeof out));
    CHECK(!out.profile.calibration_valid && !out.profile.mapping_valid);
}

static void test_envelope(void)
{
    br_runtime_config_t c = measured(), back;
    uint8_t env[BR_ENV_SIZE + 4u], bad[BR_ENV_SIZE + 4u];
    controller_settings_status in;
    size_t w;
    unsigned f;

    CHECK(br_runtime_config_valid(&c));
    encode_ok(&c, env);
    CHECK(memcmp(env, "BRPE", 4) == 0 && env[4] == 1u && env[5] == 0u && env[6] == 61u);
    CHECK(env[68] == (BR_ENV_FLAG_SWAP | BR_ENV_FLAG_INVERT_Y)); /* measured mapping */
    memset(&back, 0xA5, sizeof back);
    CHECK(br_env_decode(env, BR_ENV_SIZE, &back, &in) == BR_ENV_OK && in == CONTROLLER_SETTINGS_OK);
    CHECK(cfg_equal(&c, &back));
    CHECK(rm_profile_check(&back.profile) == RM_STATUS_OK);

    for (f = 0u; f < 8u; f++) { /* every mapping combination survives */
        br_runtime_config_t m = measured();
        m.profile.swap_axes = (f & 1u) != 0u;
        m.profile.invert_x = (f & 2u) != 0u;
        m.profile.invert_y = (f & 4u) != 0u;
        encode_ok(&m, bad);
        CHECK(bad[68] == (uint8_t)f);
        CHECK(br_env_decode(bad, BR_ENV_SIZE, &back, NULL) == BR_ENV_OK && cfg_equal(&m, &back));
    }

    /* encode errors: zeroed output, written 0 */
    memset(bad, 0x5A, sizeof bad);
    w = 7u;
    CHECK(br_env_encode(&c, bad, BR_ENV_SIZE - 1u, &w, NULL) == BR_ENV_BUFFER_TOO_SMALL);
    CHECK(w == 0u && all_zero(bad, BR_ENV_SIZE - 1u) && bad[BR_ENV_SIZE - 1u] == 0x5Au);
    CHECK(br_env_encode(NULL, bad, sizeof bad, &w, NULL) == BR_ENV_INVALID_ARGUMENT && w == 0u);
    CHECK(br_env_encode(&c, NULL, sizeof bad, &w, NULL) == BR_ENV_INVALID_ARGUMENT);
    CHECK(br_env_encode(&c, bad, sizeof bad, NULL, NULL) == BR_ENV_INVALID_ARGUMENT);
    {
        br_runtime_config_t u = measured();
        u.profile.calibration_valid = false;
        memset(bad, 0x5A, sizeof bad);
        CHECK(br_env_encode(&u, bad, sizeof bad, &w, NULL) == BR_ENV_PROFILE_REJECTED);
        CHECK(all_zero(bad, BR_ENV_SIZE));
        u = measured();
        u.profile.mapping_valid = false;
        CHECK(br_env_encode(&u, bad, sizeof bad, &w, NULL) == BR_ENV_PROFILE_REJECTED);
        u = measured();
        u.pipeline.button.maximum_gap_ms = UINT32_MAX; /* pipeline rejects */
        CHECK(br_env_encode(&u, bad, sizeof bad, &w, NULL) == BR_ENV_PROFILE_REJECTED);
        u = measured();
        u.pipeline.encoder.transitions_per_step = 0u;
        CHECK(br_env_encode(&u, bad, sizeof bad, &w, NULL) == BR_ENV_PROFILE_REJECTED);
    }

    /* decode: every invalid format, zero-filled output */
    {
        br_runtime_config_t out;
        memset(&out, 0xA5, sizeof out);
        CHECK(br_env_decode(NULL, BR_ENV_SIZE, &out, NULL) == BR_ENV_INVALID_ARGUMENT);
        CHECK(all_zero(&out, sizeof out));
        CHECK(br_env_decode(env, BR_ENV_SIZE, NULL, NULL) == BR_ENV_INVALID_ARGUMENT);
    }
    expect_decode(env, 0u, BR_ENV_TRUNCATED);
    expect_decode(env, 7u, BR_ENV_TRUNCATED);
    expect_decode(env, 8u, BR_ENV_TRUNCATED);
    expect_decode(env, BR_ENV_SIZE - 1u, BR_ENV_TRUNCATED);
    memcpy(bad, env, BR_ENV_SIZE);
    bad[BR_ENV_SIZE] = 0u;
    expect_decode(bad, BR_ENV_SIZE + 1u, BR_ENV_TRAILING_BYTES);
    memcpy(bad, env, BR_ENV_SIZE); bad[0] ^= 0x01u;
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_BAD_MAGIC);
    memcpy(bad, env, BR_ENV_SIZE); bad[4] = 2u;
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_UNSUPPORTED_VERSION);
    memcpy(bad, env, BR_ENV_SIZE); bad[4] = 0u;
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_UNSUPPORTED_VERSION);
    memcpy(bad, env, BR_ENV_SIZE); bad[5] = 1u;
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_UNSUPPORTED_VERSION);
    memcpy(bad, env, BR_ENV_SIZE); bad[6] = 60u;
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_BAD_LENGTH);
    memcpy(bad, env, BR_ENV_SIZE); bad[7] = 1u;
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_BAD_LENGTH);
    memcpy(bad, env, BR_ENV_SIZE); bad[30] ^= 0x10u;            /* payload bit */
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_CRC_MISMATCH);
    memcpy(bad, env, BR_ENV_SIZE); bad[68] ^= BR_ENV_FLAG_INVERT_X; /* flag bit */
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_CRC_MISMATCH);
    memcpy(bad, env, BR_ENV_SIZE); bad[72] ^= 0x80u;            /* CRC bit */
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_CRC_MISMATCH);
    for (f = 3u; f < 8u; f++) {
        memcpy(bad, env, BR_ENV_SIZE);
        bad[68] = (uint8_t)(bad[68] | (1u << f));
        put_crc(bad);
        expect_decode(bad, BR_ENV_SIZE, BR_ENV_BAD_FLAGS);
    }
    /* inner frame damaged under a valid outer CRC */
    memcpy(bad, env, BR_ENV_SIZE); bad[8] ^= 0x01u; put_crc(bad);
    expect_decode(bad, BR_ENV_SIZE, BR_ENV_SETTINGS_REJECTED);
    CHECK(br_env_decode(bad, BR_ENV_SIZE, &c, &in) == BR_ENV_SETTINGS_REJECTED &&
          in == CONTROLLER_SETTINGS_BAD_MAGIC);
    memcpy(bad, env, BR_ENV_SIZE); bad[30] ^= 0x01u; put_crc(bad);
    CHECK(br_env_decode(bad, BR_ENV_SIZE, &c, &in) == BR_ENV_SETTINGS_REJECTED &&
          in == CONTROLLER_SETTINGS_CHECKSUM_MISMATCH);
    /* inner frame valid but profile rejected by rm_profile_check */
    {
        br_runtime_config_t m = measured();
        controller_settings s;
        memset(&s, 0, sizeof s);
        s.axes = m.profile.axes;
        s.axes.maximum_age_ms = 50u; /* != RM_AXIS_MAX_AGE_MS */
        s.motion = m.profile.motion;
        s.button = m.pipeline.button;
        s.encoder = m.pipeline.encoder;
        memcpy(bad, env, BR_ENV_SIZE);
        CHECK(controller_settings_encode(&s, bad + 8, 60u, &w) == CONTROLLER_SETTINGS_OK);
        put_crc(bad);
        expect_decode(bad, BR_ENV_SIZE, BR_ENV_PROFILE_REJECTED);
    }
}

/* ------------------------------ gesture ------------------------------ */
#define M_L 0x01u
#define M_R 0x02u
#define M_M 0x04u
#define M_E 0x08u
#define M_ME (M_M | M_E)

typedef struct {
    br_boot_gesture_t g;
    int64_t t;
    unsigned saves, dones;
} gs_t;

static br_boot_act_t gs_feed(gs_t *s, int64_t dt, bool valid, uint8_t mask)
{
    br_boot_act_t a;
    s->t += dt;
    a = br_boot_gesture_step(&s->g, s->t, valid, mask);
    if (a == BR_BOOT_ACT_SAVE) s->saves++;
    if (a == BR_BOOT_ACT_DONE) s->dones++;
    return a;
}

/* Feeds mask every 1 ms for dur_us; returns the first non-NONE action. */
static br_boot_act_t gs_hold(gs_t *s, uint8_t mask, int64_t dur_us)
{
    int64_t end = s->t + dur_us;
    while (s->t < end) {
        br_boot_act_t a = gs_feed(s, 1000, true, mask);
        if (a != BR_BOOT_ACT_NONE) return a;
    }
    return BR_BOOT_ACT_NONE;
}

static void gs_start(gs_t *s, int64_t t0)
{
    memset(s, 0, sizeof *s);
    br_boot_gesture_init(&s->g);
    s->t = t0;
    (void)br_boot_gesture_step(&s->g, s->t, true, 0u);
}

static void run_to_end(gs_t *s, uint8_t mask)
{
    while (gs_feed(s, 1000, true, mask) == BR_BOOT_ACT_NONE) {
    }
}

static void test_gesture(void)
{
    gs_t s;

    /* valid gesture: exactly one SAVE, terminal afterwards */
    gs_start(&s, 1000000);
    CHECK(gs_hold(&s, M_M, 20000) == BR_BOOT_ACT_NONE); /* MIDDLE first alone */
    CHECK(gs_hold(&s, M_ME, BR_SAVE_HOLD_US + 1000) == BR_BOOT_ACT_NONE);
    CHECK(s.g.state == BR_G_WAIT_FINAL);
    CHECK(gs_hold(&s, M_E, 5000) == BR_BOOT_ACT_NONE); /* staggered release */
    CHECK(gs_hold(&s, 0u, 50000) == BR_BOOT_ACT_NONE); /* released 0..49 ms */
    CHECK(gs_feed(&s, 1000, true, 0u) == BR_BOOT_ACT_SAVE); /* at 50 ms */
    CHECK(s.g.fire_count == 1u && s.g.state == BR_G_FIRED && br_boot_gesture_released(&s.g));
    CHECK(gs_feed(&s, 1000, true, M_ME) == BR_BOOT_ACT_DONE); /* once only, no change */
    CHECK(s.g.fire_count == 1u && s.saves == 1u && br_boot_gesture_released(&s.g));

    /* hold one tick short of 3 s then release: no save, window ends DONE */
    gs_start(&s, 0);
    CHECK(gs_hold(&s, M_ME, BR_SAVE_HOLD_US - 1000) == BR_BOOT_ACT_NONE);
    CHECK(s.g.state == BR_G_HOLDING);
    CHECK(gs_feed(&s, 1000, true, 0u) == BR_BOOT_ACT_NONE && s.g.cancels == 1u);
    run_to_end(&s, 0u);
    CHECK(s.saves == 0u && s.g.state == BR_G_EXPIRED && br_boot_gesture_released(&s.g));

    /* release bounce restarts the 50 ms release timing */
    gs_start(&s, 0);
    (void)gs_hold(&s, M_ME, BR_SAVE_HOLD_US + 1000);
    CHECK(s.g.state == BR_G_WAIT_FINAL);
    CHECK(gs_hold(&s, 0u, 30000) == BR_BOOT_ACT_NONE);
    CHECK(gs_feed(&s, 1000, true, M_M) == BR_BOOT_ACT_NONE && s.g.state == BR_G_WAIT_FINAL);
    CHECK(gs_hold(&s, 0u, 50000) == BR_BOOT_ACT_NONE);
    CHECK(gs_feed(&s, 1000, true, 0u) == BR_BOOT_ACT_SAVE);

    /* LEFT or RIGHT during hold, final wait or release cancels */
    {
        uint8_t bad[2] = {M_ME | M_L, M_ME | M_R};
        int k;
        for (k = 0; k < 2; k++) {
            gs_start(&s, 0);
            (void)gs_hold(&s, M_ME, 1000000);
            CHECK(gs_feed(&s, 1000, true, bad[k]) == BR_BOOT_ACT_NONE && s.g.cancels == 1u);
            CHECK(s.g.state == BR_G_WAIT_RELEASE);
            run_to_end(&s, 0u);
            CHECK(s.saves == 0u);
        }
        gs_start(&s, 0);
        (void)gs_hold(&s, M_ME, BR_SAVE_HOLD_US + 1000);
        CHECK(s.g.state == BR_G_WAIT_FINAL);
        CHECK(gs_feed(&s, 1000, true, M_E | M_R) == BR_BOOT_ACT_NONE && s.g.cancels == 1u);
        gs_start(&s, 0);
        (void)gs_hold(&s, M_ME, BR_SAVE_HOLD_US + 1000);
        (void)gs_hold(&s, 0u, 10000);
        CHECK(s.g.state == BR_G_RELEASING);
        CHECK(gs_feed(&s, 1000, true, M_L) == BR_BOOT_ACT_NONE && s.g.cancels == 1u);
        run_to_end(&s, 0u);
        CHECK(s.saves == 0u);
        /* pairing chord is not a save gesture */
        gs_start(&s, 0);
        CHECK(gs_hold(&s, M_L | M_R | M_E, 4000000) == BR_BOOT_ACT_NONE);
        run_to_end(&s, 0u);
        CHECK(s.saves == 0u);
    }

    /* held at boot: never arms while held, even for > 3 s; held at expiry */
    memset(&s, 0, sizeof s);
    br_boot_gesture_init(&s.g);
    CHECK(gs_feed(&s, 0, true, M_ME) == BR_BOOT_ACT_NONE);
    CHECK(gs_hold(&s, M_ME, 4000000) == BR_BOOT_ACT_NONE && s.g.state == BR_G_WAIT_RELEASE);
    CHECK(gs_hold(&s, 0u, 200000) == BR_BOOT_ACT_NONE && s.g.state == BR_G_IDLE);
    run_to_end(&s, M_E); /* ENABLE held at expiry */
    CHECK(s.saves == 0u && !br_boot_gesture_released(&s.g));
    CHECK(br_boot_decide(br_boot_gesture_released(&s.g), false, BR_STORE_INVALID_ARGUMENT,
                         BR_STORE_OK) == BR_BOOT_HELD_AT_END);

    /* invalid sample / backward time / gap > 20 ms cancel; fresh release needed */
    {
        int k;
        for (k = 0; k < 3; k++) {
            gs_start(&s, 1000000);
            (void)gs_hold(&s, M_ME, 2000000);
            if (k == 0) CHECK(gs_feed(&s, 1000, false, M_ME) == BR_BOOT_ACT_NONE);
            if (k == 1) CHECK(gs_feed(&s, -1, true, M_ME) == BR_BOOT_ACT_NONE);
            if (k == 2) CHECK(gs_feed(&s, BR_BOOT_MAX_GAP_US + 1, true, M_ME) == BR_BOOT_ACT_NONE);
            CHECK(s.g.cancels == 1u && s.g.state == BR_G_WAIT_RELEASE);
            CHECK(!br_boot_gesture_released(&s.g));
            /* still held: no re-arm, no save */
            CHECK(gs_hold(&s, M_ME, 3100000) == BR_BOOT_ACT_NONE);
            CHECK(s.g.state == BR_G_WAIT_RELEASE && s.saves == 0u);
        }
        CHECK(s.g.backward == 0u && s.g.gaps == 1u);
        /* exactly 20 ms is not a gap */
        gs_start(&s, 0);
        CHECK(gs_feed(&s, BR_BOOT_MAX_GAP_US, true, 0u) == BR_BOOT_ACT_NONE && s.g.gaps == 0u);
        /* invalid sample at window end => not released */
        gs_start(&s, 0);
        (void)gs_hold(&s, 0u, BR_BOOT_WINDOW_US - 2000);
        CHECK(gs_feed(&s, 1000, true, 0u) == BR_BOOT_ACT_NONE);
        CHECK(gs_feed(&s, 1000, false, 0u) == BR_BOOT_ACT_DONE && !br_boot_gesture_released(&s.g));
        /* clock before window start ends the window, fail closed */
        gs_start(&s, 5000);
        CHECK(gs_feed(&s, -2000, true, 0u) == BR_BOOT_ACT_DONE);
        CHECK(!br_boot_gesture_released(&s.g) && s.g.backward == 1u);
    }

    /* expiry: gesture completing exactly at window end writes nothing */
    gs_start(&s, 0);
    (void)gs_hold(&s, 0u, BR_BOOT_WINDOW_US - BR_SAVE_HOLD_US - BR_SAVE_RELEASE_US - 2000);
    CHECK(gs_hold(&s, M_ME, BR_SAVE_HOLD_US + 1000) == BR_BOOT_ACT_NONE);
    CHECK(gs_hold(&s, 0u, BR_SAVE_RELEASE_US + 1000) == BR_BOOT_ACT_DONE); /* 50 ms == 8 s */
    CHECK(s.saves == 0u && s.g.state == BR_G_EXPIRED);
    gs_start(&s, 0);
    (void)gs_hold(&s, 0u, BR_BOOT_WINDOW_US - BR_SAVE_HOLD_US - BR_SAVE_RELEASE_US - 3000);
    (void)gs_hold(&s, M_ME, BR_SAVE_HOLD_US + 1000);
    CHECK(gs_hold(&s, 0u, BR_SAVE_RELEASE_US + 1000) == BR_BOOT_ACT_SAVE); /* just inside */
    /* idle window: DONE at exactly 8 s, terminal afterwards */
    gs_start(&s, 100);
    CHECK(gs_hold(&s, 0u, BR_BOOT_WINDOW_US - 1000) == BR_BOOT_ACT_NONE);
    CHECK(gs_feed(&s, 1000, true, 0u) == BR_BOOT_ACT_DONE);
    CHECK(gs_feed(&s, 1000, true, M_ME) == BR_BOOT_ACT_DONE && br_boot_gesture_released(&s.g));
    CHECK(br_boot_gesture_step(NULL, 0, true, 0u) == BR_BOOT_ACT_DONE);
    CHECK(!br_boot_gesture_released(NULL));
    {
        br_boot_gesture_t fresh;
        memset(&fresh, 0xA5, sizeof fresh);
        br_boot_gesture_init(&fresh);
        CHECK(!br_boot_gesture_released(&fresh) && fresh.fire_count == 0u);
    }
}

/* ---------------------------- NVS fault stub --------------------------- */
typedef struct {
    bool ns_exists, key_exists;
    uint8_t blob[128];
    size_t blob_len;
    int open_ro_rc, open_rw_rc, get_rc, set_rc, commit_rc;
    int readback_get_rc;   /* applied to gets after a successful commit */
    bool set_corrupts;     /* stores a flipped byte (read-back mismatch) */
    bool committed;
    unsigned opens, closes, gets, sets, commits, rw_opens;
} stub_t;

static int st_open(void *ctx, bool rw, uint32_t *h)
{
    stub_t *s = (stub_t *)ctx;
    int rc = rw ? s->open_rw_rc : s->open_ro_rc;
    *h = 0u;
    if (rc != 0) return rc;
    if (!rw && !s->ns_exists) return BR_SDK_ERR_NOT_FOUND;
    if (rw) {
        s->ns_exists = true;
        s->rw_opens++;
    }
    s->opens++;
    *h = 77u;
    return 0;
}

static int st_get(void *ctx, uint32_t h, void *out, size_t *len)
{
    stub_t *s = (stub_t *)ctx;
    s->gets++;
    if (h != 77u) return 0x1107; /* invalid handle */
    if (s->committed && s->readback_get_rc != 0) return s->readback_get_rc;
    if (s->get_rc != 0) return s->get_rc;
    if (!s->key_exists) return BR_SDK_ERR_NOT_FOUND;
    if (*len < s->blob_len) return BR_SDK_ERR_INVALID_LEN;
    memcpy(out, s->blob, s->blob_len);
    *len = s->blob_len;
    return 0;
}

static int st_set(void *ctx, uint32_t h, const void *v, size_t len)
{
    stub_t *s = (stub_t *)ctx;
    s->sets++;
    if (h != 77u || len > sizeof s->blob) return 0x1107;
    if (s->set_rc != 0) return s->set_rc;
    memcpy(s->blob, v, len);
    s->blob_len = len;
    s->key_exists = true;
    if (s->set_corrupts) s->blob[20] ^= 0x01u;
    return 0;
}

static int st_commit(void *ctx, uint32_t h)
{
    stub_t *s = (stub_t *)ctx;
    s->commits++;
    if (h != 77u) return 0x1107;
    if (s->commit_rc != 0) return s->commit_rc;
    s->committed = true;
    return 0;
}

static void st_close(void *ctx, uint32_t h)
{
    stub_t *s = (stub_t *)ctx;
    if (h == 77u) s->closes++;
}

static br_store_ops_t ops_for(stub_t *s)
{
    br_store_ops_t o;
    o.open = st_open;
    o.get_blob = st_get;
    o.set_blob = st_set;
    o.commit = st_commit;
    o.close = st_close;
    o.ctx = s;
    return o;
}

static void stub_with_blob(stub_t *s, const uint8_t *b, size_t n)
{
    memset(s, 0, sizeof *s);
    s->ns_exists = true;
    s->key_exists = true;
    memcpy(s->blob, b, n);
    s->blob_len = n;
}

static br_store_status_t load(stub_t *s, br_runtime_config_t *out, br_store_detail_t *d)
{
    br_store_ops_t o = ops_for(s);
    memset(out, 0xA5, sizeof *out);
    memset(d, 0xA5, sizeof *d);
    return br_store_load(&o, out, d);
}

static void expect_load_fail(stub_t *s, br_store_status_t want, br_store_stage_t stage, int rc)
{
    br_runtime_config_t out;
    br_store_detail_t d;
    CHECK(load(s, &out, &d) == want);
    CHECK(d.stage == stage && d.sdk_rc == rc);
    CHECK(all_zero(&out, sizeof out));
    CHECK(s->opens == s->closes && s->sets == 0u && s->commits == 0u && s->rw_opens == 0u);
    CHECK(br_boot_decide(true, false, BR_STORE_INVALID_ARGUMENT, want) ==
          (want == BR_STORE_READ_ERROR ? BR_BOOT_STORAGE_ERROR : BR_BOOT_CALIBRATION_REQUIRED));
}

static void test_store(void)
{
    br_runtime_config_t c = measured(), out;
    br_store_detail_t d;
    uint8_t env[BR_ENV_SIZE], big[BR_ENV_SIZE + 10u];
    stub_t s;
    br_store_ops_t o;

    encode_ok(&c, env);

    /* load OK */
    stub_with_blob(&s, env, BR_ENV_SIZE);
    CHECK(load(&s, &out, &d) == BR_STORE_OK && cfg_equal(&c, &out));
    CHECK(d.stage == BR_STAGE_NONE && d.sdk_rc == 0 && d.stored_length == BR_ENV_SIZE);
    CHECK(d.env == BR_ENV_OK && d.inner == CONTROLLER_SETTINGS_OK && s.opens == s.closes);
    CHECK(br_boot_decide(true, false, BR_STORE_INVALID_ARGUMENT, BR_STORE_OK) == BR_BOOT_RUN);

    /* absent namespace / absent key / type / length / read / open errors */
    memset(&s, 0, sizeof s);
    expect_load_fail(&s, BR_STORE_ABSENT, BR_STAGE_OPEN, BR_SDK_ERR_NOT_FOUND);
    memset(&s, 0, sizeof s);
    s.ns_exists = true;
    expect_load_fail(&s, BR_STORE_ABSENT, BR_STAGE_GET, BR_SDK_ERR_NOT_FOUND);
    stub_with_blob(&s, env, BR_ENV_SIZE);
    s.get_rc = BR_SDK_ERR_TYPE_MISMATCH;
    expect_load_fail(&s, BR_STORE_CORRUPT, BR_STAGE_GET, BR_SDK_ERR_TYPE_MISMATCH);
    memset(big, 0, sizeof big);
    memcpy(big, env, BR_ENV_SIZE);
    stub_with_blob(&s, big, sizeof big); /* longer than buffer */
    expect_load_fail(&s, BR_STORE_CORRUPT, BR_STAGE_GET, BR_SDK_ERR_INVALID_LEN);
    stub_with_blob(&s, big, BR_ENV_SIZE + 1u); /* one trailing byte */
    expect_load_fail(&s, BR_STORE_CORRUPT, BR_STAGE_LENGTH, 0);
    stub_with_blob(&s, env, BR_ENV_SIZE - 1u);
    expect_load_fail(&s, BR_STORE_CORRUPT, BR_STAGE_LENGTH, 0);
    stub_with_blob(&s, env, 0u);
    expect_load_fail(&s, BR_STORE_CORRUPT, BR_STAGE_LENGTH, 0);
    stub_with_blob(&s, env, BR_ENV_SIZE);
    s.get_rc = -1; /* ESP_FAIL */
    expect_load_fail(&s, BR_STORE_READ_ERROR, BR_STAGE_GET, -1);
    stub_with_blob(&s, env, BR_ENV_SIZE);
    s.open_ro_rc = 0x1101; /* NOT_INITIALIZED */
    expect_load_fail(&s, BR_STORE_READ_ERROR, BR_STAGE_OPEN, 0x1101);
    stub_with_blob(&s, env, BR_ENV_SIZE);
    s.blob[30] ^= 0x01u; /* CRC */
    expect_load_fail(&s, BR_STORE_CORRUPT, BR_STAGE_DECODE, 0);
    stub_with_blob(&s, env, BR_ENV_SIZE);
    s.blob[0] = 'C'; /* a different record type is not interpreted */
    {
        br_store_detail_t dd;
        CHECK(load(&s, &out, &dd) == BR_STORE_CORRUPT && dd.env == BR_ENV_BAD_MAGIC);
    }
    /* legacy 60-byte codec frame under the new key: not migrated */
    stub_with_blob(&s, env + 8, CONTROLLER_SETTINGS_ENCODED_SIZE);
    expect_load_fail(&s, BR_STORE_CORRUPT, BR_STAGE_LENGTH, 0);

    /* argument errors, detail fully written */
    o = ops_for(&s);
    o.commit = NULL;
    memset(&d, 0xA5, sizeof d);
    memset(&out, 0xA5, sizeof out);
    CHECK(br_store_load(&o, &out, &d) == BR_STORE_INVALID_ARGUMENT);
    CHECK(all_zero(&d, sizeof d) && all_zero(&out, sizeof out));
    CHECK(br_store_load(NULL, &out, &d) == BR_STORE_INVALID_ARGUMENT);
    CHECK(br_store_save(NULL, &c, &out, &d) == BR_STORE_INVALID_ARGUMENT);

    /* save OK: written, committed, read back byte-equal */
    memset(&s, 0, sizeof s);
    o = ops_for(&s);
    memset(&out, 0xA5, sizeof out);
    memset(&d, 0xA5, sizeof d);
    CHECK(br_store_save(&o, &c, &out, &d) == BR_STORE_OK);
    CHECK(cfg_equal(&c, &out) && d.stage == BR_STAGE_NONE && d.sdk_rc == 0);
    CHECK(s.sets == 1u && s.commits == 1u && s.opens == s.closes && s.opens == 2u);
    CHECK(s.blob_len == BR_ENV_SIZE && memcmp(s.blob, env, BR_ENV_SIZE) == 0);
    CHECK(br_boot_decide(true, true, BR_STORE_OK, BR_STORE_INVALID_ARGUMENT) == BR_BOOT_RUN);
    /* power cycle: a later read-only load returns the same configuration */
    CHECK(load(&s, &out, &d) == BR_STORE_OK && cfg_equal(&c, &out) && s.sets == 1u);

    /* save failures */
    {
        struct {
            int open_rw, set, commit, readback;
            bool corrupt;
            br_store_status_t want;
            br_store_stage_t stage;
            unsigned sets, commits;
        } cases[] = {
            {0x1104, 0, 0, 0, false, BR_STORE_OPEN_FAILED, BR_STAGE_OPEN, 0u, 0u},
            {0, 0x1105, 0, 0, false, BR_STORE_INDETERMINATE, BR_STAGE_SET, 1u, 0u},
            {0, 0, -1, 0, false, BR_STORE_INDETERMINATE, BR_STAGE_COMMIT, 1u, 1u},
            {0, 0, 0, -1, false, BR_STORE_INDETERMINATE, BR_STAGE_READBACK, 1u, 1u},
            {0, 0, 0, BR_SDK_ERR_NOT_FOUND, false, BR_STORE_INDETERMINATE, BR_STAGE_READBACK,
             1u, 1u},
            {0, 0, 0, 0, true, BR_STORE_INDETERMINATE, BR_STAGE_COMPARE, 1u, 1u},
        };
        size_t k;
        for (k = 0u; k < sizeof cases / sizeof cases[0]; k++) {
            memset(&s, 0, sizeof s);
            s.open_rw_rc = cases[k].open_rw;
            s.set_rc = cases[k].set;
            s.commit_rc = cases[k].commit;
            s.readback_get_rc = cases[k].readback;
            s.set_corrupts = cases[k].corrupt;
            o = ops_for(&s);
            memset(&out, 0xA5, sizeof out);
            memset(&d, 0xA5, sizeof d);
            CHECK(br_store_save(&o, &c, &out, &d) == cases[k].want);
            CHECK(d.stage == cases[k].stage && all_zero(&out, sizeof out));
            CHECK(s.sets == cases[k].sets && s.commits == cases[k].commits);
            CHECK(s.opens == s.closes);
            CHECK(br_boot_decide(true, true, cases[k].want, BR_STORE_OK) == BR_BOOT_SAVE_FAILED);
        }
    }
    /* invalid measured profile never reaches storage */
    {
        br_runtime_config_t u = measured();
        u.profile.axes.x.minimum = u.profile.axes.x.maximum; /* invalid axis */
        memset(&s, 0, sizeof s);
        o = ops_for(&s);
        CHECK(br_store_save(&o, &u, &out, &d) == BR_STORE_REJECTED);
        CHECK(d.stage == BR_STAGE_ENCODE && s.opens == 0u && s.sets == 0u);
        CHECK(br_boot_decide(true, true, BR_STORE_REJECTED, BR_STORE_OK) == BR_BOOT_SAVE_REJECTED);
    }
    /* decide priorities */
    CHECK(br_boot_decide(false, true, BR_STORE_INDETERMINATE, BR_STORE_OK) ==
          BR_BOOT_SAVE_FAILED);
    CHECK(br_boot_decide(false, false, BR_STORE_OK, BR_STORE_OK) == BR_BOOT_HELD_AT_END);
    CHECK(br_boot_decide(false, false, BR_STORE_OK, BR_STORE_ABSENT) == BR_BOOT_HELD_AT_END);
    CHECK(br_boot_decide(true, false, BR_STORE_OK, BR_STORE_INVALID_ARGUMENT) ==
          BR_BOOT_STORAGE_ERROR);
    CHECK(strcmp(BR_STORE_NAMESPACE, "ctrl_cfg") != 0 && strcmp(BR_STORE_KEY, "settings_v1") != 0);
    CHECK(strlen(BR_STORE_NAMESPACE) <= 15u && strlen(BR_STORE_KEY) <= 15u);
}

/* --------------------------- source checks ---------------------------- */
static char *slurp(const char *path)
{
    FILE *fp = fopen(path, "rb");
    char *buf;
    long n;
    if (fp == NULL) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0 || (n = ftell(fp)) < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        (void)fclose(fp);
        return NULL;
    }
    buf = (char *)malloc((size_t)n + 1u);
    if (buf != NULL) {
        size_t got = fread(buf, 1u, (size_t)n, fp);
        buf[got] = '\0';
    }
    (void)fclose(fp);
    return buf;
}

static int count(const char *hay, const char *needle)
{
    int c = 0;
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        c++;
        p += strlen(needle);
    }
    return c;
}

/* Static text checks only (not a compile or hardware result). */
static void test_sources(void)
{
    char *m = slurp(BR_APP_DIR "/main/ble_runtime_main.c");
    char *n = slurp(BR_APP_DIR "/main/br_settings_nvs.c");
    CHECK(m != NULL && n != NULL);
    if (m != NULL) {
        const char *boot = strstr(m, "boot = boot_phase(&gpio_configured);");
        const char *start = strstr(m, "if (!runtime_start())");
        CHECK(boot != NULL && start != NULL && boot < start);
        CHECK(count(m, "nvs_flash_init()") == 1 && count(m, "erase(") == 0);
        CHECK(count(m, "s_runtime = ") == 1);
        CHECK(count(m, "ctrl_gpio_input_configure(") == 1);
        CHECK(count(m, "ctrl_gpio_input_deconfigure(") == 1);
        CHECK(count(m, "BR_BLE_INITIALIZED_BIT") == 4); /* define, wait (2), set */
        CHECK(count(m, "s_motion_profile") == 0 && count(m, "s_pipeline_config") == 0);
        CHECK(count(m, "br_store_save(") == 1 && count(m, "br_store_load(") == 1);
    }
    if (n != NULL) {
        CHECK(count(n, "erase") == 0 && count(n, "ctrl_cfg") == 0);
        CHECK(count(n, "nvs_set_blob(") == 1 && count(n, "nvs_commit(") == 1);
    }
    free(m);
    free(n);
}

int main(void)
{
    test_envelope();
    test_gesture();
    test_store();
    test_sources();
    printf("controller_settings_runtime native: %d passed, %d failed (synthetic inputs)\n",
           g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
