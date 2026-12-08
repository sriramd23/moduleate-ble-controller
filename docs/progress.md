# Progress and evidence

Public review date: **8 December 2026**. This document reconciles saved project
records; it does not imply a new hardware session. Full raw recordings and private
engineering records are not distributed in this snapshot.

## Recorded milestones

| Date | Result | Evidence origin and limit |
|---|---|---|
| September 2026 | Portable ADS1115 driver and synthetic host foundations | Native/software tests; not DUT qualification |
| September–7 October | MSPM0 channel diagnostics and decoded I²C transactions | Recorded hardware observations/captures; no complete automated bench |
| 12 October | Bounded batch23 protocol-reference correction | Synthetic state/wire verification; full protocol review remains open |
| 13–20 October | Input logic, SDK adapters, sequential ADC acquisition and task integration | Native tests and target compiles, followed by bounded physical input trials |
| 20 October | Windows BLE movement, release-stop, three buttons, wheel and controlled restart/reconnect | Human observations plus recorded telemetry; smoke scope only |
| 22 October | Explicit settings save/read-back, restart/load and host regression | Bounded hardware trial; not power-loss endurance |
| 22–23 October | Counted host input and neutral-window trials | Partial qualification; caveats below |
| 23 October | Layout A native logical/mechanical draft | Save/reopen and 12-net/32-terminal comparison; no physical layout release |
| 14 November | Recorder lifetime repair | Software tests only; hands-off physical soak remains pending |
| 15 November | Fresh ESP-IDF v5.5.5 bench compile and 13/13 quick checks | Historical build/test record; no flash or physical trial |

## Qualification that can be credited

- **Mouse buttons:** reviewed records contain 100 complete host down/up pairs per
  LEFT/RIGHT/MIDDLE. Human count uncertainty in the final LEFT/RIGHT groups remains;
  received events alone cannot prove every physical actuation.
- **Wheel:** user-reported 100 detents in each direction matched 100 host wheel
  packets in each direction. Extra pauses prevent uniquely proving every 20-step
  segment. An earlier mismatch remains separate and excluded.
- **Neutral:** one 605.0121278-second host interval had no selected-device events,
  with human hands-off confirmation. The earlier 599.9949518-second trial is below
  the strict 600-second requirement and is not credited.

## Incomplete or invalid results remain incomplete

The ENABLE exercise was user-reported as 4 plus 96 cycles; live inspection saw
100 alternating pairs. The saved recording lacks MCU completion metadata and the
host END record. Its formal result remains **INCOMPLETE/INVALID**, not PASS and
not proof of a hardware defect. A separate short recording has insufficient
timing observations. No 500-observation formal latency result is established.

Repetitive/timing work was deferred while improving the physical controller.
Recorded smoke results do not establish radio-loss stress, 50 reconnect trials,
full fault coverage, two-hour mixed use or completed usability sessions.

The bench still needs real identity-bound transport/storage, justified reference
uncertainty, anomaly resolution, protected-power design and qualification. Earlier
A0 excursions and analyzer-loading correlation remain unresolved. Good later
readings do not erase those observations.

## How to interpret this repository

Tests with injected clocks, SDK shims or artificial serial data are **synthetic**
or **native_test** evidence. A target compile proves a build, not a physical trial.
Hardware claims above are historical summaries of retained private records.
The current source snapshot is not automatically the exact flashed October image.

Working-record sources used for this summary: `PROJECT_STATE.md` (14 November
reconciliation plus 15 November update), `review-2026-11-14-progress.md`,
`CONTROLLER-TEST-PAUSE-2026-10-23.md`, `FABLE-SESSION-2026-11-14.md`, and
`BUILD-CHECK-2026-11-15.md`. These identifiers describe provenance; the complete
private handoffs are not claimed to be included here.
