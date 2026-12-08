#include "controller_report.h"
#include <string.h>

controller_report_status controller_report_validate(const controller_report *report)
{
    if (report == NULL) return CONTROLLER_REPORT_INVALID_ARGUMENT;
    if (((unsigned)report->buttons & ~CONTROLLER_REPORT_BUTTON_MASK) != 0u)
        return CONTROLLER_REPORT_INVALID_BUTTONS;
    if (report->x < -CONTROLLER_REPORT_XY_MAX || report->y < -CONTROLLER_REPORT_XY_MAX ||
        report->wheel < -CONTROLLER_REPORT_WHEEL_MAX)
        return CONTROLLER_REPORT_OUT_OF_RANGE;
    return CONTROLLER_REPORT_OK;
}

controller_report_status controller_report_pack(const controller_report *report,
                                                uint8_t *buffer, size_t capacity)
{
    controller_report_status status;
    uint16_t x, y;
    if (buffer != NULL && capacity == CONTROLLER_REPORT_SIZE)
        memset(buffer, 0, CONTROLLER_REPORT_SIZE);
    if (report == NULL || buffer == NULL) return CONTROLLER_REPORT_INVALID_ARGUMENT;
    if (capacity != CONTROLLER_REPORT_SIZE) return CONTROLLER_REPORT_WRONG_SIZE;
    status = controller_report_validate(report);
    if (status != CONTROLLER_REPORT_OK) return status;
    x = (uint16_t)report->x; /* two's-complement bits; conversion is modular */
    y = (uint16_t)report->y;
    buffer[0] = report->buttons;
    buffer[1] = (uint8_t)(x & 0xFFu);
    buffer[2] = (uint8_t)((x >> 8) & 0xFFu);
    buffer[3] = (uint8_t)(y & 0xFFu);
    buffer[4] = (uint8_t)((y >> 8) & 0xFFu);
    buffer[5] = (uint8_t)report->wheel;
    return CONTROLLER_REPORT_OK;
}

static int16_t get_i16(const uint8_t *p)
{
    uint16_t u = (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
    return u <= 32767 ? (int16_t)u : (int16_t)((int32_t)u - 65536);
}

controller_report_status controller_report_unpack(const uint8_t *buffer, size_t length,
                                                  controller_report *report)
{
    controller_report decoded;
    controller_report_status status;
    if (report != NULL) memset(report, 0, sizeof *report);
    if (report == NULL || buffer == NULL) return CONTROLLER_REPORT_INVALID_ARGUMENT;
    if (length != CONTROLLER_REPORT_SIZE) return CONTROLLER_REPORT_WRONG_SIZE;
    decoded.buttons = buffer[0];
    decoded.x = get_i16(buffer + 1);
    decoded.y = get_i16(buffer + 3);
    decoded.wheel = buffer[5] <= 127 ? (int8_t)buffer[5] : (int8_t)((int)buffer[5] - 256);
    status = controller_report_validate(&decoded);
    if (status == CONTROLLER_REPORT_OK) *report = decoded;
    return status;
}
