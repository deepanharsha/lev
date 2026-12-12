# LEV Firmware Library — API Design (DRAFT)

> **Status:** design proposal, nothing implemented. The project is called
> **lev — Universal MultiControl** (Arduino/PlatformIO library name `lev`); the
> C++ prefix `LEV` / `Lev*` is used below. Everything here must stay consistent
> with the [protocol spec](PROTOCOL.md); where this document needs the spec to
> change, it says so in [section 10](#10-spec-follow-ups).

**Audience:** this is the *design* document for contributors and expert users.
The beginner "Firmware guide" will be written from it once the API is settled.

## 1. Goals

1. **A working sketch in ~10 lines.** Declare controls, assign callbacks, call
   `begin()` and `update()`.
2. **No surprises for Arduino users.** Plain C++, no heap allocation in the hot
   path, no RTOS knowledge needed, `delay()` friendly where possible.
3. **Everything tunable.** Beginners never see the knobs; experts can change
   frame size, checksum mode, timeouts, transports, even the control model.
4. **ESP8266 first-class.** Anything that does not fit its RAM or lacks
   hardware (BLE) is compiled out, not stubbed with runtime errors.
5. **Portable core.** The protocol engine has no Arduino or ESP dependency, so
   it runs in host unit tests against the vectors from `tools/levp_ref.py`.

## 2. The 10-line sketch

```cpp
#include <LEV.h>

LEV lev("Blinky");
LevToggle led(lev, "LED");          // ID assigned automatically

void setup() {
  led.bindPin(LED_BUILTIN);         // toggle drives the pin, no callback needed
  lev.useWifiAP();                  // SSID "LEV-xxxx", port 7600
  lev.begin();
}

void loop() {
  lev.update();                     // non-blocking; call often
}
```

## 3. A realistic sketch

```cpp
#include <LEV.h>
#include <ESP32Servo.h>

LEV lev("Rover");

// explicit IDs keep control identity stable across firmware updates
LevHoldButton fwd (lev, 1, "Forward");
LevHoldButton back(lev, 2, "Back");
LevDPad       dpad(lev, 3, "Steer");
LevSlider     pan (lev, 4, "Pan", 0, 180, 90);        // min, max, initial
LevSlider     lift(lev, 5, "Lift", -100, 100, 0);
LevReadout    batt(lev, 10, "Battery", LEV_F32, "V");
LevLed        link(lev, 11, "Armed");

Servo panServo;

void stopAll() { setMotors(0, 0); }

void setup() {
  lev.setToken("4821");
  lev.useWifiAP("RoverNet", "supersecret");
  lev.useBLE();                                       // ESP32 / S3 / C3 / C6
  lev.useSerial(Serial, 115200);                      // USB

  fwd.onChange ([](bool down)  { setMotors(down ? 255 : 0, down ? 255 : 0); });
  back.onChange([](bool down)  { setMotors(down ? -255 : 0, down ? -255 : 0); });
  pan.onChange ([](int v)      { panServo.write(v); });
  lift.spring(0);                                     // spring-return slider, rest = 0
  lift.group("Arm");
  batt.loggable().period(1000);                       // push every second
  lev.onDisconnect(stopAll);                          // failsafe hook

  lev.begin();
}

void loop() {
  lev.update();
  batt.set(readBatteryVolts());                       // only sent when it changes
}
```

### 3.1 What the library does for you

* Builds the schema from the declarations (group names, flags, update policy)
  and streams it to the app on connect.
* Chooses sensible flags: HOLD_BUTTON/DPAD/JOYSTICK are DEADMAN, READOUT is
  READ_ONLY, buttons are EVENT_ONLY.
* Runs the heartbeat watchdog and calls your `onChange` callbacks with a
  synthetic release if the app goes silent.
* Applies range checks, duplicate suppression, ACKs and retransmit handling.

## 4. Public API sketch

### 4.1 The `LEV` object

```cpp
class LEV {
public:
  LEV(const char* deviceName);
  LEV(const char* deviceName, const LevConfig& cfg);

  // identity / security
  void setToken(const char* pin);            // 0–32 bytes; none = open mode (warns)

  // transports (call any combination before begin())
  void useWifiAP(const char* ssid = nullptr, const char* pass = nullptr, uint16_t port = 7600);
  void useBLE(const char* name = nullptr);
  void useSPP(const char* name = nullptr);               // ESP32 original only
  void useSerial(Stream& s, uint32_t baud = 115200);      // HardwareSerial, USB CDC…
  void useTransport(LevTransport& t);                      // custom (expert)

  // lifecycle
  bool begin();
  void update();                              // pump RX, watchdogs, flush TX
  void end();

  // state
  bool connected() const;
  LevTransportId activeTransport() const;
  uint16_t schemaRev() const;

  // hooks (plain function pointers; capture-less lambdas convert)
  void onConnect(void (*fn)());
  void onDisconnect(void (*fn)());            // failsafe: stop motors here
  void allowLogging(bool allow);              // default false: logging is denied
  void onLogRequest(bool (*fn)());            // decide per request (true = grant)
  void onCustomFrame(void (*fn)(uint8_t type, const uint8_t* data, uint8_t len));
  void onError(void (*fn)(uint8_t code));

  // schema changes at runtime
  void pushSchema();                          // after add/remove/hide; app is prompted
  bool sendCustomFrame(uint8_t type, const uint8_t* data, uint8_t len);

  // debugging
  void setDebug(Print& p);                    // keep OFF the LEV serial port
};
```

**Wi-Fi credentials** are plain strings in the sketch:

```cpp
lev.useWifiAP("RoverNet", "abc12345");   // SSID and WPA2 passphrase
lev.useWifiAP(nullptr, "abc12345");      // default SSID "LEV-xxxx", your passphrase
```

C++ has no named arguments, so a password-only call passes `nullptr` for the
SSID. The WPA2 passphrase must be 8–63 characters; a shorter one makes `begin()`
return `false` and print the reason to the debug stream. Omitting the passphrase
creates an **open** access point, which the library only allows if a PIN token is
set with `setToken()`. With neither, `begin()` returns `false` and prints a clear
message (so the shortest working Wi-Fi sketch is `setToken("1234")` plus
`useWifiAP()`).

### 4.2 Controls

Every control type shares a base (`LevControl`) with fluent configuration:

```cpp
ctrl.group("Drive")        // named group (otherwise auto-grouped by type)
    .loggable()            // LOGGABLE flag
    .interrupt()           // INTERRUPT flag
    .hidden()              // HIDDEN flag
    .period(ms)            // update policy: push at least this often
    .minInterval(ms);      // update policy: rate limit
```

| Class | Declaration | Read | Write |
|---|---|---|---|
| `LevButton` | `(lev, [id,] label)` | `isDown()` | — |
| `LevHoldButton` | `(lev, [id,] label)` | `isDown()` | — |
| `LevToggle` | `(lev, [id,] label)` | `isOn()` | `set(bool)` |
| `LevSlider` | `(lev, [id,] label, min, max, initial)` | `value()` | `set(int)` |
| `LevDPad` | `(lev, [id,] label)` | `up() down() left() right()` | — |
| `LevJoystick` | `(lev, [id,] label, range)` | `x() y()` | — |
| `LevReadout` | `(lev, [id,] label, type, unit)` | — | `set(int)`, `set(float)`, `setText(const char*)` |
| `LevLed` | `(lev, [id,] label)` | — | `set(uint8_t)` |

Extra configuration:

```cpp
slider.step(5).decimals(2);          // 0.05 steps, shown as value / 100
slider.spring(rest);                 // spring-return slider
joystick.spring();                   // returns to centre (default)
readout.range(0, 500).decimals(2);   // display hints
```

**Callbacks** (plain function pointers, optional context pointer):

```cpp
btn.onChange(void (*)(bool down));
btn.onPress(void (*)());             // convenience
btn.onRelease(void (*)());
slider.onChange(void (*)(int value));
dpad.onChange(void (*)(uint8_t mask));
joystick.onChange(void (*)(int x, int y));
```

Each also accepts a trailing `void* ctx` for class-based sketches. Callbacks
run from inside `lev.update()`, never from an interrupt or transport task, so
they may use normal Arduino calls.

**Polling instead of callbacks.** Every input also exposes its current value
(`slider.value()`, `fwd.isDown()`), which is how beginners can write the whole
sketch in `loop()` without a single callback.

**Helpers for beginners**

```cpp
toggle.bindPin(pin);                 // digitalWrite on change
button.bindPin(pin);                 // pin HIGH while pressed
slider.bindPwm(pin);                 // analogWrite(map(value))
slider.bindServo(servoObj);          // servo.write(value)
```

### 4.3 IDs and labels

* **Explicit:** `LevSlider pan(lev, 4, "Pan", …)`. Stable across firmware
  changes; use this for anything you want to survive edits.
* **Automatic:** omit the ID; the library assigns 1, 2, 3… in declaration order
  at `begin()`. Fine for one `.ino`; the docs warn that global constructor order
  across multiple files is unspecified, so use explicit IDs in multi-file
  projects.
* Both styles cost the same on the board (the ID is stored once per control and
  is one byte on the wire), so choose by convenience. Automatic IDs are the
  default.
* Duplicate IDs are detected at `begin()`; it returns `false` and prints the
  offender through the debug stream.

* **Labels** accept `const char*` or `F("…")`. On ESP8266 ordinary string
  literals live in RAM, so the docs recommend `F()` for labels, groups and units
  there; on ESP32 it makes no difference. The library stores only a pointer and a
  flash/RAM flag, never a copy.

### 4.4 Interrupt-driven pushes

```cpp
LevReadout endstop(lev, 20, "Endstop", LEV_BOOL);
endstop.interrupt();

void IRAM_ATTR onEndstop() { endstop.setFromISR(digitalRead(PIN)); }
```

`setFromISR()` only writes a volatile value and a dirty flag. The frame is built
and sent by the next `update()` (immediately, ahead of normal batching). On ESP32
you may call `lev.beginTask()` to run `update()` in its own FreeRTOS task for
sub-millisecond reaction; ESP8266 is loop-driven only.

### 4.5 Configuration (experts)

```cpp
struct LevConfig {
  uint16_t maxFrame        = 0;     // 0 = chip default (128 / 256)
  uint8_t  checksum        = 255;   // 255 = per-transport default (see below)
  uint16_t hbIntervalMs    = 200;
  uint8_t  hbMisses        = 3;
  uint16_t pollMinMs       = 20;
  uint8_t  maxAuthFailures = 3;
  uint16_t lockoutSeconds  = 30;
  uint16_t batchWindowMs   = 10;    // coalesce STATE changes
  bool     allowLogging    = false;  // opt in; logging is denied by default
  bool     sendTimestamps  = true;
};
```

Per-transport checksum default: Wi-Fi and BLE → none, USB Serial and SPP →
XOR-8. The values are announced in `WELCOME`, so the app follows automatically.

## 5. Architecture

```
 transports                      portable core (no Arduino includes)
┌────────────┐   bytes   ┌──────────────────────────────────────────────┐
│ WifiTcp    │──────────▶│ RX ring ▶ COBS decoder ▶ frame parser        │
│ BLE (NimBLE)│          │                │                              │
│ SPP        │◀──────────│                ▼                              │
│ Stream     │   bytes   │  Session state machine ◀▶ Control registry    │
│ custom     │           │  IDLE→AUTH→SCHEMA→READY    (schema, values)   │
└────────────┘           │                ▲                              │
                         │ StateBatcher ◀─┘ dirty flags, policies        │
                         │ frame writer ▶ COBS encoder ▶ TX ring        │
                         └──────────────────────────────────────────────┘
        arduino adapters: LevTransport implementations, millis(), gpio helpers
```

* **Core:** `LevFrame` (header, checksums), `LevCobs`, `LevSession`,
  `LevRegistry`, `LevSchemaWriter` (serialises the schema chunk by chunk, no
  full blob in RAM), `LevBatcher`. Written as plain C++11 with fixed buffers; a
  `LevPlatform` struct injects `millis()` so tests control time.
* **Transport interface** (small, so porting and custom transports are easy):

```cpp
class LevTransport {
public:
  virtual bool     begin() = 0;
  virtual int      available() = 0;
  virtual int      read() = 0;                       // -1 if none
  virtual size_t   write(const uint8_t* b, size_t n) = 0;
  virtual bool     connected() = 0;
  virtual void     disconnect() = 0;
  virtual uint8_t  defaultChecksum() const = 0;
  virtual uint16_t maxChunk() const { return 0; }    // e.g. BLE MTU - 3
};
```

* **Threading (ESP32):** BLE and Wi-Fi callbacks run in other tasks. They only
  push bytes into a lock-free single-producer ring; parsing and callbacks run in
  `update()`. No mutexes in user code.
* **Failsafe:** `LevSession` tracks the time of the last valid frame and the set
  of active DEADMAN controls. On timeout, disconnect, BYE or schema push it
  releases them (invoking the user's callbacks with `false`/`0`/`rest`) and then
  calls `onDisconnect`.
* **Schema:** controls register themselves with the `LEV` object in their
  constructors (a linked list of small structs holding pointers to flash string
  literals). `begin()` computes `schema_rev` by running the schema serialiser
  once through a hash; on connect it runs again, streaming chunks to the
  transport.

### 5.1 Session engine and its hooks (implemented)

`src/core/LevSession` implements the protocol side of the diagram above (frames,
handshake, auth and lockout, ACK and duplicate handling, heartbeat watchdog,
poll and broadcast modes, schema and snapshot streaming, logging permission, time
sync, custom frames). It has no idea what a "slider" is. Everything it needs from
the rest of the firmware is passed in one `LevHooks` struct of plain function
pointers, which the control registry and the Arduino adapters will fill in:

| Hook | Provided by |
|---|---|
| `millis`, `write`, `closeLink` | transport adapter |
| `schemaRev`, `schemaSize`, `schemaRead` | schema writer (streams the schema from the registry) |
| `controlValueLen`, `applyEvent` | registry (event dispatch, range checks, callbacks) |
| `stateFill` | registry (full snapshot, resumable, respects the frame size) |
| `deadmanActive`, `releaseDeadman` | registry (held buttons, sticks, spring sliders) |
| `logPermission`, `onConnect`, `onDisconnect`, `customFrame` | sketch hooks |

A `LevShared` struct carries the lockout counter and the one-session-at-a-time
flag across transports. The layers above call `sendState()` for change pushes
(which must respect `pollMode()`), `pushSchema()` after a schema change and
`close()` to end a session. Because the engine only sees these hooks, the whole
protocol is tested on a PC with a fake clock and a simulated app
(`test/test_session.cpp`), including a byte-for-byte match with the Python
reference for the handshake.

## 6. Memory budget

| Item | Approx. size |
|---|---|
| `LevControl` (everything: id, type, flags, label ptr, group, policy, dirty, last-sent, value, parameters, callback) | ~60 B estimated on a 32-bit MCU (96 B measured on a 64-bit host) |
| 50 controls | ~3 KB |
| RX and TX buffers (ESP8266, `max_frame` 128) | 128 B + 130 B |
| Session state | < 100 B |

Heap use: none after `begin()`. Wi-Fi, BLE and `String` internals of the
underlying Arduino cores aside, the library never allocates in `update()`.

### 6.1 Footprint tuning

Because board storage is the priority, the defaults are lean and everything
optional can be compiled out. Features removed this way are also dropped from the
`caps` field in `WELCOME`, so the app adapts automatically.

| Macro | Effect |
|---|---|
| `LEV_MAX_CONTROLS` (default 32) | Static capacity of registry and dirty flags |
| `LEV_MAX_FRAME` | Fixes RX/TX buffer sizes at compile time (default 128 on ESP8266, 256 on ESP32) |
| `LEV_NO_CRC8` | Drops CRC-8 (no lookup table or bit loop) |
| `LEV_NO_TIMESTAMPS` | No `TS` flag and no time sync |
| `LEV_NO_LOGGING` | No `LOG_*` messages; `caps.bit0` cleared |
| `LEV_NO_SCHEMA_PUSH` | No runtime schema changes |
| `LEV_NO_CUSTOM_FRAMES` | No `0x80–0x9F` hook |
| `LEV_USE_STD_FUNCTION` | Opt in to `std::function` callbacks (captures allowed, more RAM) |

Design rules that keep the size down: no virtual functions in controls (a type
tag and `switch` instead; only `LevTransport` is virtual), packed flag bytes, one
value slot and one callback pointer per control, no heap allocation, schema
serialised on the fly rather than stored. Initial targets, to be measured once
implemented: core RAM under about 1.5 KB plus about 60 bytes per control (measured on real
boards later),
and core flash under about 12 KB with one transport.

## 7. Platform conditionals

| Feature | Guard |
|---|---|
| `useBLE()` | `CONFIG_BT_ENABLED`; backend chosen as in 7.1 |
| `useSPP()` | `CONFIG_BT_CLASSIC_ENABLED` (original ESP32 only) |
| `useWifiAP()` | `ESP8266` or `ESP32` Wi-Fi |
| `beginTask()` | `ESP32` |
| `IRAM_ATTR` helpers | both (`ICACHE_RAM_ATTR` on ESP8266) |

On a chip without a feature the call fails at **compile time** with a clear
`#error`, rather than silently doing nothing (for example `useBLE()` on an
ESP8266).

### 7.1 BLE backends

`BleTransport` talks to a tiny internal backend interface, with two
implementations so developers are not forced onto one stack:

| Backend | Selected when | Notes |
|---|---|---|
| NimBLE-Arduino | `__has_include(<NimBLEDevice.h>)`, or `LEV_BLE_BACKEND=LEV_BLE_NIMBLE` | Smaller RAM and flash; recommended |
| Bluedroid (built-in ESP32 BLE library) | otherwise, or `LEV_BLE_BACKEND=LEV_BLE_BLUEDROID` | Default if NimBLE is not installed |

Only one is used per build. The wire behaviour is identical. **Caveat to
verify during implementation:** Classic Bluetooth SPP (`useSPP()`) needs the
Bluedroid stack, so BLE + SPP together only work with the Bluedroid backend; a
NimBLE build cannot offer SPP, and the library will raise a compile-time
`#error` for that combination.

## 8. Repository layout

```
library.properties            Arduino library manifest
library.json                  PlatformIO manifest
src/LEV.h                     single public include
src/core/                     portable engine (frame, cobs, session, registry…)
src/controls/                 LevSlider, LevToggle, …
src/transports/               WifiTcp, Spp, Stream
src/transports/ble/           BleTransport, NimBLE and Bluedroid backends
src/platform/                 ESP8266 / ESP32 glue
examples/
  01_Blink/
  02_ServoSlider/
  03_RoverDrive/
  04_SensorDashboard/         readouts + logging permission
  05_CustomTransport/
test/                         host-side unit tests (PlatformIO native, Unity)
tools/levp_ref.py             reference codec, produces the shared test vectors
docs/
```

Testing plan:
* Host unit tests for COBS, checksums, frame parsing and the session state
  machine, using vectors exported from `tools/levp_ref.py` (the script gets a
  `--json` export mode for this).
* Fuzz the frame parser with random bytes: no crash, no overrun, always
  resyncs.
* Hardware smoke tests on ESP8266, ESP32, ESP32-S3 and C3 (one per transport)
  before each release.
* CI: build every example for each supported board in PlatformIO.

## 9. Documentation plan tied to the API

* **Getting started:** the 10-line sketch, flash, connect, press a button.
* **Cookbook:** one page per control, with sketch, wiring and app screenshot.
* **Reference:** generated from header comments (Doxygen).
* **Expert pages:** `LevConfig`, custom transports, custom control types and
  frames, running the core on the host.
* Every public function gets a one-line example in the header comment; docs are
  generated from those, so they cannot drift.

## 10. Spec follow-ups

Designing the library showed three places where the spec should change (1 and 2
are now applied to `PROTOCOL.md`; 3 is wording only):

1. **Section 15 (schema storage).** It says the schema is a `const` blob built
   at compile time. With the declaration style above it is generated on the fly
   from the control registry, and `schema_rev` is a hash computed at `begin()`.
   Same wire format, different storage; the spec text should say so.
2. **No reset on connect (corrected).** An earlier draft said the library
   resets every control to its initial value when a session starts. That is wrong
   for a source-of-truth design (a servo would jump when the app connects). Values
   persist in firmware; the first `STATE` snapshot reports the current values, and
   held controls are at rest because the failsafe already ran. `PROTOCOL.md` 6.5
   says so.
3. **Logging default:** denied. A sketch enables it with `allowLogging = true`
   (config) or `lev.allowLogging(true)`, or decides per request in the
   `onLogRequest` hook. No wire change.

## 11. Decisions and open items

**Decided**

1. Name: **lev — Universal MultiControl**; library name `lev`, C++ prefix `LEV`.
2. Wi-Fi passphrase is passed as a plain string in `useWifiAP()`.
3. Automatic and explicit IDs both supported (identical cost); storage kept
   small through the footprint rules in 6.1.
4. BLE works with NimBLE-Arduino and with the default Bluedroid stack.
5. Callbacks are plain function pointers plus an optional context pointer;
   `std::function` is opt-in.
6. Logging is denied by default; the sketch opts in.
7. BLE + SPP in one build is Bluedroid-only (accepted; SPP needs system pairing).
8. An open access point requires a PIN token; with neither, `begin()` fails.

**Still open**

None at the design level. Verification items and deferred work are in
[TODO.md](TODO.md).
