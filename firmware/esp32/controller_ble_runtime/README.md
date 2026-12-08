# Integrated BLE controller

ESP-IDF v5.5.5 / ESP32-S3. This app combines the acquisition, digital input and
report owners with validated explicit-save settings. Bounded Windows trials
established movement, release-stop, clicks, wheel, restart/reconnect and saved
profile loading in October 2026. Full qualification remains incomplete.

## Build configurations

- `sdkconfig.default`: inert; `app_main` returns without peripheral/BLE activation.
- `sdkconfig.bench`: enabled runtime with reviewed inputs and settings gates.
- `sdkconfig.qualification`: distinct instrumented qualification configuration.

Use the explicit inert compile command in the [build guide](../../../docs/getting-started.md).
No build variant is proof of a hardware result. No flash/first-pairing sequence
is released as a generic replication recipe.

## Behavior

Acquisition owns I²C; digital input publishes bounded ordered batches and snapshots;
the report owner alone submits HID. Neutral and intentional rearm precede active
input. ENABLE gates movement; buttons and wheel can work with ENABLE released.
Stale input, overflow or lost readiness enters neutral/rearm recovery.

At boot, the existing explicit settings-save gesture operates only inside its
eight-second window. Otherwise settings are loaded. Missing/invalid data fails
closed without automatic erase. Pairing has a separate deliberate chord.
The measured calibration belongs to the recorded assembly/orientation.

## Identity and evidence

The `DeskCtrl-Test` identity uses nonunique private-test VID 0x1209 / PID 0x0001.
Production identity and complete qualification remain unresolved. SDK submission
success is not proof of host receipt. See [hardware context](../../../docs/hardware.md)
and [progress](../../../docs/progress.md).
