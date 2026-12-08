# Hardware context and boundaries

The recorded prototype uses an LP-MSPM0G3507 for bench diagnostics and an
ESP32-S3-Zero-family board for the BLE controller. The controller combines the
tested ADS1115 module, joystick, encoder and four separate buttons. Its power is
USB-derived; BLE carries input reports. The two MCU systems must not be connected
to the same controller circuit by following unrelated historical examples.

No wiring instructions or fabrication files are released by this snapshot. Actual
module revisions, physical pin mapping, clearances and review are prerequisites
for replication. A logical GPIO name is not a physical footprint pad number.

The stored joystick profile was measured on one assembly/orientation; it is not
a universal calibration. The default integrated runtime is inert. Enabling it
requires the reviewed intentional-input path and actual host readiness.

The current BLE test identity is `DeskCtrl-Test`, with private-test VID 0x1209 /
PID 0x0001. It is nonunique and unsuitable as a production device identity.
Do not distribute a device with it as though a production allocation were granted.

Layout A is a provisional adjustable 110 × 140 mm mounting concept. Its native
Altium logical/mechanical draft is not an accepted board outline, footprint set,
routed PCB or fabrication package. The public export reports this work but does
not include the native CAD files.

No protected-power circuit is established. Native failures and synthetic fault
injection do not prove electrical protection. Hardware operation, wiring changes
and physical fault trials require their own attended, reviewed procedure.
