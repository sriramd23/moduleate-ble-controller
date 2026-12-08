<!-- onboarding-reconciliation-2026-11-14 -->
> Status clarification14November: read [PROJECT_STATE](../PROJECT_STATE.md) for
> current implementations. Contracts remain normative; early “not implemented”
> statements describe their original scope, not absence of later adapters/trials.
> No wire, driver, storage or controller API is changed by this clarification.

# Contracts for implementation agents

## K0 — Status and origin (active now)

Task states: READY, IN_PROGRESS, BLOCKED_INPUT, BLOCKED_HARDWARE,
READY_FOR_REVIEW, CHANGES_REQUIRED, ACCEPTED. An unassigned future task is PLANNED.
Only the orchestrator moves reviewed work to ACCEPTED. Task state is separate from
software-test outcome, DUT verdict, and qualification-case result.

Evidence origins: synthetic, native_test, hardware, human_observation. The host/moduleate simulation
ledger supports **synthetic only**; separate hardware/validation files now contain
real observations and captures. Those do not extend this simulation schema. A hardware record must eventually identify actual
unit, firmware build, shared driver source revision, fixture revision, recipe hash,
raw codes, measurement references/bounds and timing. Unknown identity cannot be
filled with the expected seller SKU or a randomly generated "device serial".

## K1 — Synthetic recipe version 1 (implemented)

Exactly four top-level fields: schema_version integer 1, origin string synthetic,
profile string bench-dc-sim-v1, channels list with exactly four distinct channel IDs
0..3. Every channel has exactly channel, reference_v, bound_v. Voltages are finite
decimal strings. References must be between 0 and 3.3 inclusive for this simulation
profile. Bound is a nonnegative decimal string or null. Duplicate JSON keys, extra
fields, missing values and booleans masquerading as integers are invalid.
Decimal syntax is optional minus, 1–6 integer digits (no redundant leading zero),
optional decimal point and 1–12 fractional digits; no exponent or whitespace. This
explicit simulation encoding bound keeps arithmetic within Decimal's precision and
rejects pathological numeric inputs. It is not an ADC resolution specification.

Canonicalization: sorted JSON object keys, compact separators, UTF-8, SHA-256.
Array order and decimal string spelling are preserved. Do not claim semantically
equivalent differently spelled recipes necessarily have the same hash.
The example's 0.010 V bounds are **invented synthetic test inputs**, explicitly chosen
for plumbing tests; they must never become meter bounds or fixture acceptance data.

## K2 — Coarse analog rule (implemented for supplied values)

L = 0.03 * abs(reference_v) + 0.020 V. PASS if abs(error)+B <= L;
FAIL if abs(error)-B > L; otherwise RETEST. Unknown B gives RETEST.
Invalid values are errors, not RETEST. Four-channel aggregate: any FAIL gives FAIL;
else any RETEST gives RETEST; else PASS. Exact boundary tests use independent numeric
examples. This rule is specified in moduleate.md section 5 and is not an ADS1115
datasheet accuracy test. Hardware bounds need their own justified worksheet.

## K3 — Simulation ledger version 1 (implemented)

SQLite application_id 0x4D415445, user_version 1. Store rejects foreign/versioned
databases it does not recognize. RUNNING is committed before observations; terminal
states are COMPLETED or ABORTED. Only four valid observations may complete a run.
Outcome is computed, never supplied by the caller. Wrong run IDs, repeated completion
or completion of ABORTED records are errors. Failed write cannot return PASS.
Recover changes only RUNNING to ABORTED and requires a stopped owning process.
Reports retain RUNNING records and do not repair them automatically.

Fields: run_id UUID, origin synthetic, state, canonical recipe_json and SHA-256,
framework_version, UTC start/end, observations_json, simulation_outcome, error.
There are deliberately no fictional firmware/driver/fixture identities. New real
storage must migrate or use a separate schema explicitly; don't rewrite historical
simulation rows. Current code has no serial parser, raw ADC code model, authentication,
multi-process orchestration, SQL tamper detection or power-failure qualification.

## K4 — Portable C driver (native subset accepted, 6 September review)

No SDK includes or dynamic allocation in driver/core. Core owns ADS register/config
semantics and conversion readiness; adapter owns actual I2C transactions, clock and
bounded cancellation. Fixture layer owns recovery/power cycling. Adopt fixed-width
types; document address units (7-bit), byte lengths, big-endian register order, signed
conversion interpretation, return statuses and output validity on error.

The initial API was implemented before its required review; the orchestrator has
now reviewed/corrected it against both consumer requirements before adapters exist.
See orchestrator-review-2026-09-06.md. Future breaking APIs must be proposed and
reviewed before dependent production code; no retrospective approval by an author. Initial scope: address 0x48, single-ended
channels, ±4.096 V, single-shot 128 SPS; controller later requires 860 SPS. Eight-rate
continuous-ready timing belongs to the complete bench qualification. Derive encodings
and stable-bit masks from the pinned ADS1115 datasheet, not memory.

Clock contract must choose width, units, maximum deadline horizon and rollover-safe
comparison. Adapter must return within transaction timeout; a driver timeout cannot
fix a blocking SDK call that never returns. Define requested-vs-observed timing and
clock error separately. Test readiness that arrives exactly at the deadline, wraps,
NACK, short transfer, stuck busy and valid identical successive DC samples.

### K4 accepted revision (D16/D17)

- Public header is driver/include/ads1115.h. Separate STOP-terminated write/read,
  complete write/read/now_us vtable, optional bounded non-reentrant yield. One
  acquisition owner holds the device across compound operations. No repeated-
  START primitive or internal locks. Adapter callbacks must return within bounds.
- ads1115_project_gain_check checks enum ranges and +/-4.096 V gain ONLY. It is
  not called implicitly and cannot validate the complete hardware profile.
  T04/T06 must enforce named mode/rate/address profiles and actual bring-up gates.
- Checked single-shot start requires current OS=1 and MODE=single-shot. ERR_BUSY
  performs no config write. Continuous->single transition is explicit stop plus
  bounded wait for idle; do not relabel a previous conversion as a new sample.
- Synchronous helper budget starts before checked start; final acceptance requires
  elapsed < timeout, including result transfer. Equality/late readiness/result is
  ERR_TIMEOUT; code is zero on failure. Transfer failures retain distinct status.
  Compound callbacks may overshoot return time; no claim this cancels blocking I/O.
- Status 9=ERR_POLL_LIMIT, 10=ERR_BUSY; 0..8 retained. Budget exhaustion with zero
  observed elapsed => ERR_CLOCK; nonzero elapsed => ERR_POLL_LIMIT. Finite guard
  is not a prompt wall-time safety mechanism. polls_out counts successful ready
  reads only, excluding preflight/failed reads; it is not a ready-edge timestamp.
- Full register enum is checked before narrowing; Conversion writes unsupported.
  Ideal integer voltage helper is arithmetic, not a calibration or accuracy claim.
- Production K6 uses cooperative steps and independent progress supervision;
  simply polling or invoking yield must not feed the watchdog. Physical timings
  and both platform adapter compiles remain unverified until T06/T11.

## K5 — MCU/host wire contract (T03A-R reviewed; state closure required)

7 September review: docs/orchestrator-review-T03A-2026-09-07.md is the required
correction decision record. Initial docs/protocol-v1.md is **not accepted**.
Current docs/protocol-v1.md is the revised proposal plus parent review fixes,
not the original 18-byte draft. See orchestrator-review-T03A-R-delivery-2026-09-07.md. Use T03A-R2 to close
multi-event state/cancellation/timeout evidence; T03B stays blocked. T03-ID lookup
and Luna's wire reference corrections are accepted bounded subsets only.
Review target preserves COBS/CRC parameters and 192-byte payload but adds explicit
reply correlation (20-byte header, 216-byte maximum wire frame), exact-byte
retransmission comparison, finite nonwrapping sessions, complete lifecycle and
counter transport. These are approved correction choices, not a released protocol.
P04 remains pending. Q18 is a real boot-source/guarantee gate, not an assumed UID.
RQ01–RQ08 are resolved by orchestrator-answers-T03A-R-2026-09-07.md (D27–D30).
Its exact response eligibility, admission-timeout full teardown, absent-epoch
local-only diagnosis, selftest cancellation and quiescent STATS rules refine this
correction target. Separate T06 diagnostic firmware cannot bypass normal RUN gates.

Do not send PC JSON to MCU by default. Design a bounded format with explicit protocol
version, message type, payload length, session/run/sequence identity, maximum frame,
byte order, integrity check, command response and reset handling. Propose exact values,
encoding/checksum coverage and independent literal vectors in T03A. Orchestrator
acceptance of docs/protocol-v1.md precedes T03B C/Python implementation and later
T04/T06 consumers; see dispatch-T03A-R-opus.md and dispatch-T03B-implementation.md. Specify recovery after noise, truncation, oversize, duplicate/out-of-
order frames, late replies, wrong sessions and reconnect. Test frame split at every
byte boundary and multiple frames in one receive chunk. No dynamic/unbounded MCU
buffer. Bound parser work and deadlines under hostile byte streams.

Host creates and commits a real RUNNING row before RUN is transmitted. No PASS without
fixture selftest, identities, supported recipe, all required channels/fresh samples,
valid references, matching final response and committed result. Transport timeouts
cannot retroactively turn into successful late completions. On restart, only runs
owned by a proven-dead prior session may be aborted; never abort a live parallel owner.

## K6 — Bench lifecycle (pending hardware implementation)

IDLE -> PRECHECK -> POWER_ON -> CONFIGURE -> SAMPLE -> FINISH; errors enter ABORT /
POWER_OFF. Manual-power v0/v1 has no fake power-control method. Reset/default OFF is
a circuit property required for protected v1.1. No network/cloud or GUI required.
Project timing targets from moduleate.md: transaction 20 ms, conversion 2/rate+10 ms,
heartbeat 1 s with abort after three missed beats, normal run <=30 s. These are
targets to verify; freezing their tick rounding and expiry boundaries is T03/T06 work.
Watchdog feed is tied to expected progress; waiting for an ADC must allow host-loss
detection. Polling does not satisfy ALERT F6/F7 qualification.

## K7 — Controller boundaries (normative; implementation status in PROJECT_STATE.md)

One shared C core, a distinct bounded ESP-IDF adapter. Acquisition task owns I2C;
report/connection owner owns HID submission. ISR/BLE callbacks never do I2C. Bounded
discrete queue plus latest-state mailbox; precise overflow rule and counter, no
replayed motion backlog. Neutral/reset/disconnect clear fractional movement and
pending wheel steps; reconnect emits neutral before intentional new action. Preserve
button release semantics, and do not promise delivery over a failed radio link.
Calibration, speed limits, debounce, detent mapping, pair/clear gestures and queue
capacities must be declared parameters with test evidence. SDK event readiness, not
a guessed delay, enables reports. 50 complete XY pairs/s target, 100 ms stale cutoff;
axis conversions are sequential. Persist only on explicit save; schema-check storage.
The final HID descriptor/report packing must have byte-level vectors and actual-host
verification. USB power with BLE data does not mean a cable-free device.

## K8 — Change and evidence policy

Every API/schema/config change states old/new behaviour, downstream owners, migration
and regression tests. Trace requirements in docs/implementation-plan.md to raw evidence.
Test results never imply statistical claims about untested devices. Preserve failures,
retests, dropped events and missing data. Do not widen limits after viewing results.
