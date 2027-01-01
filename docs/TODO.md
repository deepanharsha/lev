# lev — TODO and known risks

A running list of deferred work and things to re-check, for future contributors
(and future us). Move items to issues once the repository has a tracker.

## Deferred past v1

- [ ] **Station-mode Wi-Fi** (ESP joins the home router): needs mDNS discovery
      (`lev-xxxx.local`) on Android and iOS, a way to provision router
      credentials (hardcoded or a setup page), and a plan for routers with client
      isolation. Likely API: `useWifiStation(ssid, pass)`. No protocol change.
- [ ] **WebSocket transport**, if browser or web clients are ever wanted.
- [ ] **Encryption at the lev layer.** Today the token is sent in clear
      (PROTOCOL.md section 16).
- [ ] **Multiple simultaneous controllers.**
- [ ] **Standard Arduino boards**: out of scope by decision; revisit only if
      the protocol core proves small enough.

## Decisions to revisit if they cause trouble

- [ ] **Layout kept by ID and type on schema accept.** Automatic IDs shift when a
      control is inserted mid-sketch, so a kept layout can attach to the wrong
      control. Mitigation so far: docs recommend explicit IDs for sketches that
      push schemas. If it bites, fall back to a full rebuild.
- [ ] **Open AP allowed when a token is set.** Check this does not confuse
      beginners, and consider a louder serial warning.
- [ ] **Logging denied by default.** Make sure the "how to enable logging" docs
      are easy to find.

## Verify during implementation

- [ ] **BLE + SPP together** need the Bluedroid stack; confirm against current
      ESP32 Arduino core versions and measure the RAM and flash cost. Also
      confirm the compile-time guard for NimBLE + SPP.
- [ ] **Both BLE backends** (NimBLE-Arduino and Bluedroid) behave identically
      for MTU, notify throttling and reconnects.
- [ ] **Footprint targets** (core RAM under about 1.5 KB, flash under about
      12 KB per transport) are estimates; measure on ESP8266 and ESP32 and
      adjust 6.1 of FIRMWARE_API.md.
- [ ] **ESP8266 UART FIFO** is 128 bytes; test USB Serial at 115200 with a busy
      `loop()` and document safe limits.
- [ ] **Auto-reset on serial open** (DTR/RTS) for common USB bridges: retry
      timing in PROTOCOL.md 14.5.
- [ ] **Provisional BLE UUIDs** become final when the spec is frozen at v1.0.
- [ ] **Android 10+ Wi-Fi binding** (`WifiNetworkSpecifier`) and iOS
      `NEHotspotConfiguration` flows, including the no-internet prompts.
- [ ] **SPP pairing UX**: the phone must be paired in system settings first;
      check how the pairing prompt looks across Android versions.

## Documentation to write

- [ ] Getting started (first button in 10 minutes)
- [ ] Firmware guide and cookbook (one page per control)
- [ ] App guide
- [ ] Troubleshooting and FAQ
- [ ] Transport details and porting guide
- [ ] Custom control types and frames
- [ ] CONTRIBUTING and code of conduct

## Code to write

- [x] Core codec (`src/core`): COBS, XOR-8/CRC-8, varint, frame writer and
      streaming reader, with host tests against the Python vectors, fuzzing and
      resync tests (`make test`)
- [x] Core session engine (`src/core/LevSession`): handshake, auth lockout,
      duplicate ACK handling, heartbeat watchdog and failsafe, update modes,
      schema push, chunking, logging permission, time sync; tested with a
      simulated app and fake clock (`make test`)
- [x] Control registry and schema writer (output matches the 92-byte blob in
      PROTOCOL.md 18.3 byte for byte, tested)
- [x] `Lev` facade (`src/LevMain.h`) and `LevTransport` interface, USB Serial/Stream
      transport; host-tested with a fake transport (`test/test_lev.cpp`).
- [x] Wi-Fi AP + TCP transport (`src/LevWifi.h`), only syntax-checked against
      stand-in headers (`make arduino-stubs`); never run on a real ESP. An open AP
      without a token is refused by `Lev::begin()`.
- [x] BLE: stack-independent logic (`src/LevBleLink.h`: RX ring, MTU-3 chunking,
      connection/MTU state) is host-tested. The two backends in `src/LevBle.h`
      (NimBLE-Arduino, Bluedroid) are **written from memory of the library APIs
      and have never been compiled**, not even against stubs. Expect fixes on
      first build. Known open points: NimBLE 1.x vs 2.x callback signatures (both
      provided), `getPeerDevices()`/`disconnect` in NimBLE, arduino-esp32 3.x
      changes to BLE classes, default `LEV-xxxx` name from the MAC, ring buffer
      is single-producer/single-consumer with `volatile` only (check on dual core).
- [x] Classic Bluetooth SPP transport (`src/LevSpp.h`), syntax-checked against a
      stand-in only; never run. Pairing prompt behaviour on phones is unverified.
      Not compiled against the real ESP cores yet (the sandbox has none).
- [x] `src/LEV.h` umbrella include, `levBindPin` / `levBindPwm` (`src/LevBind.h`),
      two examples, `library.properties`, `library.json`. All only syntax-checked
      against stand-in Arduino headers (`make arduino-stubs`); never built in the
      Arduino IDE or PlatformIO. Example 02 uses `analogWrite`, which arduino-esp32
      2.x lacks (3.x and ESP8266 have it).
- [ ] Servo helper (`bindServo`, depends on ESP32Servo vs Servo per core), default
      `uid` from the MAC, more examples (joystick, BLE, D-pad), Arduino Library
      Manager submission checks (`arduino-lint`).
- [ ] Library manifests (`library.properties`, `library.json`) and CI builds
- [ ] The mobile app (architecture not yet designed)

## Tooling notes

- [x] CI (`.github/workflows/ci.yml`) runs `make test`, `make embedded-flags`,
      `make check-vectors`, the Python self-test and a clang build. Not yet
      observed running on GitHub: check the Actions tab after the first push.
- [ ] Add PlatformIO targets and measure real flash/RAM on ESP8266 and ESP32
      (host object sizes are not representative).
- [ ] The sanitizer test build was verified with g++ 13 only; clang's sanitizer
      runtime was not installed in the dev sandbox (plain clang build passes).
- [ ] **Outbound retransmission.** The session never originates an ACK_REQ frame
      yet, so only duplicate handling for incoming frames exists. Needed once
      firmware sends custom frames with ACK_REQ (PROTOCOL.md 4.5).
- [x] SCHEMA_REQ is rate limited (`schemaReqMinMs`, default 1000 ms).
- [x] STATE batching and update policy (`period`, `min_interval`, INTERRUPT
      bypass, batch window) live in `LevRegistry::flush()`, with tests.
- [ ] **Registry.** Text readouts (vtype 5, strings) are not supported yet.
      `LevRegistry` is not thread-safe: on ESP32 with several tasks, call `set()`
      from the task that runs `update()`, or use the `setFromISR()` variants
      (single-word flag plus value; a torn multi-byte value is possible on
      8-bit-atomic assumptions, check on real hardware).
- [ ] **Spec 10.3 oddity.** A schema push runs the sketch's `onDisconnect` hook
      although the session continues. Implemented as written; reconsider if
      sketch authors find it surprising.

- [ ] `LEV_USE_STD_FUNCTION` (capturing lambdas as callbacks) is designed in FIRMWARE_API.md but not implemented.
- [x] `tools/lev_client.py` (CLI stand-in for the app) and `tools/lev_sim.cpp`; end-to-end test in CI (`make test-client`). Serial and TCP modes of the client are untested (no board, no pyserial here).
- [ ] Verification that needs real toolchains (not possible in the sandbox): 32-bit build (no `-m32` headers here), xtensa/ESP cores, QEMU, code size and RAM on a real chip, timing/latency on real radios. clang-tidy (analyzer + bugprone) is clean after one fix.
- [x] Android `:protocol` module (Kotlin): COBS, frames, schema parser, `LevClient`; ~330 checks incl. shared vectors and the real firmware via `build/lev_sim` (`make test-kotlin`). Gradle files are written but never run (no network here); the Android SDK is not available, so no Android code can be built in the sandbox.
- [x] Android `:core` module (Kotlin): `Transport` interface, `DemoBoard` (demo mode; schema checked byte-for-byte against the real firmware), `SessionController` + `UiState`; 64 checks (`make test-kotlin`). Still no Android code built here.
- [ ] UI mockup (browser) to agree on layout: connect screen, identity prompt, control surface (portrait and landscape gamepad), schema-push dialog, logs, demo mode.
- [ ] Android app: real transports (BLE, Wi-Fi, SPP, USB), foreground service, Compose UI (see docs/APP_DESIGN.md). Needs Android Studio; the maintainer has it installed.
- [ ] Android USB transport: after opening the port, release DTR/RTS, wait ~1.5 s, drop buffered input, then send HELLO and repeat it every 1.5 s until WELCOME (see TROUBLESHOOTING). Consider a leading 0x00 from the firmware before WELCOME.
- [ ] App "About" screen with the same no-warranty text, licence and the AI disclosure (also useful for Play review).
- [ ] Layout keeper: keep control positions by id + type across a schema push (decided, not yet written).
- [ ] **Beta release** of firmware + app together: see docs/BETA_PLAN.md.
