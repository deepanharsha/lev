# Getting started

This guide takes you from nothing to a working lev sketch. It assumes you can
upload a sketch to an ESP32 or ESP8266 board from the Arduino IDE; you do not
need to know anything about protocols.

> **Where lev is today.** The firmware library exists and is tested on a
> computer, but it has **not yet been run on a real board**, and the Android app
> is **not written yet**. Until the app exists you can build and flash the
> sketches below, but there is nothing to connect to. Treat this guide as the
> intended workflow; if a step fails on your board, please open an issue, because
> that is exactly what we need to learn.

## 1. What you need

* An **ESP32** or **ESP8266** board (not an Arduino Uno/Nano; see the README for why).
* The Arduino IDE with the ESP core for your board:
  * ESP32: "esp32 by Espressif Systems" in the Boards Manager.
  * ESP8266: "esp8266 by ESP8266 Community" in the Boards Manager.
* An Android phone (the app is Android-only for now).
* This library: download the repository as a ZIP and use *Sketch → Include
  Library → Add .ZIP Library*.

## 2. Your first sketch: a switch for the LED

Open *File → Examples → lev → 01_Blink* (or copy it from `examples/01_Blink`):

```cpp
#include <LEV.h>

Lev lev;
LevStreamTransport<HardwareSerial> usb(Serial);

LevToggle led(lev, "LED");

void setup() {
  Serial.begin(115200);
  levBindPin(led, LED_BUILTIN, true);
  lev.deviceName("Blink").token("1234").use(usb);
  if (!lev.begin()) while (true) delay(1000);
}

void loop() {
  lev.update();
}
```

What each part does:

| Line | Meaning |
|---|---|
| `Lev lev;` | The lev engine. Controls are declared against it. |
| `LevStreamTransport<HardwareSerial> usb(Serial);` | How the phone reaches the board: here, the USB cable. |
| `LevToggle led(lev, "LED");` | A switch called "LED". It appears on the phone automatically. |
| `levBindPin(led, LED_BUILTIN, true);` | Makes the switch drive a pin. `true` means the LED lights when the pin is LOW, which is the case on most ESP boards. If your LED works backwards, change it to `false`. |
| `.token("1234")` | The PIN the phone must send. Choose your own. |
| `lev.begin()` | Checks your setup. If it returns `false`, `lev.error()` says why. |
| `lev.update()` | Must run on every pass of `loop()`. Never block `loop()` with long `delay()` calls, or the phone will feel laggy. |

**Do not print debug text on `Serial` in this sketch.** The USB cable carries
lev's data, and your text would be mixed into it. Use `Serial1` or a different
transport while debugging.

## 3. Going wireless

Replace the USB line with a Wi-Fi access point (ESP32 and ESP8266):

```cpp
LevWifiAP wifi("Rover", "rover-1234");   // network name, passphrase (8 to 63 characters)
...
lev.deviceName("Rover").token("1234").use(wifi);
```

The board creates its own Wi-Fi network; the phone joins it, then the app
connects. See `examples/02_WifiRover`. Leaving the passphrase empty creates an
open network, which lev only allows if you also set a token.

Bluetooth Low Energy (ESP32, S3, C3, C6):

```cpp
#include <LevBle.h>
LevBle ble("Rover");
...
lev.token("1234").use(ble);
```

You can use more than one link at once (`.use(usb).use(wifi)`, at most two by
default). Only one phone can be connected at a time, whichever link it uses.

## 4. Adding more controls

Every control is one line. The full list, with the options of each, is in
[CONTROLS.md](CONTROLS.md), and `examples/03_AllControls` shows them all in one
sketch.

```cpp
LevSlider  speed(lev, "Speed", 0, 255, 128);   // label, min, max, start value
LevReadout battery(lev, "Battery", LEV_I16, "V");

void onSpeed(int v) { analogWrite(5, v); }

void setup() {
  speed.onChange(onSpeed);
  battery.decimals(2);
  ...
}

void loop() {
  lev.update();
  battery.set(readBatteryVolts());   // the phone updates by itself when the value changes
}
```

Two rules to remember:

1. **Declare controls at the top of the sketch** (globals), before `setup()`.
2. **Set options in `setup()`** and call `lev.begin()` after them. Controls you add
   later need `lev.schemaChanged()`, which makes the app ask the user to accept
   the new layout.

## 5. Safety: what happens when the phone disappears

Controls that must not stay "on" by accident, namely **hold buttons, D-pads,
joysticks and spring-return sliders**, are watched with a heartbeat. If the phone
stops answering (out of range, app closed, battery died) for about 0.6 seconds,
lev **releases them for you** and calls your callbacks with the "released"
value, so a motor stops without any extra code. Ordinary buttons, toggles and
plain sliders keep their value. If you need your own "emergency stop" actions,
register `lev.onDisconnect(myFunction)`.

## 6. Testing without the app: `lev_client.py`

`tools/lev_client.py` is a command-line stand-in for the phone app. It needs
Python 3 (and `pip install pyserial` for USB). With your board flashed:

```
python3 tools/lev_client.py --serial COM5 --pin 1234          # Windows; /dev/ttyUSB0 on Linux
python3 tools/lev_client.py --tcp 192.168.4.1 --pin 1234      # after joining the board's Wi-Fi
```

Then type `list` (shows the controls), `set light on`, `set pan 45`, `tap beep`,
`state`, `help`. Close the serial monitor first: only one program can use the port.

Without any board, `make test-client` runs the same client against `lev_sim`,
the real firmware library compiled for your computer
(`python3 tools/lev_client.py --exec build/lev_sim --pin 1234`). It is how the
library is tested end to end, and a good way to learn the commands.

Status: the simulator path is tested in CI; the USB and Wi-Fi paths have never
been tried against a real board.

## 7. Where to go next

* [CONTROLS.md](CONTROLS.md): every control and option.
* [TROUBLESHOOTING.md](TROUBLESHOOTING.md): when something does not work.
* [FIRMWARE_API.md](FIRMWARE_API.md): the design behind the library, for experts.
* [PROTOCOL.md](PROTOCOL.md): the wire protocol, if you want to write your own app or transport.
