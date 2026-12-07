# lev — Universal MultiControl

A configurable mobile control system for **ESP32 and ESP8266** microcontrollers.

Your firmware declares what it can do (buttons, sliders, D-pads, readouts…). The
phone app draws those controls automatically, you arrange them however you like,
and drive your project over **Wi-Fi, Bluetooth, or USB Serial**, all through one
small binary protocol.

> **Status:** early design. The protocol spec is drafted; firmware library and
> app are not written yet. Standard Arduino boards are out of scope.

## How it works

1. You describe your controls in your sketch.
2. On connection the microcontroller sends that description (the *schema*) to the app.
3. The app renders it and lets you arrange the controls during the session.
4. Button presses, slider moves and sensor values flow both ways.
5. When you close the app, the layout is thrown away. The microcontroller is the
   source of truth, so nothing goes stale after you reflash it. Only logs you
   choose to save are kept.

## Supported hardware

| Chip | Wi-Fi | BLE | Bluetooth Classic | USB Serial |
|---|:-:|:-:|:-:|:-:|
| ESP8266 | ✅ | — | — | ✅ |
| ESP32 | ✅ | ✅ | ✅ | ✅ |
| ESP32-S2 | ✅ | — | — | ✅ |
| ESP32-S3 / C3 / C6 | ✅ | ✅ | — | ✅ |

The app targets Android first; iOS is planned for Wi-Fi and BLE (no Classic
Bluetooth or USB Serial on iOS).

## Documentation

lev is meant to be usable by beginners and bendable by experts, so the docs come
in two tracks.

| Track | Document | State |
|---|---|---|
| Everyone | This README | draft |
| Expert | [Protocol specification](docs/PROTOCOL.md) | **draft** |
| Expert | [Reference codec and test vectors](tools/levp_ref.py) | **draft** |
| Beginner | Getting started (first blink in 10 minutes) | planned |
| Contributor / expert | [Firmware library API design](docs/FIRMWARE_API.md) | **draft** |
| Beginner | Firmware guide, with copy-paste sketches | planned |
| Beginner | App guide | planned |
| Beginner | Troubleshooting and FAQ | planned |
| Expert | Transport details and porting guide | planned |
| Expert | Custom control types and frames | planned |
| Contributors | [TODO and known risks](docs/TODO.md) | **draft** |
| Contributors | CONTRIBUTING and code of conduct | planned |

## Development

The portable core in `src/core` builds and tests on any computer with a C++11
compiler and Python 3:

```
make test             # unit, fuzz and mutation tests under ASan + UBSan
make check-vectors    # committed test vectors match tools/levp_ref.py
make embedded-flags   # compiles the core with -fno-exceptions -fno-rtti -Os
```

`tools/levp_ref.py` is the reference codec. It generates `test/vectors.inc`, so
the C++ and Python implementations are checked against the same bytes.

## License

Code in this repository is licensed under the **GNU Lesser General Public
License, version 2.1**, the same family of terms used by the Arduino and ESP
cores, so you can link the library into your own sketches. The documentation
(`docs/`) is licensed under **CC BY-SA 4.0**.

Made by: Harsha Deepan
