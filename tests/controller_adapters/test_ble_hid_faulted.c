/* Separate process because the FAULTED latch is permanent for the module's
 * statics. Native_test against FAKE shims; see test_ble_hid.c. */
#include <stdio.h>
#include <string.h>
#include "fake_ble.h"
#include "ctrl_ble_hid.h"

static int failures;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main(void)
{
    ctrl_ble_config c;
    int rc = 0;
    memset(&c, 0, sizeof(c));
    c.device_name = "TEST-HID";
    c.power_source = CTRL_BLE_POWER_USB_ONLY_NO_BATTERY;
    c.pnp.vendor_id_source = CTRL_BLE_PNP_SOURCE_BLUETOOTH_SIG; /* SYNTHETIC TEST IDENTITY */
    c.pnp.identity_reviewed = true;
    fake_ble_reset();
    fake_ble.add_svcs_rc = BLE_HS_ENOMEM;
    fake_ble.port_deinit_rc = ESP_FAIL;
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_FAULTED && rc == BLE_HS_ENOMEM);
    fake_ble.add_svcs_rc = 0;
    fake_ble.port_deinit_rc = ESP_OK;
    CHECK(ctrl_ble_hid_init(&c, &rc) == CTRL_BLE_FAULTED && fake_ble.port_inits == 1);
    CHECK(fake_ble.freertos_inits == 0 && fake_ble.store_inits == 0);
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
