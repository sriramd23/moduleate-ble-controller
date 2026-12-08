#include "controller_settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
#define FRAME CONTROLLER_SETTINGS_ENCODED_SIZE

/* Synthetic settings only: not joystick calibration, measured speed, debounce
 * timing or encoder detent mapping. Values were chosen to exercise negative
 * int16, multi-byte fields and byte order. */
static controller_settings golden_settings(void)
{
    controller_settings s;
    memset(&s, 0, sizeof s);
    s.axes.x.minimum = -1000; s.axes.x.centre = 0; s.axes.x.maximum = 1000;
    s.axes.x.exit_deadzone = 500; s.axes.x.enter_deadzone = 800;
    s.axes.y.minimum = 100; s.axes.y.centre = 2048; s.axes.y.maximum = 4000;
    s.axes.y.exit_deadzone = 300; s.axes.y.enter_deadzone = 600;
    s.axes.maximum_age_ms = 250u;
    s.motion.x_max_counts_per_second = 1200u; s.motion.y_max_counts_per_second = 900u;
    s.motion.max_delta_per_update = 40u; s.motion.maximum_interval_ms = 70000u;
    s.button.press_ms = 7u; s.button.release_ms = 9u; s.button.maximum_gap_ms = 0x01020304u;
    s.encoder.transitions_per_step = 4u; s.encoder.invert = 1u;
    return s;
}

/* Hand-written expected bytes 0..55 (header + payload) for golden_settings. */
static const uint8_t golden_prefix[56] = {
    0x43, 0x53, 0x45, 0x54, 0x01, 0x00, 0x30, 0x00,             /* "CSET" v1 len48 */
    0x18, 0xFC, 0x00, 0x00, 0xE8, 0x03, 0xF4, 0x01, 0x20, 0x03, /* x axis          */
    0x64, 0x00, 0x00, 0x08, 0xA0, 0x0F, 0x2C, 0x01, 0x58, 0x02, /* y axis          */
    0xFA, 0x00, 0x00, 0x00,                                     /* max age 250     */
    0xB0, 0x04, 0x84, 0x03, 0x28, 0x00, 0x70, 0x11, 0x01, 0x00, /* motion          */
    0x07, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00,             /* press, release  */
    0x04, 0x03, 0x02, 0x01,                                     /* gap             */
    0x04, 0x01};                                                /* encoder         */

/* Independent table-driven CRC-32 reference (the core is bitwise). */
static uint32_t ref_table[256];
static void ref_init(void)
{
    uint32_t n, c;
    int k;
    for (n = 0; n < 256u; ++n) {
        c = n;
        for (k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        ref_table[n] = c;
    }
}
static uint32_t ref_crc(const uint8_t *d, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    for (i = 0; i < n; ++i) c = ref_table[(c ^ d[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void reseal(uint8_t *frame) /* recompute trailer with the reference */
{
    uint32_t c = ref_crc(frame, 56u);
    frame[56] = (uint8_t)(c & 0xFFu); frame[57] = (uint8_t)((c >> 8) & 0xFFu);
    frame[58] = (uint8_t)((c >> 16) & 0xFFu); frame[59] = (uint8_t)((c >> 24) & 0xFFu);
}

static int is_zero(const controller_settings *s)
{
    controller_settings z;
    memset(&z, 0, sizeof z);
    return memcmp(&z, s, sizeof z) == 0;
}

static int same(const controller_settings *a, const controller_settings *b)
{
    return a->axes.x.minimum == b->axes.x.minimum && a->axes.x.centre == b->axes.x.centre &&
           a->axes.x.maximum == b->axes.x.maximum &&
           a->axes.x.exit_deadzone == b->axes.x.exit_deadzone &&
           a->axes.x.enter_deadzone == b->axes.x.enter_deadzone &&
           a->axes.y.minimum == b->axes.y.minimum && a->axes.y.centre == b->axes.y.centre &&
           a->axes.y.maximum == b->axes.y.maximum &&
           a->axes.y.exit_deadzone == b->axes.y.exit_deadzone &&
           a->axes.y.enter_deadzone == b->axes.y.enter_deadzone &&
           a->axes.maximum_age_ms == b->axes.maximum_age_ms &&
           a->motion.x_max_counts_per_second == b->motion.x_max_counts_per_second &&
           a->motion.y_max_counts_per_second == b->motion.y_max_counts_per_second &&
           a->motion.max_delta_per_update == b->motion.max_delta_per_update &&
           a->motion.maximum_interval_ms == b->motion.maximum_interval_ms &&
           a->button.press_ms == b->button.press_ms &&
           a->button.release_ms == b->button.release_ms &&
           a->button.maximum_gap_ms == b->button.maximum_gap_ms &&
           a->encoder.transitions_per_step == b->encoder.transitions_per_step &&
           a->encoder.invert == b->encoder.invert;
}

static void golden_frame(uint8_t *frame)
{
    controller_settings s = golden_settings();
    size_t written = 99u;
    CHECK(controller_settings_encode(&s, frame, FRAME, &written) == CONTROLLER_SETTINGS_OK);
    CHECK(written == FRAME);
}

/* Decoding must fail with `want` and zero the (poisoned) output. */
static void expect_decode_fail(const uint8_t *buf, size_t len, controller_settings_status want)
{
    controller_settings out = golden_settings();
    CHECK(controller_settings_decode(buf, len, &out) == want);
    CHECK(is_zero(&out));
    CHECK(!controller_settings_valid(&out));
}

static void crc_known_answer(void)
{
    static const uint8_t check[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(controller_settings_crc32(check, 9u) == 0xCBF43926u);
    CHECK(ref_crc(check, 9u) == 0xCBF43926u);
    CHECK(controller_settings_crc32(check, 0u) == 0u && controller_settings_crc32(NULL, 0u) == 0u);
}

static void golden_vector(void)
{
    uint8_t frame[FRAME + 4];
    controller_settings decoded, want = golden_settings();
    uint32_t c;
    memset(frame, 0xA5, sizeof frame);
    golden_frame(frame);
    CHECK(memcmp(frame, golden_prefix, sizeof golden_prefix) == 0);
    /* Golden CRC independently verified with Python zlib.crc32 over the
     * literal 56-byte prefix, 13 October 2026. */
    c = ref_crc(golden_prefix, sizeof golden_prefix);
    CHECK(c == 0x6BB68372u);
    CHECK(frame[56] == 0x72 && frame[57] == 0x83 && frame[58] == 0xB6 && frame[59] == 0x6B);
    CHECK(frame[56] == (uint8_t)(c & 0xFFu) && frame[57] == (uint8_t)((c >> 8) & 0xFFu) &&
          frame[58] == (uint8_t)((c >> 16) & 0xFFu) && frame[59] == (uint8_t)((c >> 24) & 0xFFu));
    CHECK(frame[60] == 0xA5 && frame[63] == 0xA5); /* nothing past the frame */
    CHECK(controller_settings_decode(frame, FRAME, &decoded) == CONTROLLER_SETTINGS_OK);
    CHECK(same(&decoded, &want));
    printf("golden settings CRC-32 verified: 0x%08lX\n", (unsigned long)c);
}

static void extremes_round_trip(void)
{
    controller_settings s, d;
    uint8_t frame[FRAME];
    size_t written;
    memset(&s, 0, sizeof s);
    s.axes.x.minimum = INT16_MIN; s.axes.x.centre = 0; s.axes.x.maximum = INT16_MAX;
    s.axes.x.exit_deadzone = 0; s.axes.x.enter_deadzone = 9999;
    s.axes.y.minimum = -2; s.axes.y.centre = -1; s.axes.y.maximum = 0;
    s.axes.y.exit_deadzone = 9998; s.axes.y.enter_deadzone = 9999;
    s.axes.maximum_age_ms = UINT32_MAX;
    s.motion.x_max_counts_per_second = UINT16_MAX; s.motion.y_max_counts_per_second = 1u;
    s.motion.max_delta_per_update = 32767u; s.motion.maximum_interval_ms = UINT32_MAX;
    s.button.press_ms = UINT32_MAX; s.button.release_ms = 1u; s.button.maximum_gap_ms = UINT32_MAX;
    s.encoder.transitions_per_step = 1u; s.encoder.invert = 0u;
    CHECK(controller_settings_encode(&s, frame, sizeof frame, &written) == CONTROLLER_SETTINGS_OK);
    CHECK(frame[8] == 0x00 && frame[9] == 0x80 && frame[12] == 0xFF && frame[13] == 0x7F);
    CHECK(frame[18] == 0xFE && frame[19] == 0xFF); /* -2 */
    CHECK(controller_settings_decode(frame, FRAME, &d) == CONTROLLER_SETTINGS_OK);
    CHECK(same(&s, &d));
}

static void truncation_and_trailing(void)
{
    uint8_t frame[FRAME + 1];
    size_t len;
    golden_frame(frame);
    for (len = 0; len < CONTROLLER_SETTINGS_HEADER_SIZE; ++len)
        expect_decode_fail(frame, len, CONTROLLER_SETTINGS_TRUNCATED);
    for (len = CONTROLLER_SETTINGS_HEADER_SIZE; len < FRAME; ++len)
        expect_decode_fail(frame, len, CONTROLLER_SETTINGS_TRUNCATED);
    frame[FRAME] = 0x00;
    expect_decode_fail(frame, FRAME + 1u, CONTROLLER_SETTINGS_TRAILING_BYTES);
}

static void every_bit_flip(void)
{
    uint8_t frame[FRAME];
    size_t i;
    int bit;
    for (i = 0; i < FRAME; ++i) {
        for (bit = 0; bit < 8; ++bit) {
            controller_settings_status want = i < 4u ? CONTROLLER_SETTINGS_BAD_MAGIC :
                                              i < 6u ? CONTROLLER_SETTINGS_UNSUPPORTED_VERSION :
                                              i < 8u ? CONTROLLER_SETTINGS_BAD_LENGTH :
                                                       CONTROLLER_SETTINGS_CHECKSUM_MISMATCH;
            golden_frame(frame);
            frame[i] = (uint8_t)(frame[i] ^ (1u << bit));
            expect_decode_fail(frame, FRAME, want);
        }
    }
}

static void resealed_header_errors(void)
{
    uint8_t frame[FRAME];
    golden_frame(frame); frame[4] = 0x02; reseal(frame);
    expect_decode_fail(frame, FRAME, CONTROLLER_SETTINGS_UNSUPPORTED_VERSION);
    golden_frame(frame); frame[4] = 0x00; reseal(frame);
    expect_decode_fail(frame, FRAME, CONTROLLER_SETTINGS_UNSUPPORTED_VERSION);
    golden_frame(frame); frame[5] = 0x01; reseal(frame); /* version 0x0101 */
    expect_decode_fail(frame, FRAME, CONTROLLER_SETTINGS_UNSUPPORTED_VERSION);
    golden_frame(frame); frame[6] = 0x2F; reseal(frame);
    expect_decode_fail(frame, FRAME, CONTROLLER_SETTINGS_BAD_LENGTH);
    golden_frame(frame); frame[7] = 0x01; reseal(frame);
    expect_decode_fail(frame, FRAME, CONTROLLER_SETTINGS_BAD_LENGTH);
}

/* Payload offset (frame offset) and replacement bytes for an invalid field. */
static void resealed_invalid(size_t offset, uint8_t b0, uint8_t b1, int width)
{
    uint8_t frame[FRAME];
    golden_frame(frame);
    frame[offset] = b0;
    if (width > 1) frame[offset + 1u] = b1;
    if (width > 2) { frame[offset + 2u] = 0; frame[offset + 3u] = 0; }
    reseal(frame);
    expect_decode_fail(frame, FRAME, CONTROLLER_SETTINGS_INVALID_SETTINGS);
}

static void invalid_settings(void)
{
    resealed_invalid(8u + 2u, 0x18, 0xFC, 2);  /* x centre == minimum         */
    resealed_invalid(8u + 4u, 0x00, 0x00, 2);  /* x maximum == centre         */
    resealed_invalid(8u + 6u, 0x20, 0x03, 2);  /* x exit == enter             */
    resealed_invalid(8u + 8u, 0x10, 0x27, 2);  /* x enter == 10000            */
    resealed_invalid(8u + 10u, 0x00, 0x08, 2); /* y minimum == centre         */
    resealed_invalid(8u + 20u, 0x00, 0x00, 4); /* max age 0                   */
    resealed_invalid(8u + 24u, 0x00, 0x00, 2); /* x speed 0                   */
    resealed_invalid(8u + 26u, 0x00, 0x00, 2); /* y speed 0                   */
    resealed_invalid(8u + 28u, 0x00, 0x00, 2); /* delta 0                     */
    resealed_invalid(8u + 28u, 0x00, 0x80, 2); /* delta 32768                 */
    resealed_invalid(8u + 30u, 0x00, 0x00, 4); /* interval 0                  */
    resealed_invalid(8u + 34u, 0x00, 0x00, 4); /* press 0                     */
    resealed_invalid(8u + 38u, 0x00, 0x00, 4); /* release 0                   */
    resealed_invalid(8u + 42u, 0x00, 0x00, 4); /* gap 0                       */
    resealed_invalid(8u + 46u, 0x03, 0, 1);    /* transitions per step 3      */
    resealed_invalid(8u + 46u, 0x00, 0, 1);    /* transitions per step 0      */
    resealed_invalid(8u + 47u, 0x02, 0, 1);    /* invert 2                    */
}

static void encode_errors(void)
{
    uint8_t frame[FRAME];
    controller_settings s = golden_settings(), zero;
    size_t written = 99u;
    memset(frame, 0xA5, sizeof frame);
    CHECK(controller_settings_encode(&s, frame, FRAME - 1u, &written) ==
          CONTROLLER_SETTINGS_BUFFER_TOO_SMALL);
    CHECK(written == 0u && frame[0] == 0 && frame[58] == 0 && frame[59] == 0xA5);
    s.motion.max_delta_per_update = 0u;
    memset(frame, 0xA5, sizeof frame); written = 99u;
    CHECK(controller_settings_encode(&s, frame, FRAME, &written) ==
          CONTROLLER_SETTINGS_INVALID_SETTINGS);
    CHECK(written == 0u && frame[0] == 0 && frame[59] == 0);
    s = golden_settings();
    CHECK(controller_settings_encode(NULL, frame, FRAME, &written) ==
          CONTROLLER_SETTINGS_INVALID_ARGUMENT && written == 0u);
    CHECK(controller_settings_encode(&s, NULL, FRAME, &written) ==
          CONTROLLER_SETTINGS_INVALID_ARGUMENT);
    CHECK(controller_settings_encode(&s, frame, FRAME, NULL) == CONTROLLER_SETTINGS_INVALID_ARGUMENT);
    CHECK(controller_settings_decode(NULL, FRAME, &s) == CONTROLLER_SETTINGS_INVALID_ARGUMENT);
    CHECK(is_zero(&s));
    golden_frame(frame);
    CHECK(controller_settings_decode(frame, FRAME, NULL) == CONTROLLER_SETTINGS_INVALID_ARGUMENT);
    /* The neutralized result is never a usable configuration. */
    memset(&zero, 0, sizeof zero);
    CHECK(!controller_settings_valid(&zero) && !controller_settings_valid(NULL));
    s = golden_settings();
    CHECK(controller_settings_valid(&s));
}

int main(void)
{
    ref_init();
    crc_known_answer();
    golden_vector();
    extremes_round_trip();
    truncation_and_trailing();
    every_bit_flip();
    resealed_header_errors();
    invalid_settings();
    encode_errors();
    printf("controller_settings native tests passed (synthetic; no storage or flash)\n");
    return 0;
}
