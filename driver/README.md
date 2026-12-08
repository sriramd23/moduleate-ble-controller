# Portable ADS1115 C driver

`include/ads1115.h` is the API; `core/ads1115.c` owns device semantics;
`native/` contains the CMake host target and mock-bus tests.

The core uses no SDK headers or dynamic allocation. Platform callbacks own bounded
I²C transfers and the clock. Addresses are 7-bit; registers are transmitted most
significant byte first. A core deadline cannot interrupt a blocked platform call.

From the repository root: `scripts\native-build.bat`.
Read [K4](../docs/contracts.md), [source pins](../docs/sources.md), and
[build instructions](../docs/getting-started.md).

Historical native acceptance recorded 38 tests / 549 checks. Later MSPM0 and
ESP32 use is described in [progress](../docs/progress.md). Native success does not
establish analog accuracy, hardware timing or complete portability qualification.
