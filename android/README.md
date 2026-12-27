# lev Android app

Status: **only the protocol module exists.** The app itself (UI, transports,
foreground service) is not written yet; see [../docs/APP_DESIGN.md](../docs/APP_DESIGN.md).

| Path | What | Verified how |
|---|---|---|
| `protocol/` | Pure Kotlin/JVM: COBS, frames, schema parser, session client (`LevClient`) | `make test-kotlin` from the repository root |
| `settings.gradle.kts`, `protocol/build.gradle.kts` | Gradle build | **never run** (written offline) |

## Running the protocol tests

```
make test-kotlin
```

This builds the firmware simulator (`build/lev_sim`), compiles the module with the
Kotlin compiler that ships inside Gradle (so nothing is downloaded), and runs
about 330 checks: the shared test vectors from `tools/levp_ref.py`, COBS cases, a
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
