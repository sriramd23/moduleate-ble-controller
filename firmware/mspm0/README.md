# MSPM0 diagnostics

Bounded ADS1115 adapter and deliberately gated diagnostic programs for the
LP-MSPM0G3507. `include/` and `src/` separate adapter logic from the TI binding;
`target/` contains actual MCU entry points and historical compile-only scripts.

These diagnostics have recorded physical use. They do not implement the unfinished
production bench protocol or real host-run storage. Native tests are in
`tests/firmware/` from the repository root. Target scripts require the pinned TI
SDK/compiler paths described in the [build guide](../../docs/getting-started.md).

See [progress](../../docs/progress.md) before interpreting historical task comments.
