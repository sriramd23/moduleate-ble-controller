# Portable controller logic

SDK-independent C modules for axes/calibration, motion, button debounce, quadrature
decoding, settings encoding, HID packing and bounded report ownership.

The caller supplies explicit parameters and time. Native tests inject inputs;
they do not measure physical bounce, detents, ergonomics or radio latency.

Run `scripts\controller-native-build.bat` from the repository root.
See [architecture](../../../docs/architecture.md) and
[K7](../../../docs/contracts.md) for ownership and recovery boundaries.
