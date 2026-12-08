#include "br_settings.h"

#include <string.h>

/* Envelope offsets (header comment in br_settings.h). */
#define ENV_OFF_MAGIC    0u
#define ENV_OFF_VERSION  4u
#define ENV_OFF_LENGTH   6u
#define ENV_OFF_SETTINGS 8u
#define ENV_OFF_FLAGS    (ENV_OFF_SETTINGS + CONTROLLER_SETTINGS_ENCODED_SIZE)
#define ENV_OFF_CRC      (ENV_OFF_FLAGS + 1u)
_Static_assert(ENV_OFF_CRC + BR_ENV_CRC_SIZE == BR_ENV_SIZE, "envelope layout");

static const uint8_t env_magic[4] = {0x42u, 0x52u, 0x50u, 0x45u}; /* "BRPE" */

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* ------------------------------ envelope ------------------------------ */

bool br_runtime_config_valid(const br_runtime_config_t *cfg)
{
    input_pipeline scratch;
    if (cfg == NULL || !cfg->profile.calibration_valid || !cfg->profile.mapping_valid) {
        return false;
    }
    if (rm_profile_check(&cfg->profile) != RM_STATUS_OK) {
        return false;
    }
    return input_pipeline_init(&scratch, &cfg->pipeline) == INPUT_PIPELINE_OK;
}

br_env_status_t br_env_encode(const br_runtime_config_t *cfg, uint8_t *buf, size_t capacity,
                              size_t *written, controller_settings_status *inner)
{
    controller_settings s;
    controller_settings_status cs;
    size_t w = 0u;
    uint8_t flags = 0u;

    if (written != NULL) *written = 0u;
    if (inner != NULL) *inner = CONTROLLER_SETTINGS_OK;
    if (buf != NULL) memset(buf, 0, capacity < BR_ENV_SIZE ? capacity : BR_ENV_SIZE);
    if (cfg == NULL || buf == NULL || written == NULL) return BR_ENV_INVALID_ARGUMENT;
    if (capacity < BR_ENV_SIZE) return BR_ENV_BUFFER_TOO_SMALL;
    if (!br_runtime_config_valid(cfg)) return BR_ENV_PROFILE_REJECTED;

    memset(&s, 0, sizeof s);
    s.axes = cfg->profile.axes;
    s.motion = cfg->profile.motion;
    s.button = cfg->pipeline.button;
    s.encoder = cfg->pipeline.encoder;
    cs = controller_settings_encode(&s, buf + ENV_OFF_SETTINGS, CONTROLLER_SETTINGS_ENCODED_SIZE,
                                    &w);
    if (inner != NULL) *inner = cs;
    if (cs != CONTROLLER_SETTINGS_OK || w != CONTROLLER_SETTINGS_ENCODED_SIZE) {
        memset(buf, 0, BR_ENV_SIZE);
        return BR_ENV_SETTINGS_REJECTED;
    }
    if (cfg->profile.swap_axes) flags = (uint8_t)(flags | BR_ENV_FLAG_SWAP);
    if (cfg->profile.invert_x) flags = (uint8_t)(flags | BR_ENV_FLAG_INVERT_X);
    if (cfg->profile.invert_y) flags = (uint8_t)(flags | BR_ENV_FLAG_INVERT_Y);

    memcpy(buf + ENV_OFF_MAGIC, env_magic, sizeof env_magic);
    put_u16(buf + ENV_OFF_VERSION, (uint16_t)BR_ENV_VERSION);
    put_u16(buf + ENV_OFF_LENGTH, (uint16_t)BR_ENV_PAYLOAD_SIZE);
    buf[ENV_OFF_FLAGS] = flags;
    put_u32(buf + ENV_OFF_CRC, controller_settings_crc32(buf, ENV_OFF_CRC));
    *written = BR_ENV_SIZE;
    return BR_ENV_OK;
}

static br_env_status_t env_fail(br_runtime_config_t *cfg, br_env_status_t st)
{
    if (cfg != NULL) memset(cfg, 0, sizeof *cfg);
    return st;
}

br_env_status_t br_env_decode(const uint8_t *buf, size_t length, br_runtime_config_t *cfg,
                              controller_settings_status *inner)
{
    controller_settings s;
    controller_settings_status cs;
    br_runtime_config_t out;
    uint8_t flags;

    if (inner != NULL) *inner = CONTROLLER_SETTINGS_OK;
    if (buf == NULL || cfg == NULL) return env_fail(cfg, BR_ENV_INVALID_ARGUMENT);
    if (length < BR_ENV_HEADER_SIZE) return env_fail(cfg, BR_ENV_TRUNCATED);
    if (memcmp(buf + ENV_OFF_MAGIC, env_magic, sizeof env_magic) != 0)
        return env_fail(cfg, BR_ENV_BAD_MAGIC);
    if ((uint32_t)get_u16(buf + ENV_OFF_VERSION) != BR_ENV_VERSION)
        return env_fail(cfg, BR_ENV_UNSUPPORTED_VERSION);
    if ((uint32_t)get_u16(buf + ENV_OFF_LENGTH) != BR_ENV_PAYLOAD_SIZE)
        return env_fail(cfg, BR_ENV_BAD_LENGTH);
    if (length < BR_ENV_SIZE) return env_fail(cfg, BR_ENV_TRUNCATED);
    if (length > BR_ENV_SIZE) return env_fail(cfg, BR_ENV_TRAILING_BYTES);
    if (get_u32(buf + ENV_OFF_CRC) != controller_settings_crc32(buf, ENV_OFF_CRC))
        return env_fail(cfg, BR_ENV_CRC_MISMATCH);
    flags = buf[ENV_OFF_FLAGS];
    if ((flags & (uint8_t)(0xFFu ^ BR_ENV_FLAGS_KNOWN)) != 0u) return env_fail(cfg, BR_ENV_BAD_FLAGS);

    cs = controller_settings_decode(buf + ENV_OFF_SETTINGS, CONTROLLER_SETTINGS_ENCODED_SIZE, &s);
    if (inner != NULL) *inner = cs;
    if (cs != CONTROLLER_SETTINGS_OK) return env_fail(cfg, BR_ENV_SETTINGS_REJECTED);

    memset(&out, 0, sizeof out);
    out.profile.calibration_valid = true;
    out.profile.mapping_valid = true;
    out.profile.axes = s.axes;
    out.profile.motion = s.motion;
    out.profile.swap_axes = (flags & BR_ENV_FLAG_SWAP) != 0u;
    out.profile.invert_x = (flags & BR_ENV_FLAG_INVERT_X) != 0u;
    out.profile.invert_y = (flags & BR_ENV_FLAG_INVERT_Y) != 0u;
    out.pipeline.button = s.button;
    out.pipeline.encoder = s.encoder;
    if (!br_runtime_config_valid(&out)) return env_fail(cfg, BR_ENV_PROFILE_REJECTED);
    *cfg = out;
    return BR_ENV_OK;
}

/* ---------------------------- boot gesture ---------------------------- */

void br_boot_gesture_init(br_boot_gesture_t *g)
{
    if (g != NULL) {
        memset(g, 0, sizeof *g);
        g->state = BR_G_WAIT_RELEASE;
    }
}

static br_boot_act_t cancel(br_boot_gesture_t *g)
{
    if (g->cancels != UINT32_MAX) g->cancels++;
    g->state = BR_G_WAIT_RELEASE;
    return BR_BOOT_ACT_NONE;
}

static void sat_inc(uint32_t *v)
{
    if (*v != UINT32_MAX) (*v)++;
}

br_boot_act_t br_boot_gesture_step(br_boot_gesture_t *g, int64_t now_us, bool valid,
                                   uint8_t active_mask)
{
    uint8_t m = (uint8_t)(active_mask & BR_BOOT_CONTROLS);
    bool time_fault = false;

    if (g == NULL || g->state == BR_G_FIRED || g->state == BR_G_EXPIRED) {
        return BR_BOOT_ACT_DONE;
    }
    sat_inc(&g->samples);
    if (!g->started) {
        g->started = true;
        g->window_start_us = now_us;
    }
    if (now_us < 0 || now_us < g->window_start_us || (g->have_last && now_us < g->last_us)) {
        sat_inc(&g->backward);
        time_fault = true;
    } else if (g->have_last && now_us - g->last_us > BR_BOOT_MAX_GAP_US) {
        sat_inc(&g->gaps);
        time_fault = true;
    }
    if (!valid) sat_inc(&g->invalid);
    g->have_last = true;
    g->last_us = now_us;
    g->last_valid = valid && !time_fault;
    g->last_mask = valid ? m : 0u;

    /* A clock before the window start can never be trusted to end it. */
    if (now_us < 0 || now_us < g->window_start_us ||
        now_us - g->window_start_us >= BR_BOOT_WINDOW_US) {
        g->state = BR_G_EXPIRED;
        return BR_BOOT_ACT_DONE;
    }
    if (!g->last_valid) return cancel(g);

    switch (g->state) {
    case BR_G_WAIT_RELEASE:
        if (m == 0u) g->state = BR_G_IDLE;
        return BR_BOOT_ACT_NONE;
    case BR_G_IDLE:
        if ((m & BR_SAVE_FORBIDDEN) != 0u) return cancel(g);
        if (m == BR_SAVE_MASK) {
            g->state = BR_G_HOLDING;
            g->hold_start_us = now_us;
        }
        return BR_BOOT_ACT_NONE;
    case BR_G_HOLDING:
        if (m != BR_SAVE_MASK) return cancel(g);
        if (now_us - g->hold_start_us >= BR_SAVE_HOLD_US) g->state = BR_G_WAIT_FINAL;
        return BR_BOOT_ACT_NONE;
    case BR_G_WAIT_FINAL:
        if ((m & BR_SAVE_FORBIDDEN) != 0u) return cancel(g);
        if (m == 0u) {
            g->state = BR_G_RELEASING;
            g->release_start_us = now_us;
        }
        return BR_BOOT_ACT_NONE;
    case BR_G_RELEASING:
        if ((m & BR_SAVE_FORBIDDEN) != 0u) return cancel(g);
        if (m != 0u) {
            g->state = BR_G_WAIT_FINAL; /* release bounce: restart timing */
            return BR_BOOT_ACT_NONE;
        }
        if (now_us - g->release_start_us >= BR_SAVE_RELEASE_US) {
            g->state = BR_G_FIRED;
            g->fire_count = 1u;
            return BR_BOOT_ACT_SAVE;
        }
        return BR_BOOT_ACT_NONE;
    default:
        g->state = BR_G_EXPIRED; /* corrupt state: fail closed */
        return BR_BOOT_ACT_DONE;
    }
}

bool br_boot_gesture_released(const br_boot_gesture_t *g)
{
    return g != NULL && g->have_last && g->last_valid && g->last_mask == 0u;
}

/* ------------------------------- store -------------------------------- */

static bool ops_complete(const br_store_ops_t *ops)
{
    return ops != NULL && ops->open != NULL && ops->get_blob != NULL && ops->set_blob != NULL &&
           ops->commit != NULL && ops->close != NULL;
}

/* Opens read-only, reads into buf (capacity *len), closes. Returns the
 * first failing SDK code (stage written) or 0. */
static int read_blob(const br_store_ops_t *ops, uint8_t *buf, size_t *len,
                     br_store_stage_t *stage)
{
    uint32_t h = 0u;
    int rc = ops->open(ops->ctx, false, &h);
    if (rc != BR_SDK_OK) {
        *stage = BR_STAGE_OPEN;
        *len = 0u;
        return rc;
    }
    rc = ops->get_blob(ops->ctx, h, buf, len);
    ops->close(ops->ctx, h);
    if (rc != BR_SDK_OK) {
        *stage = BR_STAGE_GET;
        *len = 0u;
    }
    return rc;
}

br_store_status_t br_store_load(const br_store_ops_t *ops, br_runtime_config_t *cfg,
                                br_store_detail_t *detail)
{
    uint8_t buf[BR_ENV_SIZE + 1u]; /* one spare byte exposes over-length blobs */
    size_t len = sizeof buf;
    br_store_stage_t stage = BR_STAGE_NONE;
    int rc;

    if (detail != NULL) memset(detail, 0, sizeof *detail);
    if (cfg != NULL) memset(cfg, 0, sizeof *cfg);
    if (cfg == NULL || detail == NULL || !ops_complete(ops)) return BR_STORE_INVALID_ARGUMENT;

    rc = read_blob(ops, buf, &len, &stage);
    if (rc != BR_SDK_OK) {
        detail->stage = stage;
        detail->sdk_rc = rc;
        if (rc == BR_SDK_ERR_NOT_FOUND) return BR_STORE_ABSENT;
        if (rc == BR_SDK_ERR_TYPE_MISMATCH || rc == BR_SDK_ERR_INVALID_LEN) return BR_STORE_CORRUPT;
        return BR_STORE_READ_ERROR;
    }
    detail->stored_length = len;
    if (len != BR_ENV_SIZE) {
        detail->stage = BR_STAGE_LENGTH;
        return BR_STORE_CORRUPT;
    }
    detail->env = br_env_decode(buf, len, cfg, &detail->inner);
    if (detail->env != BR_ENV_OK) {
        detail->stage = BR_STAGE_DECODE;
        return BR_STORE_CORRUPT;
    }
    return BR_STORE_OK;
}

static br_store_status_t save_fail(br_store_detail_t *d, br_store_stage_t stage, int rc,
                                   br_store_status_t st, br_runtime_config_t *readback)
{
    d->stage = stage;
    d->sdk_rc = rc;
    memset(readback, 0, sizeof *readback);
    return st;
}

br_store_status_t br_store_save(const br_store_ops_t *ops, const br_runtime_config_t *cfg,
                                br_runtime_config_t *readback, br_store_detail_t *detail)
{
    uint8_t env[BR_ENV_SIZE];
    uint8_t back[BR_ENV_SIZE + 1u];
    size_t written = 0u, len = sizeof back;
    br_store_stage_t stage = BR_STAGE_NONE;
    uint32_t h = 0u;
    int rc;

    if (detail != NULL) memset(detail, 0, sizeof *detail);
    if (readback != NULL) memset(readback, 0, sizeof *readback);
    if (cfg == NULL || readback == NULL || detail == NULL || !ops_complete(ops))
        return BR_STORE_INVALID_ARGUMENT;

    detail->env = br_env_encode(cfg, env, sizeof env, &written, &detail->inner);
    if (detail->env != BR_ENV_OK || written != BR_ENV_SIZE)
        return save_fail(detail, BR_STAGE_ENCODE, 0, BR_STORE_REJECTED, readback);

    rc = ops->open(ops->ctx, true, &h);
    if (rc != BR_SDK_OK) return save_fail(detail, BR_STAGE_OPEN, rc, BR_STORE_OPEN_FAILED, readback);
    rc = ops->set_blob(ops->ctx, h, env, sizeof env);
    if (rc != BR_SDK_OK) {
        ops->close(ops->ctx, h);
        return save_fail(detail, BR_STAGE_SET, rc, BR_STORE_INDETERMINATE, readback);
    }
    rc = ops->commit(ops->ctx, h);
    ops->close(ops->ctx, h);
    if (rc != BR_SDK_OK)
        return save_fail(detail, BR_STAGE_COMMIT, rc, BR_STORE_INDETERMINATE, readback);

    /* Read-back: byte-equal and decodable, else the stored state is unknown. */
    rc = read_blob(ops, back, &len, &stage);
    if (rc != BR_SDK_OK)
        return save_fail(detail, BR_STAGE_READBACK, rc, BR_STORE_INDETERMINATE, readback);
    detail->stored_length = len;
    if (len != BR_ENV_SIZE || memcmp(back, env, BR_ENV_SIZE) != 0)
        return save_fail(detail, BR_STAGE_COMPARE, 0, BR_STORE_INDETERMINATE, readback);
    detail->env = br_env_decode(back, len, readback, &detail->inner);
    if (detail->env != BR_ENV_OK)
        return save_fail(detail, BR_STAGE_COMPARE, 0, BR_STORE_INDETERMINATE, readback);
    return BR_STORE_OK;
}

/* ---------------------------- boot decision --------------------------- */

br_boot_outcome_t br_boot_decide(bool released_at_end, bool save_attempted,
                                 br_store_status_t save_status, br_store_status_t load_status)
{
    if (save_attempted) {
        if (save_status == BR_STORE_REJECTED) return BR_BOOT_SAVE_REJECTED;
        if (save_status != BR_STORE_OK) return BR_BOOT_SAVE_FAILED;
    }
    if (!released_at_end) return BR_BOOT_HELD_AT_END;
    if (save_attempted) return BR_BOOT_RUN;
    if (load_status == BR_STORE_OK) return BR_BOOT_RUN;
    if (load_status == BR_STORE_ABSENT || load_status == BR_STORE_CORRUPT)
        return BR_BOOT_CALIBRATION_REQUIRED;
    return BR_BOOT_STORAGE_ERROR;
}

const char *br_boot_outcome_name(br_boot_outcome_t o)
{
    switch (o) {
    case BR_BOOT_RUN: return "RUN";
    case BR_BOOT_CALIBRATION_REQUIRED: return "CALIBRATION_REQUIRED";
    case BR_BOOT_STORAGE_ERROR: return "STORAGE_ERROR";
    case BR_BOOT_SAVE_REJECTED: return "SAVE_REJECTED";
    case BR_BOOT_SAVE_FAILED: return "SAVE_FAILED_INDETERMINATE";
    case BR_BOOT_HELD_AT_END: return "HELD_AT_WINDOW_END";
    case BR_BOOT_NVS_INIT_FAILED: return "NVS_INIT_FAILED";
    case BR_BOOT_GPIO_FAILED: return "GPIO_FAILED";
    case BR_BOOT_CLOCK_FAULT: return "CLOCK_FAULT";
    default: return "UNKNOWN";
    }
}

const char *br_store_status_name(br_store_status_t s)
{
    switch (s) {
    case BR_STORE_OK: return "OK";
    case BR_STORE_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
    case BR_STORE_ABSENT: return "ABSENT";
    case BR_STORE_CORRUPT: return "CORRUPT";
    case BR_STORE_READ_ERROR: return "READ_ERROR";
    case BR_STORE_REJECTED: return "REJECTED";
    case BR_STORE_OPEN_FAILED: return "OPEN_FAILED";
    case BR_STORE_INDETERMINATE: return "INDETERMINATE";
    default: return "UNKNOWN";
    }
}
