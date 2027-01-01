# lev Android app

Status: **the protocol and session logic exist and are tested.** The app itself (UI,
real transports, foreground service) is not written yet; see
[../docs/APP_DESIGN.md](../docs/APP_DESIGN.md).

| Path | What | Verified how |
|---|---|---|
| `protocol/` | Pure Kotlin/JVM: COBS, frames, schema parser, session client (`LevClient`) | `make test-kotlin` from the repository root |
| `core/` | Pure Kotlin/JVM: the `Transport` interface, `DemoBoard` (a simulated board that speaks real LEVP, for demo mode), `SessionController` (turns a connection into `UiState` for the UI) | `make test-kotlin` |
| `settings.gradle.kts`, `*/build.gradle.kts` | Gradle build | **never run** (written offline) |

## Running the protocol tests

```
make test-kotlin
```

This builds the firmware simulator (`build/lev_sim`), compiles the module with the
Kotlin compiler that ships inside Gradle (so nothing is downloaded), and runs
about 400 checks (331 in `:protocol`, 64 in `:core`): the shared test vectors from `tools/levp_ref.py`, COBS cases, a
schema parser fed truncated input, a fuzzed decoder, the session client against
a scripted board (retransmission, one-ACK-at-a-time, heartbeat, refusals), and
finally the client talking to the real firmware code through a pipe.

If your Gradle lives somewhere unusual: `make test-kotlin KOTLIN_LIB=/path/to/gradle/lib`.

## The `LevClient` in one minute

```kotlin
val client = LevClient(pin = "1234".toByteArray(), listener = myListener, write = { bytes -> transport.send(bytes) })
client.start(now)                    // sends HELLO
transport.onReceive { client.onBytes(it, now()) }
ticker { client.tick(now()) }        // every ~20 ms: retransmits, heartbeats, timeouts
// in myListener.onSchema(...): show the controls, then
client.acceptSchema(now())
client.sendEvent(2, Value.Int(45), now())
```

It does no I/O, threading or timing of its own, which is what makes it testable.
Call it from a single thread.

## Demo mode and the session controller

`DemoBoard` is a `Transport` that plays the firmware's side: PIN check, WELCOME,
the rover schema (byte-identical to what the real firmware sends, checked by a test
against `build/lev_sim`), ACKs, state pushes, poll mode, the heartbeat failsafe and a
schema push on demand. The app's "Try demo" button connects to it, so Play reviewers and
first-time users can see every control without an ESP32.

```kotlin
val ctrl = SessionController(pin = "", clock = System::currentTimeMillis, onState = { ui -> render(ui) })
ctrl.connect(DemoBoard())          // or a BLE / Wi-Fi / USB transport
ticker(20 ms) { ctrl.tick() }
// render(ui): ui.phase CONFIRM_DEVICE -> show ui.welcome and ui.schema, then ctrl.accept()
ctrl.setValue(2, Value.Int(120))   // values are clamped to what the board declared
ctrl.press(1); ctrl.release(1)     // hold buttons; the controller sends the heartbeat
```

Everything in `UiState` is plain data, so the Compose screens only draw it.
