# Publication verification — 8 December 2026

Environment: Windows, Python 3.14.3, MSVC 19.51.36248, CMake 4.3.1-msvc1,
Ninja 1.13.2. Checks ran against this clean publication export, not a pre-existing
build in the engineering workspace. Evidence origin: native_test / synthetic only.

| Command / group | Observed result |
|---|---|
| `python -m unittest discover -s tests` | 42 tests passed |
| `python -m unittest discover -s tests/controller_qualification` | 62 tests passed |
| `python -m host.moduleate selftest` | 42 tests passed; overlaps the first suite |
| `scripts\native-build.bat` | Initial sandbox configure failed with MSVC C1902; unchanged command outside sandbox compiled and passed CTest 1/1, exit 0 |
| Remaining nine C build/test groups in `scripts/check-quick.ps1` | All passed, exit 0 each; 21 CTest targets total, including one repeated Python suite |
| `python tests/protocol/verify_vectors.py` | 82 vectors / 1263 checks, exit 0 |
| `python tests/protocol/reference/evaluate_state.py` | 99 scenarios / 702 fields; all 11 deliberate mutations detected, exit 0 |

The first driver attempt failed on CMake's compiler probe with “Program database
manager mismatch.” The aggregate quick check therefore exited 1 (12/13 passed);
the isolated driver retry subsequently passed. This is not a claim that the first
aggregate run was green. The error occurred
before project compilation. Successful retry is recorded
separately; no source workaround or relaxed warning setting was applied. The exact
environmental cause is unresolved. Python also printed its existing “Failed to
find real location” warning in this execution environment while tests exited 0.

The export was checked against its source manifest, local Markdown links and an
explicit publication file list. A targeted credential/path scan found no matches;
that scan is not a general proof that every possible sensitive value is absent.

No MCU cross-build, flash, serial capture, BLE pairing or new hardware test was
performed for publication. Hosted GitHub CI has not run yet. Historical physical
results are described separately in [progress](progress.md).
