/*
 * ctrl_ble_core.h - SDK-free parts of the BLE HID adapter (natively tested).
 *
 * 1. HID report map matching controller_report.h's six-byte payload, sent
 *    with Report ID 1 conveyed by the Report Reference descriptor {1, 1}
 *    (ID 1, Input); the GATT value is exactly the six packed bytes.
 *    Report-protocol only: no Protocol Mode characteristic and no boot mouse
 *    report exist, so a host cannot select boot mode and report-protocol
 *    bytes are never presented as a boot report.
 * 2. Readiness model: ready = connected && encrypted && report notifications
 *    subscribed && !suspended && protocol supported && explicit intent &&
 *    !desynced. Owned by ONE task; SDK callbacks never touch it.
 * 3. Owner bridge: routes readiness transitions and prepare/complete between
 *    controller_owner and a transport. Completion = transport SUBMISSION
 *    result, never host delivery.
 */
#ifndef CTRL_BLE_CORE_H
#define CTRL_BLE_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include "controller_owner.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CTRL_HID_REPORT_ID       1u
#define CTRL_HID_REPORT_MAP_SIZE 66u
#define CTRL_HID_INFO_SIZE       4u
extern const uint8_t ctrl_hid_report_map[CTRL_HID_REPORT_MAP_SIZE];
extern const uint8_t ctrl_hid_information[CTRL_HID_INFO_SIZE]; /* bcdHID 1.11, country 0, flags 0 */
extern const uint8_t ctrl_hid_report_reference[2];            /* {report ID, 1 = Input} */

/* ---- readiness model ---- */
typedef struct {
    uint32_t generation;  /* +1 per accepted connection; 0 = none yet */
    uint16_t conn_handle;
    bool connected, encrypted, subscribed, suspended, protocol_supported;
    bool intent, desynced, exhausted;
    uint32_t ignored_event_count;
} ctrl_ble_readiness;

typedef struct {
    bool was_ready;      /* at ctrl_ble_transition_begin            */
    bool ready;          /* after the last applied event            */
    bool link_reset;     /* readiness was lost or generation changed */
    uint32_t generation;
} ctrl_ble_transition;

typedef enum {
    CTRL_RD_OK = 0,
    CTRL_RD_INVALID_ARGUMENT = 1,
    CTRL_RD_IGNORED = 2,             /* not connected or other handle   */
    CTRL_RD_ALREADY_CONNECTED = 3,   /* single-host scope               */
    CTRL_RD_GENERATION_EXHAUSTED = 4 /* fails closed, no wrap           */
} ctrl_rd_status;

void ctrl_ble_readiness_init(ctrl_ble_readiness *r);
bool ctrl_ble_readiness_ready(const ctrl_ble_readiness *r);
void ctrl_ble_transition_begin(const ctrl_ble_readiness *r, ctrl_ble_transition *t);
ctrl_rd_status ctrl_ble_readiness_set_intent(ctrl_ble_readiness *r, bool intent, ctrl_ble_transition *t);
ctrl_rd_status ctrl_ble_readiness_on_connect(ctrl_ble_readiness *r, uint16_t handle,
                                             bool protocol_supported, ctrl_ble_transition *t);
ctrl_rd_status ctrl_ble_readiness_on_disconnect(ctrl_ble_readiness *r, uint16_t handle, ctrl_ble_transition *t);
ctrl_rd_status ctrl_ble_readiness_on_encryption(ctrl_ble_readiness *r, uint16_t handle, bool encrypted, ctrl_ble_transition *t);
ctrl_rd_status ctrl_ble_readiness_on_subscribe(ctrl_ble_readiness *r, uint16_t handle, bool notify, ctrl_ble_transition *t);
ctrl_rd_status ctrl_ble_readiness_on_suspend(ctrl_ble_readiness *r, uint16_t handle, bool suspended, ctrl_ble_transition *t);
ctrl_rd_status ctrl_ble_readiness_on_protocol(ctrl_ble_readiness *r, uint16_t handle, bool supported, ctrl_ble_transition *t);
/* Host reset: drop the connection state regardless of handle. */
ctrl_rd_status ctrl_ble_readiness_on_host_reset(ctrl_ble_readiness *r, ctrl_ble_transition *t);
/* Lost callback event: not ready until a fresh connection is observed. */
ctrl_rd_status ctrl_ble_readiness_on_event_loss(ctrl_ble_readiness *r, ctrl_ble_transition *t);

/* ---- transport + owner bridge ---- */
typedef enum {
    CTRL_TX_OK = 0,             /* accepted by the SDK for submission only */
    CTRL_TX_NOT_READY = 1,
    CTRL_TX_STALE = 2,          /* generation / link epoch mismatch        */
    CTRL_TX_INVALID_REPORT = 3,
    CTRL_TX_SDK_ERROR = 4
} ctrl_tx_status;

typedef ctrl_tx_status (*ctrl_tx_fn)(void *ctx, const uint8_t report[CONTROLLER_REPORT_SIZE],
                                     uint32_t generation, int *sdk_rc);

typedef struct {
    controller_owner *owner;
    ctrl_tx_fn tx;
    void *ctx;
    bool ready;
    uint32_t generation;
    uint32_t tx_fail_count;
    int last_sdk_rc;
    ctrl_tx_status last_tx;
} ctrl_owner_bridge;

/* owner must already be controller_owner_init'ed. */
controller_owner_status ctrl_owner_bridge_init(ctrl_owner_bridge *b, controller_owner *owner,
                                               ctrl_tx_fn tx, void *ctx);
/* Any loss or generation change: owner disconnect (clears, drops in-flight);
 * becoming ready: owner NEUTRAL_REQUIRED (neutral before rearm). */
controller_owner_status ctrl_owner_bridge_apply(ctrl_owner_bridge *b, const ctrl_ble_transition *t);
/* One prepare -> pack -> tx -> complete cycle, synchronously, so no
 * completion can outlive its connection generation. */
controller_owner_status ctrl_owner_bridge_service(ctrl_owner_bridge *b);
/* Explicit intentional rearm; only while ready. */
controller_owner_status ctrl_owner_bridge_rearm(ctrl_owner_bridge *b);

#ifdef __cplusplus
}
#endif

#endif /* CTRL_BLE_CORE_H */
