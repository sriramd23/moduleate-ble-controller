# Source and toolchain baseline

These pins are taken from the engineering source register and build records.
Vendor documents and SDK installations are not bundled.

| Source | Recorded revision / use |
|---|---|
| [TI ADS1115 datasheet](https://www.ti.com/lit/ds/symlink/ads1115.pdf) | SBAS444E, December 2024. §7.4.2 conversion modes; §7.5 I²C/sign conversion; Table 7-2 addresses; §8.1 register encodings |
| [LP-MSPM0G3507 guide](https://www.ti.com/lit/pdf/SLAU873) | SLAU873D, October 2024. Board/reference context; not proof of an arbitrary module's wiring |
| [TI MSPM0 SDK](https://github.com/TexasInstruments/mspm0-sdk/tree/20807db79aa17b49f87ab8ec87f6b6d63ee2cb32) | 2.11.00.07; recorded commit `20807db79aa17b49f87ab8ec87f6b6d63ee2cb32` |
| [ESP-IDF](https://github.com/espressif/esp-idf/tree/v5.5.5) | v5.5.5; ESP32-S3 target |
| Native Windows baseline | MSVC 19.51.36248, CMake 4.3.1-msvc1, Ninja 1.13.2; observed project environment, not an installer bundled here |
| Python baseline | 3.14.3; host/native-test tooling uses the standard library |

The original S01 datasheet SHA-256 is
`eefff4d412ce2dcd7e659f47238edc9b2fa02e5971f2625af730502033701834`.
The S02 guide SHA-256 is
`ae6f84c7610b1845213a4780e0f44ce8b934465b17b302edf289b2c9bc9ffdca`.
TI's symlink URLs can change; match the document revision before relying on section
numbers. Source comments cite the pinned document, not a moving web page.

CI action pins were resolved from official GitHub tags during publication preparation:
[checkout v6.0.2](https://github.com/actions/checkout/releases/tag/v6.0.2) and
[setup-python v6.1.0](https://github.com/actions/setup-python/releases/tag/v6.1.0).
These automation versions do not alter the embedded SDK selection.
