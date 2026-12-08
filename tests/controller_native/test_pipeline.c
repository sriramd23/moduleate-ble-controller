/* One synthetic end-to-end trace through axes -> motion -> owner -> packing,
 * with button debounce and quadrature feeding the owner. Every value is a
 * named synthetic fixture: evidence origin native_test only. No GPIO, SDK,
 * transport, timing, joystick, encoder or host behaviour is represented. */
#include "controller_axes.h"
#include "controller_button.h"
#include "controller_encoder.h"
#include "controller_motion.h"
#include "controller_owner.h"
#include "controller_report.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static const controller_axes_config axes_cfg = {{-1000, 0, 1000, 100, 200}, {-1000, 0, 1000, 100, 200}, 50u};
static const controller_motion_config motion_cfg = {1000u, 1000u, 100u, 50u};
static const controller_button_config button_cfg = {2u, 2u, 50u};
static const controller_encoder_config encoder_cfg = {4u, 0u};

static controller_owner owner;

/* Prepare, pack, complete; returns packed bytes for comparison. */
static void submit(const uint8_t want[CONTROLLER_REPORT_SIZE])
{
    controller_report r;
    uint8_t bytes[CONTROLLER_REPORT_SIZE];
    uint32_t token;
    CHECK(controller_owner_prepare(&owner, &r, &token) == CONTROLLER_OWNER_OK);
    CHECK(controller_report_pack(&r, bytes, sizeof bytes) == CONTROLLER_REPORT_OK);
    CHECK(memcmp(bytes, want, sizeof bytes) == 0);
    CHECK(controller_owner_complete(&owner, token, true) == CONTROLLER_OWNER_OK);
}

int main(void)
{
    static const uint8_t neutral[6] = {0, 0, 0, 0, 0, 0};
    static const uint8_t move[6] = {0x00, 0x0A, 0x00, 0xF6, 0xFF, 0x00}; /* +10, -10 */
    static const uint8_t left_down[6] = {0x01, 0, 0, 0, 0, 0};
    static const uint8_t wheel_up[6] = {0x01, 0, 0, 0, 0, 0x01};
    static const uint8_t left_up[6] = {0x00, 0, 0, 0, 0, 0};
    controller_axes_state axes_state;
    controller_axes_output axes_out;
    controller_axes_status axes_status;
    controller_motion_state motion_state;
    controller_motion_output motion_out;
    controller_button_state enable_state, left_state;
    controller_button_output enable_out, left_out;
    controller_button_status enable_status, left_status;
    controller_encoder_state enc_state;
    controller_encoder_output enc_out;
    static const uint8_t cycle[5] = {0, 1, 3, 2, 0};
    int i;
    bool enabled;
    uint32_t token;
    controller_report r;

    controller_axes_reset(&axes_state);
    controller_motion_reset(&motion_state);
    controller_button_reset(&enable_state);
    controller_button_reset(&left_state);
    controller_encoder_reset(&enc_state);
    CHECK(controller_owner_init(&owner, 8u) == CONTROLLER_OWNER_OK);
    /* Caller-supplied readiness; then neutral, ack, explicit rearm. */
    CHECK(controller_owner_set_link(&owner, true) == CONTROLLER_OWNER_OK);
    submit(neutral);
    CHECK(controller_owner_rearm(&owner) == CONTROLLER_OWNER_OK);

    /* Arm both buttons (released for release_ms), then hold movement-enable. */
    for (i = 0; i < 3; ++i) {
        enable_status = controller_button_update(&button_cfg, &enable_state, false, true, true, 1u, &enable_out);
        left_status = controller_button_update(&button_cfg, &left_state, false, true, true, 1u, &left_out);
    }
    CHECK(enable_status == CONTROLLER_BUTTON_OK && left_status == CONTROLLER_BUTTON_OK);
    for (i = 0; i < 3; ++i)
        enable_status = controller_button_update(&button_cfg, &enable_state, true, true, true, 1u, &enable_out);
    enabled = controller_button_movement_enable(enable_status, &enable_out, true, true);
    CHECK(enabled);

    /* Full-scale +x/-y for 10 ms at 1000 counts/s => +10/-10 counts. */
    axes_status = controller_axes_update(&axes_cfg, &axes_state, 1000, -1000, 5u, true, enabled, &axes_out);
    CHECK(axes_status == CONTROLLER_AXES_OK && axes_out.x == 10000 && axes_out.y == -10000);
    CHECK(controller_motion_update(&motion_cfg, &motion_state, &axes_out, axes_status, 10u, enabled,
                                   true, &motion_out) == CONTROLLER_MOTION_OK);
    CHECK(motion_out.x == 10 && motion_out.y == -10);
    CHECK(controller_owner_post_motion(&owner, motion_out.x, motion_out.y) == CONTROLLER_OWNER_OK);
    submit(move);

    /* Left press commits after press_ms; one encoder cycle gives +1 step. */
    for (i = 0; i < 3; ++i) {
        left_status = controller_button_update(&button_cfg, &left_state, true, true, true, 1u, &left_out);
        if (left_out.pressed_edge)
            CHECK(controller_owner_push_button(&owner, CONTROLLER_REPORT_BUTTON_LEFT, true) ==
                  CONTROLLER_OWNER_OK);
    }
    for (i = 0; i < 5; ++i) {
        controller_encoder_status s = controller_encoder_update(&encoder_cfg, &enc_state, cycle[i], true, true, &enc_out);
        CHECK(s == (i == 0 ? CONTROLLER_ENCODER_BASELINE : CONTROLLER_ENCODER_OK));
        if (enc_out.steps != 0)
            CHECK(controller_owner_push_wheel(&owner, enc_out.steps) == CONTROLLER_OWNER_OK);
    }
    submit(left_down);
    submit(wheel_up);

    /* Raw release of the enable stops motion before debounce commits. */
    CHECK(controller_owner_post_motion(&owner, 20, -20) == CONTROLLER_OWNER_OK);
    enable_status = controller_button_update(&button_cfg, &enable_state, false, true, true, 1u, &enable_out);
    enabled = controller_button_movement_enable(enable_status, &enable_out, false, true);
    CHECK(!enabled);
    axes_status = controller_axes_update(&axes_cfg, &axes_state, 1000, -1000, 5u, true, enabled, &axes_out);
    CHECK(axes_status == CONTROLLER_AXES_DISABLED);
    CHECK(controller_motion_update(&motion_cfg, &motion_state, &axes_out, axes_status, 10u, enabled,
                                   true, &motion_out) == CONTROLLER_MOTION_DISABLED);
    CHECK(motion_out.x == 0 && motion_out.y == 0);
    CHECK(controller_owner_post_motion(&owner, motion_out.x, motion_out.y) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_prepare(&owner, &r, &token) == CONTROLLER_OWNER_NOTHING_TO_SEND);

    /* Release left; then a disconnect while motion is pending is never replayed. */
    for (i = 0; i < 3; ++i) {
        left_status = controller_button_update(&button_cfg, &left_state, false, true, true, 1u, &left_out);
        if (left_out.released_edge)
            CHECK(controller_owner_push_button(&owner, CONTROLLER_REPORT_BUTTON_LEFT, false) ==
                  CONTROLLER_OWNER_OK);
    }
    submit(left_up);
    CHECK(controller_owner_post_motion(&owner, 3, 3) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_set_link(&owner, false) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_set_link(&owner, true) == CONTROLLER_OWNER_OK);
    submit(neutral);
    CHECK(controller_owner_rearm(&owner) == CONTROLLER_OWNER_OK);
    CHECK(controller_owner_prepare(&owner, &r, &token) == CONTROLLER_OWNER_NOTHING_TO_SEND);
    printf("controller_pipeline synthetic trace passed (native_test only; no hardware/BLE)\n");
    return 0;
}
