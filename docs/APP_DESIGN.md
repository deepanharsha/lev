# Android app: design (draft)

Status: **design only, no app code yet.** Decisions marked *(decided)* were made
by the project owner; the rest are proposals to be challenged when
implementation starts.

## 1. Decisions

| Topic | Decision |
|---|---|
| Platform | Android only for now; iOS is far off, after a working Android release *(decided)* |
| Language / UI | Native Kotlin with Jetpack Compose *(decided: native Kotlin; Compose proposed)* |
| App id | `io.github.deepanharsha.lev`, fixed once published on Google Play *(decided)* |
| Display name | "lev - Universal MultiControl" |
| minSdk | 24 (Android 7.0), proposed: wide reach, and every transport below works there |
| Persistence | Nothing from a session is kept: no schema, no layout. Only logs the user saves *(decided)* |
| Licence | LGPL-2.1-or-later, like the library |

## 2. Structure

Four Gradle modules, so everything except the Android glue can be tested on a computer without a phone:

| Module | Contents | Android dependency |
|---|---|---|
| `:protocol` | Pure Kotlin/JVM: COBS, checksums, frame parser/builder, schema parser, session client state machine (handshake, ACK and retransmit, heartbeat, poll mode). | none |
| `:core` | Pure Kotlin/JVM: `Transport` interface, `DemoBoard` (demo mode), `SessionController` and `UiState` (the connection as plain data for the UI), user-facing error texts. | none |
| `:transport` | `Android `Transport` implementations: BLE, Wi-Fi TCP, Bluetooth SPP and USB Serial implementations. A transport is a byte pipe with `connect()`, `send()`, a flow of received bytes and a flow of connection state. | yes |
| `:app` | UI (Compose), ViewModels, layout editor, logging, permissions. | yes |

The **protocol module is tested against the same vectors as the firmware**:
`tools/levp_ref.py` will also export JSON, and the Kotlin tests load it, so the
phone side and the board side are checked against identical bytes. A simulated
board (the C++ core is small enough to be driven through a socket test harness)
can later test the whole stack without hardware.

Session logic lives in `:protocol` as a coroutine-based client:

```
Transport bytes -> CobsDecoder -> Frame -> SessionClient -> UI state (StateFlow)
UI events -> SessionClient -> Frame -> Transport
```

One `SessionClient` per connection, owned by a foreground service while a
session is active (so a held button keeps its heartbeat when the screen dims
and so the OS does not kill the connection).

## 3. Screens

1. **Connect.** Tabs for Bluetooth LE, Wi-Fi, USB (and Bluetooth Classic where
   supported). Lists nearby devices with their advertised name, and recent
   devices as a convenience (device name and PIN are remembered *only if the user
   chooses*; schemas never). Asks for the PIN, shows "connecting", errors in plain
   words ("Wrong PIN", "Another phone is connected", "Locked out for 30 s").
2. **Identity prompt.** After WELCOME and before accepting the schema, show device
   name, firmware version and id, and the control count, so the user knows what
   they connected to.
3. **Control surface.** Controls drawn from the schema, grouped by the board's
   groups and by type. Edit mode: drag, resize, rename on screen, hide; the
   arrangement is kept in memory only (positions are kept by id + type when the
   board pushes a new schema *(decided)*). Hold-type controls send the heartbeat
   while touched. A status bar shows link state, latency and the poll mode.
4. **Schema changed prompt.** Board pushes a new schema: accept (rebuild live) or
   reject (session ends, user may reconnect).
5. **Logs.** Only available if the board granted logging. The user picks which
   `loggable` values to record, sees a live chart, and exports CSV through the
   system share sheet. This is the one place data is written to storage.
6. **Settings / About.** Poll interval override (minimum 20 ms), theme, licences, link to docs.

## 4. Widgets

| Schema type | Widget |
|---|---|
| BUTTON | Tap |
| HOLD_BUTTON | Press-and-hold, sends heartbeat, releases on lift or lost touch |
| TOGGLE | Switch |
| SLIDER | Slider with the board's step and decimals; spring sliders snap back on release |
| DPAD | Four-way pad, optional diagonals |
| JOYSTICK | Circular pad, x and y in the board's range |
| READOUT | Number with unit; gauge if a range is given |
| LED | Lamp |

Every control is drawn from the schema only; unknown future types are drawn as a
labelled placeholder, never crash the app (the schema carries each entry's byte
length, so unknown entries can be skipped, see PROTOCOL.md 7).

## 5. Permissions per transport

Ask only at the moment the user picks that transport, with a one-line reason.

| Transport | Manifest permissions | Notes |
|---|---|---|
| BLE | Android 12+: `BLUETOOTH_SCAN` (declared `neverForLocation`), `BLUETOOTH_CONNECT`. Android 11 and older: `BLUETOOTH`, `BLUETOOTH_ADMIN` (`maxSdkVersion=30`), `ACCESS_FINE_LOCATION` (`maxSdkVersion=30`, needed by the OS for scanning) | Request MTU 247 and `CONNECTION_PRIORITY_HIGH` after connecting (PROTOCOL.md 14.3) |
| Bluetooth Classic SPP | same Bluetooth permissions | Pairing prompt comes from Android; ESP32 original only |
| Wi-Fi | `INTERNET` (needed for any socket), `ACCESS_WIFI_STATE`, `CHANGE_WIFI_STATE`, `ACCESS_NETWORK_STATE`; Android 13+: `NEARBY_WIFI_DEVICES` (`neverForLocation`) | Join the board's AP with `WifiNetworkSpecifier` and bind the socket to that network (the AP has no internet) |
| USB Serial | `<uses-feature android:name="android.hardware.usb.host" android:required="false"/>`; USB permission dialog from the OS | Library: usb-serial-for-android (MIT). Many boards reset when the port opens, so retry HELLO for ~10 s |

Features are declared `required="false"` so the app stays installable on phones
without BLE or USB host. No location, contacts, storage or camera permission is
requested beyond the table. This keeps the Play "Data safety" form simple (see
[PLAY_RELEASE.md](PLAY_RELEASE.md)).

## 6. Quality and testing

* Unit tests for `:protocol` (vectors, fuzzed decoder, session state machine against a scripted board).
* A **board simulator** (JVM) used in UI tests, so most of the app can be tested without hardware.
* Instrumented tests for permissions and transports on at least one real phone per transport before each release.
* Leak and lifecycle checks: the session survives rotation and ends cleanly on
  swipe-away, with the failsafe running on the board (it will, by heartbeat timeout).

## 7. Open questions

* Compose-only, or XML views for the layout editor's drag and resize? (Prototype first.)
* Foreground service type and notification text for the active session; Android 14 foreground-service type rules need checking.
* A "demo mode" with a built-in simulated board so Play reviewers and new users can see the app without hardware. Strongly recommended for store review.
* Accessibility: TalkBack labels for controls; large-touch-target mode.
