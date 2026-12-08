#include "controller_report.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
/* Byte-level vectors for the DESIGN PROPOSAL layout only. They are not a HID
 * descriptor, an SDK example match or host-compatibility evidence. */

static controller_report make(unsigned buttons, int x, int y, int wheel)
{
    controller_report r;
    r.buttons = (uint8_t)buttons;
    r.x = (int16_t)x;
    r.y = (int16_t)y;
    r.wheel = (int8_t)wheel;
    return r;
}

static void expect_bytes(controller_report r, const uint8_t want[6])
{
    uint8_t buf[CONTROLLER_REPORT_SIZE];
    controller_report back;
    memset(buf, 0xA5, sizeof buf);
    CHECK(controller_report_pack(&r, buf, sizeof buf) == CONTROLLER_REPORT_OK);
    CHECK(memcmp(buf, want, sizeof buf) == 0);
    CHECK(controller_report_unpack(want, CONTROLLER_REPORT_SIZE, &back) == CONTROLLER_REPORT_OK);
    CHECK(back.buttons == r.buttons && back.x == r.x && back.y == r.y && back.wheel == r.wheel);
}

static void golden_vectors(void)
{
    static const uint8_t neutral[6] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t small[6] = {0x05, 0x01, 0x00, 0xFF, 0xFF, 0xFF};
    static const uint8_t extreme_pos[6] = {0x07, 0xFF, 0x7F, 0x01, 0x80, 0x7F};
    static const uint8_t extreme_neg[6] = {0x02, 0x01, 0x80, 0xFF, 0x7F, 0x81};
    static const uint8_t order[6] = {0x01, 0x34, 0x12, 0xCC, 0xED, 0x01};
    static const uint8_t mixed[6] = {0x04, 0xFE, 0xFF, 0x00, 0x01, 0x81};
    expect_bytes(make(0, 0, 0, 0), neutral);
    expect_bytes(make(CONTROLLER_REPORT_BUTTON_LEFT | CONTROLLER_REPORT_BUTTON_MIDDLE, 1, -1, -1),
                 small);
    expect_bytes(make(CONTROLLER_REPORT_BUTTON_MASK, 32767, -32767, 127), extreme_pos);
    expect_bytes(make(CONTROLLER_REPORT_BUTTON_RIGHT, -32767, 32767, -127), extreme_neg);
    expect_bytes(make(CONTROLLER_REPORT_BUTTON_LEFT, 0x1234, -0x1234, 1), order);
    expect_bytes(make(CONTROLLER_REPORT_BUTTON_MIDDLE, -2, 256, -127), mixed);
}

static void expect_pack_fail(controller_report r, controller_report_status want)
{
    uint8_t buf[CONTROLLER_REPORT_SIZE];
    size_t i;
    memset(buf, 0xA5, sizeof buf);
    CHECK(controller_report_pack(&r, buf, sizeof buf) == want);
    for (i = 0; i < sizeof buf; ++i) CHECK(buf[i] == 0);
    CHECK(controller_report_validate(&r) == want);
}

static void rejections(void)
{
    controller_report ok = make(0, 0, 0, 0), out;
    uint8_t buf[CONTROLLER_REPORT_SIZE + 1];
    unsigned b;
    for (b = 0x08u; b <= 0xFFu; ++b)
        if ((b & 0xF8u) != 0u) expect_pack_fail(make(b, 0, 0, 0), CONTROLLER_REPORT_INVALID_BUTTONS);
    expect_pack_fail(make(0, -32768, 0, 0), CONTROLLER_REPORT_OUT_OF_RANGE);
    expect_pack_fail(make(0, 0, -32768, 0), CONTROLLER_REPORT_OUT_OF_RANGE);
    expect_pack_fail(make(0, 0, 0, -128), CONTROLLER_REPORT_OUT_OF_RANGE);
    /* Buttons are checked before ranges. */
    expect_pack_fail(make(0x08, -32768, 0, 0), CONTROLLER_REPORT_INVALID_BUTTONS);
    /* Wrong buffers: wrong capacity writes nothing; NULLs rejected. */
    memset(buf, 0xA5, sizeof buf);
    CHECK(controller_report_pack(&ok, buf, CONTROLLER_REPORT_SIZE - 1u) ==
          CONTROLLER_REPORT_WRONG_SIZE);
    CHECK(controller_report_pack(&ok, buf, CONTROLLER_REPORT_SIZE + 1u) ==
          CONTROLLER_REPORT_WRONG_SIZE);
    CHECK(controller_report_pack(&ok, buf, 0u) == CONTROLLER_REPORT_WRONG_SIZE);
    CHECK(buf[0] == 0xA5 && buf[6] == 0xA5);
    CHECK(controller_report_pack(NULL, buf, CONTROLLER_REPORT_SIZE) ==
          CONTROLLER_REPORT_INVALID_ARGUMENT);
    CHECK(buf[0] == 0 && buf[5] == 0 && buf[6] == 0xA5);
    CHECK(controller_report_pack(&ok, NULL, CONTROLLER_REPORT_SIZE) ==
          CONTROLLER_REPORT_INVALID_ARGUMENT);
    CHECK(controller_report_validate(NULL) == CONTROLLER_REPORT_INVALID_ARGUMENT);
    /* Unpack rejects wrong lengths and out-of-range bytes, zeroing output. */
    {
        static const uint8_t bad_buttons[6] = {0x08, 0, 0, 0, 0, 0};
        static const uint8_t bad_x[6] = {0x00, 0x00, 0x80, 0, 0, 0};
        static const uint8_t bad_y[6] = {0x00, 0, 0, 0x00, 0x80, 0};
        static const uint8_t bad_wheel[6] = {0x00, 0, 0, 0, 0, 0x80};
        out = make(7, 5, 5, 5);
        CHECK(controller_report_unpack(bad_buttons, 6u, &out) == CONTROLLER_REPORT_INVALID_BUTTONS);
        CHECK(out.buttons == 0 && out.x == 0 && out.y == 0 && out.wheel == 0);
        out = make(7, 5, 5, 5);
        CHECK(controller_report_unpack(bad_x, 6u, &out) == CONTROLLER_REPORT_OUT_OF_RANGE);
        CHECK(out.buttons == 0 && out.x == 0);
        CHECK(controller_report_unpack(bad_y, 6u, &out) == CONTROLLER_REPORT_OUT_OF_RANGE);
        CHECK(controller_report_unpack(bad_wheel, 6u, &out) == CONTROLLER_REPORT_OUT_OF_RANGE);
        out = make(7, 5, 5, 5);
        CHECK(controller_report_unpack(bad_x, 5u, &out) == CONTROLLER_REPORT_WRONG_SIZE);
        CHECK(out.buttons == 0 && out.x == 0 && out.y == 0 && out.wheel == 0);
        CHECK(controller_report_unpack(bad_x, 7u, &out) == CONTROLLER_REPORT_WRONG_SIZE);
        CHECK(controller_report_unpack(NULL, 6u, &out) == CONTROLLER_REPORT_INVALID_ARGUMENT);
        CHECK(controller_report_unpack(bad_x, 6u, NULL) == CONTROLLER_REPORT_INVALID_ARGUMENT);
    }
}

static void sweep(void)
{
    int v;
    uint8_t buf[CONTROLLER_REPORT_SIZE];
    for (v = -32767; v <= 32767; ++v) {
        controller_report r = make((unsigned)(v & 7), v, -v, v % 128), back;
        CHECK(controller_report_pack(&r, buf, sizeof buf) == CONTROLLER_REPORT_OK);
        /* Independent little-endian check of x. */
        CHECK((int)(buf[1] | (buf[2] << 8)) == (v & 0xFFFF));
        CHECK(controller_report_unpack(buf, sizeof buf, &back) == CONTROLLER_REPORT_OK);
        CHECK(back.buttons == r.buttons && back.x == r.x && back.y == r.y && back.wheel == r.wheel);
    }
}

int main(void)
{
    golden_vectors();
    rejections();
    sweep();
    printf("controller_report native tests passed (design proposal; no HID/host evidence)\n");
    return 0;
}
