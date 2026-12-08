<p align="center"><img src="docs/assets/banner.svg" alt="ModuleATE + DeskCtrl — one ADC driver, two embedded systems" width="960"></p>

# ModuleATE + DeskCtrl

[![Software checks](https://github.com/sriramd23/moduleate-ble-controller/actions/workflows/software-checks.yml/badge.svg)](https://github.com/sriramd23/moduleate-ble-controller/actions/workflows/software-checks.yml)

**An ADS1115 regression-bench project and an ESP32-S3 BLE joystick mouse, built around one portable C driver.**

The project connects low-level I²C transactions to an actual desktop interaction:
acquire analog inputs, normalize joystick motion, preserve button edges, submit
bounded BLE reports, and keep enough evidence to explain what passed and what did not.

**C17 · Python · MSPM0G3507 · ESP32-S3 · FreeRTOS · NimBLE · CMake**

[Architecture](docs/architecture.md) · [Build & test](docs/getting-started.md) ·
[Progress & evidence](docs/progress.md) · [Roadmap](docs/roadmap.md) ·
[License](LICENSE.md)

## What is here

- **Portable ADC core:** register encoding, signed conversion, strict deadlines,
  rollover handling, bounded polling, and explicit bus/clock error reporting.
- **Two platform consumers:** MSPM0 diagnostics and an ESP32 acquisition adapter
  both compile the same driver source.
- **BLE desktop controller:** calibrated joystick motion, three mouse buttons,
  movement-enable, quadrature wheel input, intentional rearm, and explicit settings save.
- **Failure-aware software:** dedicated acquisition/report owners, bounded queues,
  stale-input handling, neutral recovery, and no automatic promotion of incomplete data to PASS.
- **Reproducible checks:** native C tests, Python host/recorder tests, SDK shims,
  literal protocol vectors, and a Windows software CI workflow.

## Current progress

Documentation reviewed **8 December 2026**. Recorded hardware milestones are from
September–October; later software/build checks are identified separately.

| Area | Established | Remaining |
|---|---|---|
| Shared driver | Native-tested core; used by both platforms | Full measured cross-platform comparison |
| MSPM0 bench | Real channel diagnostics and saved I²C captures | Production protocol, real runner, reference bounds, protected power |
| ESP32 mouse | Windows movement, clicks, wheel, release-stop and bounded reconnect trials | Full timing, fault, recovery and usability qualification |
| Settings | Explicit save, restart/load and bounded host regression | Broader persistence/recovery qualification |
| Qualification | Reviewed host click/wheel counts and one valid 10-minute neutral interval | Formal ENABLE/timing result and remaining qualification cases |
| Mechanical design | Adjustable Layout A logical/mechanical Altium draft | Physical footprints, verified geometry, routing and fabrication review |

**This is a working prototype and ongoing engineering project.** It is not a
released automated test fixture or a fabrication-ready controller. See the
[evidence limitations](docs/progress.md), including invalid/incomplete recordings.

## Architecture at a glance

```mermaid
flowchart LR
    CORE[Shared ADS1115 C core]
    CORE --> TI[MSPM0 adapter]
    TI --> DIAG[Manual ADC diagnostics]
    CORE --> ESP[ESP32 I2C acquisition]
    ESP --> AXES[Calibration and motion]
    INPUT[Buttons and encoder] --> PIPE[Debounce and digital pipeline]
    AXES --> OWNER[Bounded report owner]
    PIPE --> OWNER
    OWNER --> BLE[NimBLE HID]
    BLE --> HOST[Windows host]
    SETTINGS[Explicit settings save/load] --> AXES
```

USB supplies controller power; mouse data travels over BLE. The portable core has
no SDK includes or allocation. The [architecture guide](docs/architecture.md)
explains ownership, deadlines and recovery boundaries.

## Try the software without hardware

From the repository root, using Python 3.14.3:

```powershell
python -m unittest discover -s tests
python -m unittest discover -s tests/controller_qualification
python -m host.moduleate selftest
```

For the full Windows native check set, install Visual Studio Build Tools with
MSVC x64 and CMake/Ninja, then run:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check-quick.ps1
```

These checks do not flash, pair, open a real serial port, or exercise hardware.
`host.moduleate simulate` explicitly produces synthetic data; `run` and `qualify`
return an unsupported error until the real bench integration exists.

See [setup, individual targets and expected results](docs/getting-started.md).
Fresh local results and the resolved build retry are recorded in
[publication verification](docs/verification.md).

## Explore the implementation

| Path | Responsibility |
|---|---|
| [driver/](driver/README.md) | ADS1115 C API, core and native tests |
| [firmware/common/controller_logic/](firmware/common/controller_logic/README.md) | SDK-independent axes, motion, buttons, encoder, settings and report ownership |
| [firmware/mspm0/](firmware/mspm0/README.md) | MSPM0 bounded adapter and diagnostic targets |
| [firmware/esp32/](firmware/esp32/README.md) | Incremental input apps, adapters and integrated BLE runtime |
| [host/moduleate/](host/moduleate/) | Synthetic recipes, verdicts, SQLite lifecycle and build identity |
| [tests/](tests/) | Native suites, shims and synthetic protocol corpora |
| [tools/controller_qualification/](tools/controller_qualification/README.md) | Capture lifecycle, trace analysis and Windows Raw Input recorder |
| [docs/](docs/README.md) | Architecture, source pins, progress, limitations and next milestones |

For a short technical review, start with [ads1115.h](driver/include/ads1115.h),
[controller_owner.c](firmware/common/controller_logic/controller_owner.c),
[br_policy.c](firmware/esp32/controller_ble_runtime/main/br_policy.c), and
[test_bounded.c](driver/native/tests/test_bounded.c).

## Scope and use

The default integrated firmware configuration is inert. Enabled builds require
the reviewed hardware, calibration and intentional-input procedure. The existing
BLE identity is for private testing; it is not a production allocation.
No hardware operation is part of CI. See [hardware boundaries](docs/hardware.md).

This public snapshot preserves project source and synthetic fixtures. Private
documents, raw device/host recordings, vendor PDFs, local tool installations and
generated binaries remain outside it. Historical hardware results are reported
with dates and limitations; this repository does not contain the complete raw
hardware evidence archive. [Provenance](docs/provenance.md) explains the scope.

## Learning and licensing

Licensed under **PolyForm Noncommercial 1.0.0**. Noncommercial study, modification
and sharing are welcome under its terms. Commercial use requires separate permission.
Keep the license and required notice when sharing. This is source-available software.
See [LICENSE.md](LICENSE.md), [NOTICE](NOTICE), and [contribution guidance](CONTRIBUTING.md).
