# Roadmap

These are engineering gates, not deadlines or completion claims.

| Priority | Next outcome | Prerequisite / exit evidence |
|---|---|---|
| 1 | Comfortable adjustable controller geometry | Actual module/control dimensions, native scale readback and paper reach check |
| 2 | Reliable qualification recording | Verify repaired recorder lifetime and clean completion in an attended physical soak |
| 3 | Physical schematic and carrier design | Actual pad/connector mapping, footprint review, electrical review, placement/routing and DRC |
| 4 | Finish controller qualification when resumed | Formal ENABLE/timing evidence, remaining neutral/reconnect/fault/use trials |
| 5 | Close bench protocol review | R3/error ownership and timeout changes implemented and independently verified |
| 6 | Production bench transport and runner | Accepted protocol, actual boot identity, real durable run records and manual fixture integration |
| 7 | Bench and shared-driver qualification | Defensible reference bounds, reviewed fault/power fixture, rate coverage and 20+20 comparison runs |
| 8 | Reproduction release | Respective acceptance gates, complete public evidence package and reviewed build instructions |

Scope remains a USB-powered, module-based BLE controller and an ADS1115 bench.
Battery design, custom RF, USB HID and manufacturing are not current deliverables.
