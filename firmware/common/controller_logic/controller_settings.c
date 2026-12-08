#include "controller_settings.h"
#include <string.h>

/* Wire layout v1 (DESIGN CHOICE, README "Settings"); all multi-byte fields
 * little endian. Offsets are absolute frame offsets. */
#define OFF_MAGIC     0u
#define OFF_VERSION   4u
#define OFF_LENGTH    6u
#define OFF_PAYLOAD   8u
#define OFF_CHECKSUM  (OFF_PAYLOAD + CONTROLLER_SETTINGS_PAYLOAD_SIZE)

static const uint8_t magic[4] = {0x43u, 0x53u, 0x45u, 0x54u}; /* "CSET" */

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

static void put_i16(uint8_t *p, int16_t v)
{
    put_u16(p, (uint16_t)v); /* two's-complement bits; conversion is modular */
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

static int16_t get_i16(const uint8_t *p)
{
    uint16_t u = get_u16(p);
    /* Explicit, implementation-independent two's-complement interpretation. */
    return u <= 32767 ? (int16_t)u : (int16_t)((int32_t)u - 65536);
}

uint32_t controller_settings_crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    int bit;
    if (data == NULL) return 0u; /* CRC of empty input; NULL+length is a
                                    contract violation, treated as empty */
    for (i = 0; i < length; ++i) {
        crc ^= (uint32_t)data[i];
        for (bit = 0; bit < 8; ++bit)
            crc = (crc & 1u) != 0u ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
    return crc ^ 0xFFFFFFFFu;
}

/* Each module validates its own configuration: a disabled update returns
 * INVALID_ARGUMENT exactly when the configuration (or fresh state) is
 * invalid, and DISABLED otherwise. This reuses the authoritative rules. */
static bool axes_valid(const controller_axes_config *config)
{
    controller_axes_state state;
    controller_axes_output output;
    controller_axes_reset(&state);
    return controller_axes_update(config, &state, 0, 0, 0u, true, false, &output) ==
           CONTROLLER_AXES_DISABLED;
}

static bool motion_valid(const controller_motion_config *config)
{
    controller_motion_state state;
    controller_axes_output axes;
    controller_motion_output output;
    controller_motion_reset(&state);
    axes.x = 0;
    axes.y = 0;
    return controller_motion_update(config, &state, &axes, CONTROLLER_AXES_OK, 0u, false,
                                    true, &output) == CONTROLLER_MOTION_DISABLED;
}

static bool button_valid(const controller_button_config *config)
{
    controller_button_state state;
    controller_button_output output;
    controller_button_reset(&state);
    return controller_button_update(config, &state, false, true, false, 0u, &output) ==
           CONTROLLER_BUTTON_DISABLED;
}

bool controller_settings_valid(const controller_settings *settings)
{
    if (settings == NULL) return false;
    return axes_valid(&settings->axes) && motion_valid(&settings->motion) &&
           button_valid(&settings->button) && controller_encoder_config_valid(&settings->encoder);
}

static void put_axis(uint8_t *p, const controller_axis_config *axis)
{
    put_i16(p + 0, axis->minimum);
    put_i16(p + 2, axis->centre);
    put_i16(p + 4, axis->maximum);
    put_u16(p + 6, axis->exit_deadzone);
    put_u16(p + 8, axis->enter_deadzone);
}

static void get_axis(const uint8_t *p, controller_axis_config *axis)
{
    axis->minimum = get_i16(p + 0);
    axis->centre = get_i16(p + 2);
    axis->maximum = get_i16(p + 4);
    axis->exit_deadzone = get_u16(p + 6);
    axis->enter_deadzone = get_u16(p + 8);
}

controller_settings_status controller_settings_encode(
    const controller_settings *settings, uint8_t *buffer, size_t capacity, size_t *written)
{
    uint8_t *p;
    if (written != NULL) *written = 0u;
    if (buffer != NULL)
        memset(buffer, 0, capacity < CONTROLLER_SETTINGS_ENCODED_SIZE ?
                              capacity : CONTROLLER_SETTINGS_ENCODED_SIZE);
    if (settings == NULL || buffer == NULL || written == NULL)
        return CONTROLLER_SETTINGS_INVALID_ARGUMENT;
    if (capacity < CONTROLLER_SETTINGS_ENCODED_SIZE) return CONTROLLER_SETTINGS_BUFFER_TOO_SMALL;
    if (!controller_settings_valid(settings)) return CONTROLLER_SETTINGS_INVALID_SETTINGS;

    memcpy(buffer + OFF_MAGIC, magic, sizeof magic);
    put_u16(buffer + OFF_VERSION, (uint16_t)CONTROLLER_SETTINGS_VERSION);
    put_u16(buffer + OFF_LENGTH, (uint16_t)CONTROLLER_SETTINGS_PAYLOAD_SIZE);
    p = buffer + OFF_PAYLOAD;
    put_axis(p + 0, &settings->axes.x);
    put_axis(p + 10, &settings->axes.y);
    put_u32(p + 20, settings->axes.maximum_age_ms);
    put_u16(p + 24, settings->motion.x_max_counts_per_second);
    put_u16(p + 26, settings->motion.y_max_counts_per_second);
    put_u16(p + 28, settings->motion.max_delta_per_update);
    put_u32(p + 30, settings->motion.maximum_interval_ms);
    put_u32(p + 34, settings->button.press_ms);
    put_u32(p + 38, settings->button.release_ms);
    put_u32(p + 42, settings->button.maximum_gap_ms);
    p[46] = settings->encoder.transitions_per_step;
    p[47] = settings->encoder.invert;
    put_u32(buffer + OFF_CHECKSUM, controller_settings_crc32(buffer, OFF_CHECKSUM));
    *written = CONTROLLER_SETTINGS_ENCODED_SIZE;
    return CONTROLLER_SETTINGS_OK;
}

static controller_settings_status decode_fail(controller_settings *settings,
                                              controller_settings_status status)
{
    if (settings != NULL) memset(settings, 0, sizeof *settings);
    return status;
}

controller_settings_status controller_settings_decode(
    const uint8_t *buffer, size_t length, controller_settings *settings)
{
    controller_settings decoded;
    const uint8_t *p;
    if (buffer == NULL || settings == NULL)
        return decode_fail(settings, CONTROLLER_SETTINGS_INVALID_ARGUMENT);
    if (length < CONTROLLER_SETTINGS_HEADER_SIZE)
        return decode_fail(settings, CONTROLLER_SETTINGS_TRUNCATED);
    if (memcmp(buffer + OFF_MAGIC, magic, sizeof magic) != 0)
        return decode_fail(settings, CONTROLLER_SETTINGS_BAD_MAGIC);
    if ((uint32_t)get_u16(buffer + OFF_VERSION) != CONTROLLER_SETTINGS_VERSION)
        return decode_fail(settings, CONTROLLER_SETTINGS_UNSUPPORTED_VERSION);
    if ((uint32_t)get_u16(buffer + OFF_LENGTH) != CONTROLLER_SETTINGS_PAYLOAD_SIZE)
        return decode_fail(settings, CONTROLLER_SETTINGS_BAD_LENGTH);
    if (length < CONTROLLER_SETTINGS_ENCODED_SIZE)
        return decode_fail(settings, CONTROLLER_SETTINGS_TRUNCATED);
    if (length > CONTROLLER_SETTINGS_ENCODED_SIZE)
        return decode_fail(settings, CONTROLLER_SETTINGS_TRAILING_BYTES);
    if (get_u32(buffer + OFF_CHECKSUM) != controller_settings_crc32(buffer, OFF_CHECKSUM))
        return decode_fail(settings, CONTROLLER_SETTINGS_CHECKSUM_MISMATCH);

    memset(&decoded, 0, sizeof decoded);
    p = buffer + OFF_PAYLOAD;
    get_axis(p + 0, &decoded.axes.x);
    get_axis(p + 10, &decoded.axes.y);
    decoded.axes.maximum_age_ms = get_u32(p + 20);
    decoded.motion.x_max_counts_per_second = get_u16(p + 24);
    decoded.motion.y_max_counts_per_second = get_u16(p + 26);
    decoded.motion.max_delta_per_update = get_u16(p + 28);
    decoded.motion.maximum_interval_ms = get_u32(p + 30);
    decoded.button.press_ms = get_u32(p + 34);
    decoded.button.release_ms = get_u32(p + 38);
    decoded.button.maximum_gap_ms = get_u32(p + 42);
    decoded.encoder.transitions_per_step = p[46];
    decoded.encoder.invert = p[47];
    if (!controller_settings_valid(&decoded))
        return decode_fail(settings, CONTROLLER_SETTINGS_INVALID_SETTINGS);
    *settings = decoded;
    return CONTROLLER_SETTINGS_OK;
}
