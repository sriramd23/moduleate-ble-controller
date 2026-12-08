# ESP32-S3 applications

| Directory | Role |
|---|---|
| `usb_probe`, `button_probe`, `encoder_probe` | Incremental diagnostic sources |
| `input_integration` | Combined button/encoder pipeline |
| `joystick_acquisition` | Shared-driver I²C adapter and sequential XY acquisition |
| `controller_runtime` | USB telemetry and calibrated motion preview |
| `controller` | Reusable GPIO, NVS and BLE components / earlier harness |
| [controller_ble_runtime](controller_ble_runtime/README.md) | Current integrated mouse application |

The recorded SDK is ESP-IDF v5.5.5. Earlier diagnostic applications may actively
exercise peripherals; do not treat every folder as an inert demo. The integrated
runtime's explicitly selected `sdkconfig.default` is the inert entry point.
See [build instructions](../../docs/getting-started.md).
