# lev — Universal MultiControl

lev is a configurable mobile control system for **ESP32 and ESP8266** microcontrollers.

> Disclosure: **lev is made with the support of AI to improve user experience.**  
> Partial Usage of AI Coding enables the UI and UX to be better and documentation to be more extensive. It also enables faster development.

It's simple. It's a library on the firmware on your Microcontroller. The firmware communicates with a mobile app, which can take control of the device.  
It currently uses Bluetooth Classic/BLE/Wi-Fi or USB Serial.
lev is meant to be a lightweight, beginner friendly tool as well as a maximum performance, readily adaptable tool for advanced developers.

Your firmware declares what it can do (buttons, sliders, D-pads, readouts…). The
phone app draws those controls automatically, you arrange them however you like,
and drive your project over **Wi-Fi, Bluetooth, or USB Serial**, all through one
small binary protocol.

> **Status:** early development. The protocol spec is drafted and the firmware
> library is written and tested on a computer, and has been run on real
> boards.The Android app is drafted. Standard Arduino boards
> are out of scope.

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

**Tested on real hardware so far:** ESP32-WROOM-32 (board "ESP32 Dev Module", Arduino IDE 2.3.7)
over USB Serial with `tools/lev_client.py`, using `examples/04_Ultrasonic` (January 2027, by the
maintainer). Everything else in the table is written but **not yet tested on a real board**:
Wi-Fi, BLE, Classic Bluetooth, ESP8266 and the S2/S3/C3/C6 variants. Reports are welcome.  

> If you want to test on your hardware, clone the repository and upload one of the examples included using Arduino IDE.  
> you can report by opening an issue - even if no problems exist.

The app targets Android first;   
iOS is planned (long term) for Wi-Fi and BLE UART (no Classic
Bluetooth Serial or USB Serial support on iOS).

## Documentation

lev is meant to be usable by beginners and bendable by experts, so the docs come
in two tracks.

| Track | Document | State |
|---|---|---|
| Everyone | This README | draft |
| Expert | [Protocol specification](docs/PROTOCOL.md) | **draft** |
| Expert | [Reference codec and test vectors](tools/levp_ref.py) | **draft** |
| Beginner | [Getting started](docs/GETTING_STARTED.md) | **draft** |
| Contributor / expert | [Firmware library API design](docs/FIRMWARE_API.md) | **draft** |
| Beginner | [Controls cookbook](docs/CONTROLS.md) and [examples](examples) | **draft** |
| Beginner | App guide | planned |
| Contributor | [Beta release plan](docs/BETA_PLAN.md) and [Android module](android/README.md) | **draft** |
| Contributor | [Android app design](docs/APP_DESIGN.md) and [Play release checklist](docs/PLAY_RELEASE.md) | **draft** |
| Beginner | [Troubleshooting and FAQ](docs/TROUBLESHOOTING.md) | **draft** |
| Expert | Transport details and porting guide | planned |
| Expert | Custom control types and frames | planned |
| Contributors | [TODO and known risks](docs/TODO.md) | **draft** |
| Contributors | [CONTRIBUTING](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md), [security](SECURITY.md), [releasing](docs/RELEASING.md), [changelog](CHANGELOG.md) | **draft** |

## Development

The portable core in `src/core` builds and tests on any computer with a C++11
compiler and Python 3:

```
make test             # unit, fuzz and mutation tests under ASan + UBSan
make check-vectors    # committed test vectors match tools/levp_ref.py
make embedded-flags   # compiles the core with -fno-exceptions -fno-rtti -Os
make arduino-stubs    # syntax-checks Arduino-only headers and examples
```

`tools/levp_ref.py` is the reference codec. It generates `test/vectors.inc`, so
the C++ and Python implementations are checked against the same bytes.

## Questions

1. **Why not Arduino Boards?**  
Ans: Arduino boards (like the UNO and Nano) do not support wireless protocols out of the box, and usually require a seperate bluetooth/wifi module to communicate wirelessly.
      You may say, "well at least it can be compatible with the modules". Not really, the basic Arduino Boards like the UNO or nano have far less computing power than ESP32 boards.
   We reccommend the ESP32-WROOM32 boards which are dirt cheap if you find them in the right place, the boards need not be original. If you can afford it, go for the S3. As the S3 has far more RAM and flash, which will give you a lot of overhead while running lev.

2. **How much space does lev use?**  
Ans: It depends on your use case and how many libraries you import into the code. lev is a pretty heavy library.  
      For the Ultrasonic Example, the sketch uses 898.291KB (68% with Default 4MB with spiffs out of 1.31MB) and the global variables use 46KB of dynamic memory (14% out of 327.6KB).  
      Note: as compiled for the ESP32 Dev Module in Arduino IDE. Partition type: Default 4MB with spiffs (1.2MB APP/1.5MB SPIFFS)



## No warranty

**lev is provided "AS IS", with NO WARRANTY of any kind**, express or implied,
including merchantability, fitness for a particular purpose and non-infringement.
You use it at your own risk. The authors and contributors are not liable for any
damage, injury or loss arising from its use. This is the plain-words version of the
disclaimer in the [license](#license) below; the license text is what governs.

lev is a hobby-grade remote control. It has a heartbeat failsafe for held controls, but
that is **not a safety system**. Do not rely on it to stop anything that can hurt
someone or something: motors, heaters, mains switching, vehicles, drones, locks.
Add your own hardware safeguards (emergency stop, current limits, timeouts in your
own code), and test with the wheels off the ground first.

## License

### Software:

#####  lev, the universal configurable portable controller software  
### Copyright (C) 2026-2027  M Harsha Deepan  
#### This library is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser General Public License as published by the Free Software Foundation; either version 2.1 of the License, or (at your option) any later version.  
#### This library is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public License for more details.  
#### You should have received a copy of the GNU Lesser General Public License along with this library; if not, write to the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA

For any queries or permissions beyond the scope of this license, you can contact me by [e-Mail](mailto:harshadeepan11@gmail.com).

[**View the GNU Lesser General Public License, Version 2.1**](https://github.com/deepanharsha/lev/blob/0ae15575bff446d95323c1d4a6a0ce65b6088532/LICENSE) included in this library.  
  
[**View the GNU Lesser General Public License, version 2.1**](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.en.html#SEC1) at gnu.org

### Documentation:
(`docs/`) is licensed under **CC BY-SA 4.0**:  
<a href="https://github.com/deepanharsha/lev/tree/6d9ab2a83ae14fb0f5d1c23e604581c250125b65/docs">lev Documentation</a> © 2026-2027 by <a href="https://github.com/deepanharsha">M Harsha Deepan</a> is licensed under <a href="https://creativecommons.org/licenses/by-sa/4.0/">CC BY-SA 4.0</a>


Made with ❤️ by Harsha Deepan.
