/*
 * ctrl_ble_hid.h - NimBLE (ESP-IDF v5.5.5) HID-over-GATT mouse transport.
 *
 * COMPILE CANDIDATE, NOT A COMPLETE OR QUALIFIED HOGP DEVICE. Registers HID
 * (report protocol only, no boot), Battery (fixed no-battery level 0) and
 * Device Information (PnP ID only) services. No full HIDS/HOGP normative audit
 * has been done (see DELIVERY.md). Every public function must be called from
 * ONE owner task, never from the NimBLE host task: send, begin_pairing and
 * clear_oldest_bond block (bounded) waiting for a job on the host task.
 * Callbacks only post events to a bounded queue; ctrl_ble_hid_poll drains
 * them into the owner-task readiness model. Nothing advertises, pairs or
 * sends without an explicit call. Security: Just Works LE Secure Connections
 * with bonding (no IO capability => no MITM protection).
 */
#ifndef CTRL_BLE_HID_H
#define CTRL_BLE_HID_H

#include <stdbool.h>
#include <stdint.h>
#include "ctrl_ble_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CTRL_BLE_NAME_MAX        20u
#define CTRL_BLE_PAIRING_MAX_MS  180000u /* design choice: bounded window */
#define CTRL_BLE_PNP_ID_SIZE     7u      /* DIS v1.2 section 3.9 */

typedef enum {
    CTRL_BLE_OK = 0,
    CTRL_BLE_INVALID_ARGUMENT = 1,
    CTRL_BLE_NOT_INITIALIZED = 2,
    CTRL_BLE_ALREADY_INITIALIZED = 3,
    CTRL_BLE_NOT_SYNCED = 4,
    CTRL_BLE_BUSY = 5,               /* connected, advertising, events undrained or job slot held */
    CTRL_BLE_NO_MEMORY = 6,
    CTRL_BLE_SDK_ERROR = 7,          /* sdk_rc holds the code; BLE_HS_ETIMEOUT = job deadline */
    CTRL_BLE_INVALID_IDENTITY = 8,   /* PnP source not 1/2 or version not BCD */
    CTRL_BLE_IDENTITY_UNREVIEWED = 9,
    CTRL_BLE_POWER_UNDECLARED = 10,  /* no explicit no-battery declaration */
    CTRL_BLE_NO_BONDS = 11,          /* bond store empty (BLE_HS_ENOENT) */
    CTRL_BLE_EPOCH_EXHAUSTED = 12,   /* permanent fail-closed until reboot */
    CTRL_BLE_FAULTED = 13            /* init rollback failed; no retry */
} ctrl_ble_status;

/* DIS v1.2 section 3.9.1.1: 1 = Bluetooth SIG assigned, 2 = USB-IF assigned;
 * all other values reserved and rejected. */
typedef enum {
    CTRL_BLE_PNP_SOURCE_BLUETOOTH_SIG = 1,
    CTRL_BLE_PNP_SOURCE_USB_IF = 2
} ctrl_ble_pnp_source;

/* No production default exists. identity_reviewed may be set true only from a
 * recorded identity review; native tests use labelled synthetic values. */
typedef struct {
    uint8_t vendor_id_source;  /* ctrl_ble_pnp_source */
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t product_version;  /* BCD 0xJJMN; every nibble 0..9 (design choice) */
    bool identity_reviewed;
} ctrl_ble_pnp_id;

typedef enum {
    CTRL_BLE_POWER_SOURCE_UNSET = 0,
    /* ble-controller-plan.md rev 2: external USB power, no battery. Battery
     * Level is served as 0 per BAS v1.1 section 3.1.1, never as 100. */
    CTRL_BLE_POWER_USB_ONLY_NO_BATTERY = 1
} ctrl_ble_power_source;

typedef struct {
    const char *device_name;   /* 1..CTRL_BLE_NAME_MAX bytes */
    ctrl_ble_pnp_id pnp;
    uint8_t power_source;      /* ctrl_ble_power_source */
} ctrl_ble_config;

/* Pure validation, no side effects. Order: argument/name, power, identity
 * values, review gate. ctrl_ble_hid_init runs it before any SDK call. */
ctrl_ble_status ctrl_ble_hid_validate_config(const ctrl_ble_config *cfg);
/* Explicit start of controller + host. NVS must already be initialized by
 * the caller (bond store); this never initializes or erases NVS. A failed
 * registration rolls back with nimble_port_deinit; if that fails, FAULTED. */
ctrl_ble_status ctrl_ble_hid_init(const ctrl_ble_config *cfg, int *sdk_rc);
/* Drain callback events into the readiness model; t reports the result. */
ctrl_ble_status ctrl_ble_hid_poll(ctrl_ble_transition *t);
/* Explicit intent: advertise for duration_ms (1..PAIRING_MAX_MS), set intent.
 * Connection/advertising state is checked on the host task. */
ctrl_ble_status ctrl_ble_hid_begin_pairing(uint32_t duration_ms, ctrl_ble_transition *t, int *sdk_rc);
/* Clear intent and stop advertising if active (BLE_HS_EALREADY is success).
 * BUSY means a previous host job has not drained: retry this stop, not the
 * original action. Intent is cleared even on BUSY. */
ctrl_ble_status ctrl_ble_hid_end_session(ctrl_ble_transition *t, int *sdk_rc);
/* Explicit removal of the oldest stored bond only; refused while connected or
 * advertising (checked on the host task). Empty store => CTRL_BLE_NO_BONDS. */
ctrl_ble_status ctrl_ble_hid_clear_oldest_bond(int *sdk_rc);
/* ctrl_tx_fn: validates, checks readiness/generation/epoch, notifies. */
ctrl_tx_status ctrl_ble_hid_send(void *ctx, const uint8_t report[CONTROLLER_REPORT_SIZE],
                                 uint32_t generation, int *sdk_rc);

#ifdef __cplusplus
}
#endif

#endif /* CTRL_BLE_HID_H */
