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
performed for publication. Historical physical results are described separately
in [progress](progress.md).

## Hosted GitHub verification

The [first Windows CI run](https://github.com/sriramd23/moduleate-ble-controller/actions/runs/47990061764)
passed on 8 December 2026 for snapshot commit
`8cf8c22ab2a3162db42549b7ceadec554a25fa86`. All 13 quick-check groups and the
82-vector / 1263-check wire verification passed on the hosted runner. The local
MSVC probe failure above did not recur there. These remain software results.

The published snapshot's Git tree was compared with the reviewed local tree and
matched exactly (`f302ee28a19110201addd98414770c90578edbbc`, 273 files).
The banner, documentation links, Mermaid diagram and noncommercial-license
navigation were inspected on GitHub. Later documentation-only updates record this
result without changing the tested implementation.

