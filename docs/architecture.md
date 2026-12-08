# Architecture

## Shared driver, separate platform responsibilities

[`driver/core/ads1115.c`](../driver/core/ads1115.c) implements register semantics,
configuration checking, conversion readiness and signed-code handling. The
[`ads1115.h`](../driver/include/ads1115.h) bus interface supplies bounded write/read
callbacks and a microsecond clock; it does not allocate, include SDK headers,
scan buses or switch power.

The synchronous helper includes start and result transfer in its deadline. Equality
at the deadline is a timeout. A finite poll guard distinguishes a stopped clock
from progress that exhausts the polling limit. It cannot cancel an SDK call that
blocks forever; each platform adapter must meet its own transfer bound.

MSPM0 diagnostics and ESP32 acquisition reference this same source. Native testing
validates software boundaries; real transaction timing and cross-platform fixture
comparison require separate physical evidence.

## Controller data flow

The integrated application is
[`controller_ble_runtime`](../firmware/esp32/controller_ble_runtime/README.md).
The acquisition owner performs sequential X/Y ADS1115 reads. The digital owner
handles buttons/encoder and publishes ordered change batches plus a latest snapshot.
Calibration and motion logic convert samples into bounded motion. The BLE/report
owner is the sole HID submission path; callbacks do not perform I²C.

| Boundary | Mechanism | Failure behavior |
|---|---|---|
| Analog acquisition | Dedicated owner and fresh-sample state | Stale/failed acquisition prevents active motion |
| Digital edges | Bounded change queue and latest snapshot | Dropped/invalid/stale input enters recovery |
| Motion | Latest-state mailbox, bounded interval and delta | No replay of queued old motion |
| HID submission | Prepare/complete ownership and generation checks | Submission failure requires neutral/rearm |
| Settings | Validated record, explicit boot save gesture | Missing/invalid settings fail closed; no automatic erase |

These are implemented policies, not universal guarantees about radio delivery.
SDK submission success is distinct from a host receiving an event.

## Intentional input and recovery

Readiness requires the actual BLE state. The owner requests neutral before a fresh
intentional rearm. Disconnect, stale input and overflow clear pending motion state.
ENABLE gates joystick movement; mouse buttons and wheel are independent of that
movement gate. The default integrated firmware configuration returns without
activating GPIO, I²C, NVS or Bluetooth.

## Bench and host

The current Python host implements strict synthetic recipe validation, Decimal
verdict arithmetic and SQLite lifecycle tests. RUNNING is committed before
synthetic acquisition; a result is returned only after its terminal write.
Unknown reference uncertainty yields RETEST. Simulated reference values are never
hardware calibration.

The proposed bench wire format has literal vectors and a separate reference state
model. Its production parser/transport, real run storage, boot-identity guarantee
and integrated fixture remain unfinished. Do not use reference-model agreement as
proof that a production protocol exists.

See [contracts K0–K8](contracts.md) for detailed obligations.
