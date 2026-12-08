# Build and test

All commands below are run from the repository root unless a directory change is
shown. Native checks need no boards, serial port, BLE pairing or embedded SDK.

## Windows software checks

Recorded Python version: **3.14.3**. Install Visual Studio / Build Tools with the
MSVC x64 C/C++ tools and CMake/Ninja components. The batch scripts discover Visual
Studio with `vswhere`; CMake/Ninja/CTest can also be available on PATH. The scripts
do not install toolchains. See [sources](sources.md) for the recorded baseline.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check-quick.ps1
```

This runs 13 checks: two Python suites, the host selftest, and ten native C build/test
groups. Output lives under the process temporary directory in `check-quick-logs`;
exit 0 requires every check to pass. Qualification lifecycle tests start only a
synthetic stand-in process. Some Windows-specific tests skip on other platforms;
Linux/macOS support for the full suite is not claimed.

The old recorder implementation under `docs/archive/` is intentionally included:
one regression compares old/new capture payload behavior. It is not the active tool.

## Individual checks

```powershell
python -m unittest discover -s tests
python -m unittest discover -s tests/controller_qualification
python -m host.moduleate selftest
scripts\native-build.bat
scripts\controller-native-build.bat
scripts\controller-ble-runtime-native-build.bat
python tests/protocol/verify_vectors.py
```

For an already configured native compiler, CMake can be invoked directly:

```powershell
cmake -S driver/native -B build/driver
cmake --build build/driver --config Debug
ctest --test-dir build/driver -C Debug --output-on-failure
```

Other native target directories are under `tests/`. Compiler warnings are treated
as errors in the native driver build. A native compile is not an MCU compile.

## Synthetic CLI demonstration

```powershell
New-Item -ItemType Directory -Force out | Out-Null
python -m host.moduleate simulate --db out/demo.sqlite3 --recipe examples/simulation-recipe.json
python -m host.moduleate report --db out/demo.sqlite3
```

The output labels `origin` as `synthetic` and `hardware_verified` as `false`.
The fixture limits in the example are invented test inputs. They are not measured
reference bounds. `python -m host.moduleate run` and `qualify` deliberately exit 2
with an unsupported message.

## ESP32 compile only

The recorded target environment is **ESP-IDF v5.5.5**, target **esp32s3**.
Activate an existing installation with Espressif's documented environment setup;
machine-specific SDK activation/flash scripts are not included in this snapshot.

```powershell
Set-Location firmware/esp32/controller_ble_runtime
idf.py -B build-default -DIDF_TARGET=esp32s3 -DSDKCONFIG=sdkconfig.default build
```

This explicitly selects the inert configuration. Do not substitute the enabled
bench/qualification configs merely to try the build. Calibration, stored settings,
the actual assembly, private BLE identity and human readiness govern activation.
No flash command is part of these instructions.

MSPM0 target build scripts retain historical TI installation/example paths. They
are diagnostic build records, not a portable one-command installer. Resolving the
pinned SDK/example/SysConfig dependencies is required before reproducing them.

## Continuous integration

The [workflow](../.github/workflows/software-checks.yml) runs the Windows software
checks plus literal wire-vector verification. It uses read-only repository
permissions and pinned checkout/setup-python action commits. It cannot establish
hardware acceptance or embedded target compilation. The [first hosted run](https://github.com/sriramd23/moduleate-ble-controller/actions/runs/47990061764)
passed on 8 December 2026. See [verification](verification.md) for the exact scope.
