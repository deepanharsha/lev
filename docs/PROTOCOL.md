# LEV Protocol (LEVP) — Version 1.0 (DRAFT)

> **Status:** draft for review. Nothing here is implemented yet except the
> reference codec in [`tools/levp_ref.py`](../tools/levp_ref.py), which generates
> every hex example in this document. Remaining open questions are
> in [section 20](#20-decisions-and-open-items).

LEVP is the single wire protocol used by **lev** between an ESP32 / ESP8266
microcontroller and the mobile app. The same bytes travel over Wi-Fi (TCP),
Bluetooth (BLE or Classic SPP) and USB Serial, so one parser works everywhere.

**Reading guide**

| You are… | Read |
|---|---|
| Curious about how it works | Sections 1–3, 18 |
| Writing sketches with the lev firmware library | Sections 1, 7 (control types), 9, 10; the firmware guide (planned) |
| Implementing the app or porting to a new transport | Everything; section 19 is your checklist |
| Debugging with a serial monitor | Sections 4, 18 |

The key words MUST, SHOULD and MAY are used as in RFC 2119.

---

## 1. Design goals

1. **One format, every transport.** A byte stream in, frames out. Nothing in the
   frame depends on whether it came from TCP, BLE or a UART.
2. **Cheap on the microcontroller.** No heap allocation, no floating point
   requirement, no JSON. Parsing is a state machine over a single small buffer.
3. **The firmware is the source of truth.** The app owns no knowledge of what a
   device can do; it learns everything from the schema on every connection.
4. **Safe by default.** Held controls release themselves if the app goes quiet.
5. **Compact.** A button press is 8 bytes on the wire.
6. **Extensible without breaking.** Length-prefixed control definitions let old
   apps skip control types they do not know.
7. **App-side compatibility.** The microcontroller speaks exactly one protocol
   version. The app is the one that adapts (section 6.3).

Non-goals for v1: encryption at the LEV layer, multiple simultaneous controllers,
persistent layouts, station-mode (joining a home router) Wi-Fi, Arduino-class
boards.

## 2. Conventions

* **Byte order:** little-endian (native on ESP32 and ESP8266) for all multi-byte
  integers.
* **Types:** `u8 u16 u32` unsigned, `i8 i16 i32` two's complement, `f32` IEEE-754.
* **`varint`:** unsigned LEB128, limited to 14 bits in v1 (0–16383).
  Values 0–127 take one byte; 128–16383 take two (low 7 bits first, high bit set
  on the first byte). Used for control IDs so a typical ID costs one byte.
* **`str`:** `u8 length` followed by that many UTF-8 bytes. No terminator.
  Labels SHOULD stay under 24 bytes; the hard limit is 255.
* **Hex in examples** is space-separated uppercase bytes.

## 3. Layers

```
 app UI  ⇄  control model (schema, values)
              ⇄  LEVP messages        (sections 5–13)
                   ⇄  LEVP frames      (section 4: header, flags, checksum)
                        ⇄  COBS byte-stuffing, 0x00 delimiter
                             ⇄  byte stream: TCP | BLE notify/write | SPP | UART
```

Only the bottom box changes per transport (section 14).

---

## 4. Framing

### 4.1 Wire format

Each frame is a *payload* encoded with
[COBS](https://en.wikipedia.org/wiki/Consistent_Overhead_Byte_Stuffing)
(Consistent Overhead Byte Stuffing) and terminated by a single `0x00` byte.

```
wire  =  COBS( payload )  0x00
```

COBS guarantees the encoded bytes contain no `0x00`, so **`0x00` always means
"end of frame"**. This gives cheap resynchronisation after noise, partial
writes, or a mid-stream connect: discard everything up to the next `0x00` and
you are aligned again. Overhead is 1 byte per frame plus at most 1 byte per 254
payload bytes.

A sender SHOULD emit one lone `0x00` before its first frame on a new connection
to flush any garbage the receiver may be holding. Receivers MUST ignore empty
frames (two consecutive `0x00`).

### 4.2 Payload layout

```
offset  size  field
0       1     TYPE     message type (section 5)
1       1     FLAGS    see below
2       1     SEQ      sender's frame counter
3       4     TS       only if FLAGS.TS = 1: sender's millis(), u32
…       n     BODY     type-specific
last    1     CHK      only if FLAGS.CHK ≠ 0
```

**FLAGS**

| Bits | Name | Meaning |
|---|---|---|
| 0–1 | CHK | Checksum mode: `0` none, `1` XOR-8, `2` CRC-8, `3` invalid |
| 2 | ACK_REQ | Receiver MUST answer with `ACK` (section 4.5) |
| 3 | MORE | This message continues in the next frame of the same TYPE |
| 4 | TS | A 4-byte timestamp follows SEQ |
| 5–7 | — | Reserved, MUST be 0. Receivers MUST drop frames with these set |

The header is therefore 3 bytes (7 with a timestamp), plus 1 for a checksum.

### 4.3 Checksum

Per your constraint (limited hardware), the checksum is **optional and chosen by
the microcontroller** in the handshake (`WELCOME.chk_mode`).

| Mode | Algorithm | Cost | Use when |
|---|---|---|---|
| 0 NONE | — | zero | Wi-Fi/TCP and BLE, which already protect the link layer |
| 1 XOR-8 | XOR of every payload byte before CHK | one `^=` per byte | **Default recommendation**: USB serial, SPP; catches most single-byte corruption |
| 2 CRC-8 | CRC-8/SMBUS (poly `0x07`, init `0x00`, no reflection, xorout `0x00`) | 8 shifts per byte, or a 256-byte table | Noisy long wires, expert users |

`HELLO` and `WELCOME` are always sent with XOR-8, regardless of the negotiated
mode. After the handshake, a frame whose FLAGS.CHK differs from the negotiated
mode MUST be dropped. A frame that fails its checksum MUST be dropped silently
(no reply); retransmission (4.5) recovers it if it was ACK_REQ.

### 4.4 Maximum size

`max_frame` is the largest **payload** (after COBS decoding, including header
and checksum) a side will accept. Allowed range 64–1024. It is announced by the
app in `HELLO` and by the MCU in `WELCOME`; each sender MUST NOT exceed the
other side's value. Recommended defaults: **128** on ESP8266, **256** on ESP32.

A receiver that decodes COBS while the bytes arrive (the reference core does)
needs only `max_frame` bytes of buffer; one that stores the encoded frame first
needs `max_frame + ⌈max_frame / 254⌉ + 1`. A sender needs `max_frame +
⌊max_frame / 254⌋ + 2` bytes to build a frame in place (one reserved byte in
front for the COBS code, one for the delimiter). A frame that overflows is
discarded; the receiver then waits for the next `0x00`.

A decoder MUST accept both valid COBS encodings of a payload whose length is a
multiple of 254 and ends in a full block (with or without a trailing `0x01`
code). The reference encoder emits the shorter form.

Messages longer than one frame (the schema, a large state snapshot) use the
MORE flag (below). Every single `(id, value)` entry MUST fit inside one frame.

### 4.5 Sequence numbers, acknowledgements and retransmission

* Each endpoint keeps its own `SEQ` counter, incremented by 1 (wrapping at 256)
  for every frame it **originates**. Retransmissions reuse the original SEQ.
* A frame with `ACK_REQ` is answered by an `ACK` (type `0x0F`) whose body is
  `[ref_seq u8][status u8][optional detail…]`.
* **At most one ACK_REQ frame may be outstanding per direction.** The sender
  queues the next one until the ACK arrives. This lets the MCU remember just one
  number (the last SEQ it processed) for duplicate detection.
* If no ACK arrives within **200 ms** (default), the sender retransmits, up to
  **3 retries**. After that it MUST treat the link as lost.
* If the receiver sees an ACK_REQ frame whose SEQ equals the last one it
  processed, it MUST re-send the ACK **without** executing the frame again. The
  repeated ACK carries the same status and detail as the first.
* Which frames request ACK:
  * Always: button / toggle / D-pad *state changes*, the *final* value of a drag
    (slider/joystick on release), `SET_MODE`, `LOG_REQ`, `SCHEMA_RESP`.
  * Never: continuous slider/joystick streaming values, `HEARTBEAT`, `POLL`,
    `STATE`, `TIME_*`. These are *latest value wins*; a lost one is replaced by
    the next, and the final value is always acknowledged.

### 4.6 Multi-frame messages (MORE)

A message that does not fit sets MORE on every frame except the last. All
frames carry the same TYPE and consecutive SEQs, and the transport preserves
order, so the receiver simply concatenates bodies (for `SCHEMA`, after the
leading `chunk_idx` byte, see 7.1). A receiver that gets any other message type
between chunks of the same message MUST abandon the partial message.

---

## 5. Message catalogue

| Type | Name | Dir | Body | ACK_REQ? |
|---|---|---|---|---|
| `0x01` | HELLO | A→M | 6.1 | no |
| `0x02` | WELCOME | M→A | 6.2 | no |
| `0x03` | SCHEMA | M→A | 7.1 (chunked) | no |
| `0x04` | SCHEMA_RESP | A→M | `[rev u16][decision u8]` (1 accept, 0 reject) | yes |
| `0x05` | SCHEMA_REQ | A→M | empty — "send the schema again" | no |
| `0x0F` | ACK | both | `[ref_seq u8][status u8][detail…]` | never |
| `0x10` | EVENT | A→M | list of `(id, value)` entries (section 8) | per 4.5 |
| `0x20` | STATE | M→A | list of `(id, value)` entries (section 8) | no |
| `0x21` | POLL | A→M | empty — "send a full state snapshot now" | no |
| `0x30` | SET_MODE | A→M | `[mode u8][interval_ms u16]` (section 9) | yes |
| `0x40` | HEARTBEAT | both | empty (section 10) | no |
| `0x50` | LOG_REQ | A→M | empty (section 12) | yes |
| `0x51` | LOG_PERM | M→A | `[state u8]` 1 granted, 0 denied | no |
| `0x60` | TIME_REQ | A→M | `[token u32]` (section 12.3) | no |
| `0x61` | TIME_RESP | M→A | `[token u32][mcu_millis u32]` | no |
| `0xE0` | BYE | both | `[reason u8]` optional | no |
| `0xF0` | ERROR | both | `[code u8][ref_seq u8][detail…]` | no |
| `0x80–0x9F` | CUSTOM | both | user-defined (section 17) | user |

Receivers MUST silently ignore unknown types in `0x06–0x7F` and `0xA0–0xEF`
(future versions). Types are never reused with a different meaning within a
major version.

**Status / error codes** (used in `ACK.status`, `ERROR.code`, `WELCOME.status`
where noted):

| Code | Name | Meaning |
|---|---|---|
| 0 | OK | |
| 1 | BAD_FRAME | Malformed body or checksum failure reported by receiver |
| 2 | UNKNOWN_CONTROL | ID not in the current schema |
| 3 | OUT_OF_RANGE | Value outside the declared range; ignored |
| 4 | NOT_AUTHENTICATED | Handshake not completed |
| 5 | BUSY | Another session is active |
| 6 | UNSUPPORTED | Feature or mode not supported by this firmware |
| 7 | LIMIT | Request clamped; the applied value is in `detail` |
| 8 | INTERNAL | Firmware fault |
| 9 | DENIED | Refused by firmware policy (e.g. logging) |
| 10 | HEARTBEAT_TIMEOUT | Held controls were auto-released (section 10) |

---

## 6. Connection lifecycle

```
 App                                        MCU
  │── transport connects ──────────────────▶│
  │── 0x00, HELLO(token, max_frame) ───────▶│  verify token
  │◀──────────────── WELCOME(status, …) ────│
  │◀──────────────── SCHEMA chunk(s) ───────│  (only if status OK)
  │── SCHEMA_RESP(rev, accept) ────────────▶│
  │◀──────────────── STATE (full snapshot) ─│
  │◀═════════ normal operation ═════════════▶│  EVENT / STATE / HEARTBEAT …
  │── BYE ─────────────────────────────────▶│  (or link drops)
```

### 6.1 HELLO (A→M)

```
magic      3   "LEV" = 4C 45 56
proto_maj  u8  1
proto_min  u8  0
max_frame  u16 largest payload the app can receive
chk_pref   u8  checksum mode the app would like (0/1/2); the MCU decides
token_len  u8  0–32
token      …   PIN / token bytes (ASCII or binary)
```

### 6.2 WELCOME (M→A)

```
status     u8  0 OK, otherwise see below
proto_maj  u8
proto_min  u8
-- if status == 0 ---------------------------------------------------------
max_frame  u16 largest payload the MCU can receive
chk_mode   u8  checksum mode for ALL frames after this one (0/1/2)
hb_interval_ms u16  heartbeat period the app must use (default 200)
hb_misses  u8  missed beats before auto-release (default 3)
caps       u16 bit0 logging, bit1 poll mode, bit2 timestamps, bit3 schema push
mcu_millis u32 millis() at the instant of sending
uid        u8 length + bytes   stable device ID (e.g. 6-byte MAC)
fw_version str
device_name str
schema_rev u16
-- if status != 0 ---------------------------------------------------------
retry_after_s u16   0 unless status == LOCKED_OUT
```

`WELCOME.status` values: `0` OK, `1` BAD_TOKEN, `2` VERSION_UNSUPPORTED,
`3` BUSY (another session is active), `4` LOCKED_OUT (too many bad tokens).
On any non-zero status the MCU sends nothing further and closes the transport
where it can (TCP, BLE); on serial it simply waits for another `HELLO`.

### 6.3 Versioning

* The MCU supports **exactly one** protocol major version and never "negotiates
  down". It states its version in `WELCOME`.
* The **app** decides whether it can talk to that version, and keeps one codec
  per major version it supports. This keeps old and new firmware working
  without adding code to the microcontroller.
* Minor versions are additive only (new frame types, new control types, new
  control flags). A major version MAY change anything.
* `proto_maj` mismatch in `HELLO` → `WELCOME.status = 2`.

### 6.4 Authentication

* The token is set in firmware (`token_len` 0–32). If the firmware has no token
  configured ("open mode", discouraged) it accepts any token, including an empty
  one. Tokens are compared as byte strings, so trailing zero bytes count.
* Comparison SHOULD be constant-time.
* After **3 consecutive failures** (counted across all transports) the MCU
  answers `LOCKED_OUT` for **30 s** (firmware-configurable; a limit of 0 turns
  the lockout off) and reports the remaining time in `retry_after_s`. The attempt
  that reaches the limit is itself answered `BAD_TOKEN`; every later `HELLO`,
  even with the right token, gets `LOCKED_OUT` until the time is up, after which
  the counter restarts. A success resets the counter.
* The MCU checks a `HELLO` in this order: version, `BUSY`, lockout, token. A
  `HELLO` refused with `BUSY` is not a failed attempt, so a second client cannot
  probe tokens while a session is active.
* A `HELLO` that cannot be interpreted (wrong magic, `token_len` over 32 or past
  the end of the body, `max_frame` outside 64–1024) is ignored like line noise.
* Before `WELCOME(OK)`, the MCU accepts only `HELLO` and answers anything else
  with `ERROR NOT_AUTHENTICATED`, except `ACK`, `ERROR` and `BYE`, which are never
  answered so two devices cannot start an error loop. Before it, the app accepts
  only `WELCOME`.
* See section 16 for what this does and does not protect.

### 6.5 Sessions

* **One session at a time.** If a second app connects while a session is
  authenticated, the MCU answers its `HELLO` with `BUSY`.
* The MCU MAY enable several transports simultaneously (e.g. Wi-Fi + BLE);
  the first authenticated one owns the session.
* A new `HELLO` on the *same* transport always resets the session (necessary
  for USB serial, where there is no "connect" event).
* If no `HELLO` arrives within **5 s** of a TCP or BLE connection, the MCU
  closes it. On serial there is no timeout.
* The MCU's `SEQ` counter restarts at 0 with every `WELCOME`.
* After `WELCOME(OK)` and the schema, the MCU waits **5 s** (firmware-configurable)
  for `SCHEMA_RESP`. If it does not arrive, the MCU sends `BYE(timeout)` and ends
  the session. Until the initial `SCHEMA_RESP` is accepted, `EVENT`, `POLL`,
  `SET_MODE` and `LOG_REQ` are refused with `ACK(NOT_AUTHENTICATED)` (when an ACK
  was requested); `HEARTBEAT`, `TIME_REQ`, `SCHEMA_REQ` and `BYE` are served.
* When the session ends for any reason (BYE, link lost, new HELLO), the MCU
  runs the failsafe in section 10.3.
* Control values are **not** reset when a session starts: the firmware is the
  source of truth, so a new connection must see what the device is doing now (a
  servo must not jump to a default because someone opened the app). The first
  `STATE` snapshot reports the current values. Held (DEADMAN / spring) controls
  are already at rest because the failsafe ran when the previous session ended.
* The MCU answers `SCHEMA_REQ` at most once per second (default); repeats inside
  that window are ignored silently. The limit restarts with every session.

---

## 7. The control schema

On every connection the MCU sends a compact binary description of the controls
it exposes. The app renders them, lets the user arrange them, and discards all
of it on exit.

### 7.1 SCHEMA frames

Each `SCHEMA` frame body is `[chunk_idx u8][data…]`. `chunk_idx` starts at 0
and increments; all frames but the last set MORE. The receiver concatenates the
`data` parts into the **schema blob** below.

### 7.2 Schema blob

```
blob_format   u8      1
schema_rev    u16     changes whenever the firmware's schema changes
group_count   u8      0–255
groups        group_count × str     group names; group ID = index + 1
control_count varint
controls      control_count × control entry
```

`schema_rev` SHOULD be generated at compile time from a hash of the schema, so
it changes automatically after every firmware update that alters controls.

### 7.3 Control entry

```
id        varint   unique within the schema, 0–16383
type      u8       see 7.4
flags     u8       see 7.5
group     u8       0 = automatic, otherwise a group ID from the table
label     str      human-readable name
vlen      u8       size in bytes of this control's value; 255 = variable (u8 length prefix)
plen      u8       length of params
params    plen bytes, type-specific; the LAST 4 BYTES ARE ALWAYS the update policy
```

Because every entry carries `vlen` and `plen`, an app can **parse the whole
schema and every later STATE/EVENT message even for control types it has never
seen** — it just cannot draw them properly (it shows a generic placeholder).
That is how new control types stay backwards compatible.

**Update policy** (the final 4 bytes of `params`, for every control):

```
period_ms        u16   0 = none. Otherwise push the value at least this often (BROADCAST mode)
min_interval_ms  u16   0 = none. Minimum spacing between pushes of this control (rate limit)
```

### 7.4 Control types

| Type | Name | Value (`vlen`) | Params before the policy |
|---|---|---|---|
| `0x01` | BUTTON | `u8` 1 = DOWN, 0 = UP (1) | — |
| `0x02` | HOLD_BUTTON | `u8` 1 = DOWN, 0 = UP (1) | — |
| `0x03` | TOGGLE | `u8` 0/1 (1) | — |
| `0x04` | SLIDER | `i16` raw value (2) | `i16 min, i16 max, u16 step, u8 decimals, i16 rest` |
| `0x05` | DPAD | `u8` bitmask: b0 up, b1 down, b2 left, b3 right (1) | `u8 directions` (4 or 8) |
| `0x06` | JOYSTICK | `i16 x, i16 y` (4) | `i16 range` (axes span −range…+range), `u8 axes` (1 or 2) |
| `0x07` | READOUT | by `vtype` | `u8 vtype, u8 decimals, str unit, i32 min, i32 max` |
| `0x08` | LED | `u8` 0 off, 1 on, 2–255 user-defined (1) | — |
| `0x09–0x7F` | reserved | | |
| `0x80–0xFF` | custom / extension | any | any |

**Decimals.** Sliders and readouts are carried as *integers* so the MCU never
needs floating point. The displayed number is `raw ÷ 10^decimals`. A 0–3.3 V
slider in 0.05 V steps is `min=0, max=330, step=5, decimals=2`.

**Slider range.** `min`/`max` are inclusive raw values, so a 0–360° slider is
`min=0, max=360`. The app MUST NOT send values outside the range and the
firmware MUST reject them with `OUT_OF_RANGE`.

**READOUT `vtype`:** `0` u8 (1 byte), `1` i16 (2), `2` i32 (4), `3` f32 (4),
`4` bool (1), `5` string (`vlen = 255`, value is `u8 length + bytes`).
`min`/`max` are display hints for gauges and graphs (`0,0` = auto-range).

**Retractable / spring sliders.** A "retractable" slider is a
spring-return slider: it snaps back to `rest` when the finger lifts. Mark it
with `SPRING` (below); the app sends the final value `rest` (with ACK_REQ) on
release.

### 7.5 Control flags

| Bit | Name | Meaning |
|---|---|---|
| 0 | READ_ONLY | MCU→app only; the app MUST NOT send events for it |
| 1 | LOGGABLE | The app may offer this value for logging (section 12) |
| 2 | INTERRUPT | Pushed immediately on change, even in POLL mode (section 9) |
| 3 | SPRING | Returns to `rest`/neutral on release (sliders, joysticks) |
| 4 | DEADMAN | Needs heartbeat while active; auto-released on loss (section 10) |
| 5 | HIDDEN | Do not show by default; still addressable |
| 6 | EVENT_ONLY | No persistent state; omitted from full snapshots |
| 7 | — | Reserved; receivers ignore it |

Defaults chosen by the firmware library: BUTTON/HOLD_BUTTON get EVENT_ONLY;
HOLD_BUTTON/DPAD/JOYSTICK get DEADMAN; READOUT gets READ_ONLY.

### 7.6 Automatic layout

Controls are grouped for the initial layout as follows, so that
`btn1, btn2, btn3` and `slider1, slider2` land together without any
configuration:

1. If `group ≠ 0`, the control goes in that named group, in schema order.
2. Otherwise it goes in an automatic group per **control type** (all buttons,
   all sliders, all readouts…), in schema order.

The user can then drag anything anywhere during the session. Layout is held in
memory only.

---

## 8. Values: EVENT and STATE

Both messages share one body format: a list of entries

```
entry := id (varint)  value (vlen bytes, or u8 length + bytes if vlen = 255)
```

The receiver needs the schema to know each `vlen`, which is why `vlen` is stored
there. Multiple entries can be batched into one frame as long as the frame
fits (sliders and joystick updates are commonly batched).

### 8.1 EVENT (app → MCU)

| Control | Event value |
|---|---|
| BUTTON / HOLD_BUTTON | `1` on press (DOWN), `0` on release (UP). Both are always sent. |
| TOGGLE | new state |
| SLIDER | new raw value |
| DPAD | new bitmask (sent on every change, including back to `0`) |
| JOYSTICK | `x, y` (sent on change, final centred value on release) |

BUTTON semantics are firmware-defined: act on DOWN (instant), on UP (a click),
or both. HOLD_BUTTON differs only in that it is a DEADMAN control.

An `EVENT` frame is processed entry by entry. An entry the firmware refuses (for
example `OUT_OF_RANGE` or a read-only control) does not stop the entries after
it; the `ACK` carries the first error. An entry with an unknown ID cannot be
skipped, because its size is unknown, so processing stops there and the `ACK`
carries `UNKNOWN_CONTROL`; entries before it have already been applied. A
truncated entry ends processing with `ACK(BAD_FRAME)`.

### 8.2 STATE (MCU → app)

Used for the initial snapshot, for change pushes, for periodic updates, and as
the answer to `POLL`. A **full snapshot** contains every control that is not
EVENT_ONLY, in schema order, split across frames with MORE if needed. A
**push** contains only changed controls.

The firmware library SHOULD coalesce changes for a few milliseconds and send
them in one frame, except INTERRUPT controls which are flushed immediately.

---

## 9. State updates: broadcast, poll, interrupt

This replaces the original fixed "1-second polling" with the model you
described: efficient by default, polling on demand.

| Mode | `SET_MODE.mode` | Who sends state | Notes |
|---|---|---|---|
| **BROADCAST** (default) | `0` | MCU pushes a control only when it changes, or every `period_ms` if set | Lowest traffic |
| **POLL** | `1` | App sends `POLL` every `interval_ms`; MCU replies with a **full snapshot** | Stops unsolicited pushes |

* `SET_MODE` body is `[mode u8][interval_ms u16]`; `interval_ms` is ignored for
  BROADCAST. The MCU answers with `ACK`; if it must adjust the interval (the
  default minimum is **20 ms**) the status is `LIMIT` and `detail` is the
  applied `u16` interval.
* In **POLL** mode, controls flagged **INTERRUPT** are still pushed
  immediately. This is how a hardware event (an emergency-stop pin, a limit
  switch) reaches the app without waiting for the next poll.
* The app can send a one-off `POLL` in BROADCAST mode to force a resync.
* In BROADCAST mode, `min_interval_ms` rate-limits noisy sensors, and
  `period_ms` makes the firmware send a value even if it did not change
  (the "scheduled" updates of the original brief). INTERRUPT controls ignore
  `min_interval_ms`.
* Mode resets to BROADCAST at the start of every session.

---

## 10. Heartbeat, hold controls and failsafe

### 10.1 Heartbeat

* While **any DEADMAN control is active** (a pressed HOLD_BUTTON, a non-zero
  DPAD, an off-centre JOYSTICK, a SPRING slider away from `rest`), the app MUST
  send a frame to the MCU at least every `hb_interval_ms` (default **200 ms**).
  Any valid frame counts; a dedicated `HEARTBEAT` is sent only if there is
  nothing else to say.
* The MCU answers each `HEARTBEAT` with its own `HEARTBEAT`, which lets the app
  show liveness/latency and notice a silent MCU (no frame for 3 intervals).

### 10.2 Auto-release

If `hb_misses` (default **3**, i.e. **600 ms**) intervals pass with no valid
frame from the app while a DEADMAN control is active, the MCU MUST:

1. Synthesise a release for every active DEADMAN control (UP, `0`, centred,
   `rest`) and run the firmware's normal callbacks for it.
2. Send `ERROR(HEARTBEAT_TIMEOUT)` to the app.

The timeout is enforced only while a DEADMAN control is active, so an idle
session with no held controls never times out.

### 10.3 Link-loss failsafe

When the session ends (BYE, transport drop, new HELLO, or after a schema push)
the MCU MUST apply the same release as 10.2, then call the firmware's
`onDisconnect` hook, where sketches put their "stop the motors" code.

---

## 11. Schema push during a session

The firmware MAY send a new `SCHEMA` (different `schema_rev`) at any time, for
example when a mode switch changes the available controls. Requires
`caps.bit3`.

1. The MCU releases all active DEADMAN controls (10.3) and applies the new
   schema immediately. Events for IDs that no longer exist get
   `ACK(UNKNOWN_CONTROL)`.
2. The app shows a prompt ("Device changed its controls — load new layout?").
   Heartbeats continue while the prompt is open.
3. **Accept** → app sends `SCHEMA_RESP(rev, 1)`; the MCU replies with a full
   `STATE` snapshot and the app rebuilds the UI live. The app SHOULD keep the
   user's in-memory positions for controls whose ID and type are unchanged.
4. **Reject** → app sends `SCHEMA_RESP(rev, 0)`. The MCU answers with `ACK`, then
   `BYE(schema rejected)`, and ends the session (closing the transport where it
   can). Because the firmware is the source of truth, a fresh connection receives
   the new schema, so reject means "end this session".
5. If no `SCHEMA_RESP` arrives within the timeout (6.5), the MCU sends
   `BYE(timeout)` and ends the session. An answer carrying a stale `rev` is
   refused with `ACK(BAD_FRAME)` and the MCU keeps waiting.

The same `SCHEMA_RESP` is also sent for the initial schema; there, reject means
the app could not use it (for example an unsupported `blob_format`) and the MCU
closes the session.

---

## 12. Logging

The MCU never stores or streams logs. It only decides whether the app *may*
record. The app and user decide what to record, and files live on the phone.

### 12.1 Permission

* The firmware declares which values may be logged with the `LOGGABLE`
  control flag, and whether logging is allowed at all via `caps.bit0`.
* The app asks with `LOG_REQ` (ACK_REQ). The MCU answers `LOG_PERM(1)` or
  `LOG_PERM(0)` (the firmware library default is **deny**; a sketch must opt in).
* The MCU may send `LOG_PERM` at any time. If it sends `0`, the app MUST stop
  recording immediately and discard any data not yet saved by the user; files
  the user already saved are theirs.
* The app records **only** controls with `LOGGABLE` set. It captures values it
  already receives in normal `STATE` messages; to get a particular sample rate
  it can switch to POLL mode (section 9). There is no separate log data frame in
  v1.

### 12.2 Timestamps

If `caps.bit2` is set, the MCU SHOULD set the `TS` flag on `STATE` frames, so
each sample carries the exact `millis()` at which it was produced (rather than
when it arrived over a possibly jittery link).

### 12.3 Clock synchronisation (phone time)

On connect the app learns `mcu_millis` from `WELCOME`. For a better estimate it
runs this exchange 5 times and keeps the sample with the smallest round trip:

1. App records its monotonic clock `t0`, sends `TIME_REQ(token)`.
2. MCU replies `TIME_RESP(token, mcu_millis)` immediately.
3. App records `t1`. `offset = (t0 + t1) / 2 − mcu_millis`.

A sample's phone time is `ts + offset`, mapped to wall-clock at the start of
recording. `mcu_millis` is a `u32` that wraps after about 49.7 days; the app
MUST unwrap it. The app MAY re-synchronise about once a minute to correct drift.

---

## 13. Errors

* `ERROR` (`0xF0`): `[code u8][ref_seq u8][detail…]`. `ref_seq` is the SEQ of the
  offending frame, or `0` if not applicable.
* Frames that fail the checksum or are malformed are dropped silently when no
  ACK was requested; they are never answered with `ERROR` (to avoid error
  storms on noisy serial lines).
* `BYE` carries an optional `reason`: `0` normal, `1` auth failure, `2` internal
  error, `3` schema rejected, `4` timeout.

---

## 14. Transport bindings

Every transport delivers an ordered byte stream. LEVP does not care how bytes
are chunked: a frame may be split across any number of reads and several frames
may arrive in one.

### 14.1 Support matrix

| Chip | Wi-Fi AP | BLE | Classic BT (SPP) | USB Serial |
|---|:-:|:-:|:-:|:-:|
| ESP8266 | ✅ | — | — | ✅ (UART bridge) |
| ESP32 (original) | ✅ | ✅ | ✅ | ✅ (UART bridge) |
| ESP32-S2 | ✅ | — | — | ✅ (native USB or bridge) |
| ESP32-S3 / C3 / C6 | ✅ | ✅ | — | ✅ (native USB or bridge) |

| App platform | Wi-Fi AP | BLE | SPP | USB Serial |
|---|:-:|:-:|:-:|:-:|
| Android | ✅ | ✅ | ✅ | ✅ (USB-OTG) |
| iOS | ✅ | ✅ | ❌ | ❌ |

iOS has no access to Classic Bluetooth SPP, and does not offer third-party apps
a general USB-serial API, so those two are Android-only. Be honest about this in
user documentation.

### 14.2 Wi-Fi (SoftAP + TCP)

* The ESP runs its own access point. Default SSID `LEV-` + last 2 MAC bytes in
  hex (e.g. `LEV-34A5`); WPA2 passphrase set in firmware (8-63 characters). An
  open AP is allowed only when a PIN token is also set (6.4); the firmware
  library enforces this.
* TCP server on port **7600** at the default AP address `192.168.4.1`. One
  client at a time; enable `TCP_NODELAY` and TCP keepalive.
* Raw TCP carries LEVP unmodified (WebSocket is out of scope for v1).
* **App notes.** Android 10+ should join with `WifiNetworkSpecifier` and bind
  the socket to that network (the AP has no internet). iOS needs
  `NEHotspotConfiguration` and a Local Network usage description.

### 14.3 BLE (GATT)

Custom 128-bit UUIDs (randomly generated, provisional until v1.0 is frozen):

| Item | UUID |
|---|---|
| Service | `327ef519-a81b-42b0-8c4a-b5a32c6ee118` |
| RX characteristic (app → MCU), *Write Without Response* | `b3135268-83fa-41a6-8f4d-39ade28d68fd` |
| TX characteristic (MCU → app), *Notify* | `cf835575-a324-4288-8e2c-c0a5fc792fb9` |

* Advertise the service UUID; put the name (`LEV-xxxx` by default) in the scan
  response.
* Treat each characteristic as a byte pipe: split an outgoing byte stream into
  `MTU − 3` byte writes/notifications; reassemble on the other side. A frame
  and its `0x00` terminator may land in different packets.
* The app SHOULD request MTU 247 (Android) and a short connection interval
  (7.5–15 ms, `CONNECTION_PRIORITY_HIGH`) for low latency.
* BLE pairing/bonding is optional; the application-layer token (6.4) is what
  LEV relies on.

### 14.4 Bluetooth Classic SPP (fallback)

For ESP32 (original) only, as the Bluetooth fallback for apps that cannot or
choose not to use BLE. Standard RFCOMM serial profile
(`00001101-0000-1000-8000-00805F9B34FB`), device name `LEV-xxxx`. The byte
stream is LEVP unmodified. Android only.

### 14.5 USB Serial

* 8N1, default **115200** baud (configurable; both ends must agree out of band,
  as there is no auto-detect).
* **Do not mix debug text on this UART.** `Serial.println()` debug output would
  interleave with frames. The firmware library routes debug output elsewhere
  (e.g. `Serial1` or off) when USB Serial transport is enabled. Stray bytes
  between frames are tolerated (they fail COBS/checksum and are dropped) but
  waste bandwidth.
* **Auto-reset.** Many dev boards reset when the host toggles DTR/RTS. The app
  SHOULD keep both lines low after opening, then retry `HELLO` every 500 ms for
  up to 10 s to ride out boot time. ESP8266 prints its boot banner at 74880
  baud; at 115200 this appears as a few garbage bytes, which the decoder
  discards.
* Android: via USB-OTG with a serial library supporting CP210x, CH34x, FTDI and
  native USB-CDC.

---

## 15. Resource budget (guidance for firmware)

| Item | ESP8266 | ESP32 |
|---|---|---|
| `max_frame` | 128 | 256 |
| RX buffer (decode on the fly) | 128 B | 256 B |
| TX buffer (build in place) | 130 B | 258 B |
| Schema storage | generated on the fly, labels in flash | same |
| Dynamic allocation in the hot path | none | none |

* The schema is never held in RAM as one blob: the firmware serialises it chunk
  by chunk from its control declarations (labels live in flash) and streams it
  out. `schema_rev` is a hash computed once at startup.
* The whole parser is one state machine fed byte by byte from `loop()` (or a
  task), so a busy `loop()` cannot overflow a UART FIFO as long as it polls
  frequently. Document the 128-byte UART FIFO on ESP8266 for users who block in
  `delay()`.
* Choose checksum mode 0 on TCP/BLE to avoid the per-byte cost entirely.

## 16. Security considerations

* The token is sent **in clear** at the LEV layer. On Wi-Fi it is protected by
  WPA2 of the AP; on BLE only if the link is bonded/encrypted; on USB and SPP it
  is not protected at all. It stops casual access, not a determined attacker.
* There is no replay protection.
* LEV is a hobbyist control system. It is **not** a safety system and MUST NOT
  be relied upon for anything where a software fault could injure someone.
  Pair motors and actuators with a hardware kill switch and treat the
  heartbeat as a convenience, not a certified failsafe.
* Firmware writers should always validate `OUT_OF_RANGE` themselves; the library
  does so by default.

## 17. Extensibility

* **Custom frames** `0x80–0x9F` are delivered unchanged to a firmware hook
  and to an app plugin interface. Format and semantics are up to the
  implementer; LEV only guarantees framing, checksum, SEQ and (optional) ACK.
* **Custom control types** `0x80–0xFF` carry their own `vlen` and `plen`.
  Unaware apps show a labelled placeholder and still log/forward values.
* **Reserved bits.** Frame FLAGS bits 5–7 MUST be 0 and receivers MUST drop
  frames with them set (changing them requires a major version). Control flag bit
  7 is ignored by receivers and available for minor-version extensions.
* **Unknown types** in reserved ranges are ignored.

---

## 18. Worked examples

All generated by `python3 tools/levp_ref.py`. "Payload" is before COBS;
"wire" is what appears on the transport.

### 18.1 HELLO with token `1234`

```
payload: 01 01 00 4C 45 56 01 00 80 00 01 04 31 32 33 34 DF
wire:    03 01 01 05 4C 45 56 01 02 80 08 01 04 31 32 33 34 DF 00
```

| Bytes | Field |
|---|---|
| `01` | TYPE = HELLO |
| `01` | FLAGS = XOR-8 |
| `00` | SEQ |
| `4C 45 56` | magic "LEV" |
| `01 00` | protocol 1.0 |
| `80 00` | max_frame = 128 |
| `01` | prefers XOR-8 |
| `04` / `31 32 33 34` | token length / "1234" |
| `DF` | XOR-8 of all previous payload bytes |

### 18.2 WELCOME (OK)

```
payload: 02 01 00 00 01 00 80 00 01 C8 00 03 0F 00 88 13 00 00 06 24 0A C4 12 34 56 05 31 2E 30 2E 30 05 52 6F 76 65 72 B2 A1 3E
wire:    03 02 01 01 02 01 02 80 03 01 C8 03 03 0F 03 88 13 01 17 06 24 0A C4 12 34 56 05 31 2E 30 2E 30 05 52 6F 76 65 72 B2 A1 3E 00
```

Status OK, protocol 1.0, `max_frame` 128, XOR-8, heartbeat every 200 ms
(`C8 00`), 3 misses, `caps` = `0x000F`, `mcu_millis` = 5000, UID `24 0A C4 12 34
56`, firmware "1.0.0", name "Rover", schema_rev `0xA1B2`.

### 18.3 SCHEMA for a small rover (92-byte blob, one chunk)

Controls: hold button **Forward**, slider **Pan** 0–180 (rest 90), read-only
loggable readout **Battery** in volts.

```
01 B2 A1 02 05 44 72 69 76 65 09 54 65 6C 65 6D 65 74 72 79 03
01 02 50 01 07 46 6F 72 77 61 72 64 01 04 00 00 00 00
02 04 00 01 03 50 61 6E 02 0D 00 00 B4 00 01 00 00 5A 00 00 00 00 00
03 07 03 02 07 42 61 74 74 65 72 79 02 10 01 02 01 56 00 00 00 00 F4 01 00 00 E8 03 00 00
```

| Bytes | Meaning |
|---|---|
| `01` | blob_format 1 |
| `B2 A1` | schema_rev 0xA1B2 |
| `02` `05 "Drive"` `09 "Telemetry"` | two groups: ID 1 Drive, ID 2 Telemetry |
| `03` | three controls |
| `01` `02` `50` `01` `07 "Forward"` `01` `04` `00 00 00 00` | id 1, HOLD_BUTTON, flags DEADMAN\|EVENT_ONLY, group Drive, label, vlen 1, plen 4, policy zero |
| `02` `04` `00` `01` `03 "Pan"` `02` `0D` | id 2, SLIDER, no flags, group Drive, vlen 2, plen 13 |
| `00 00` `B4 00` `01 00` `00` `5A 00` `00 00 00 00` | min 0, max 180, step 1, decimals 0, rest 90, policy zero |
| `03` `07` `03` `02` `07 "Battery"` `02` `10` | id 3, READOUT, READ_ONLY\|LOGGABLE, group Telemetry, vlen 2, plen 16 |
| `01` `02` `01 "V"` `00 00 00 00` `F4 01 00 00` `E8 03 00 00` | vtype i16, decimals 2, unit "V", min 0, max 500 (5.00 V), period 1000 ms, no rate limit |

The `SCHEMA` frame body is `00` (chunk 0) followed by this blob; the wire frame is
99 bytes, which fits in a 128-byte `max_frame`.

### 18.4 Button press, ACK, slider, release

```
EVENT hold button #1 DOWN (ack requested)
payload: 10 05 07 01 01 12
wire:    07 10 05 07 01 01 12 00

ACK for seq 7
payload: 0F 01 03 07 00 0A
wire:    05 0F 01 03 07 02 0A 00

EVENT slider #2 = 135 (no ack)
payload: 10 01 08 02 87 00 9C
wire:    06 10 01 08 02 87 02 9C 00

EVENT hold button #1 UP (ack requested)
payload: 10 05 09 01 00 1D
wire:    05 10 05 09 01 02 1D 00
```

First example, field by field: TYPE `10` EVENT, FLAGS `05` (XOR-8 + ACK_REQ),
SEQ `07`, id `01`, value `01` = DOWN, checksum `12`. COBS prepends `07` (a
length code for the next 6 non-zero bytes) and the frame ends in `00`.
Total: 8 bytes on the wire.

### 18.5 State

```
STATE full snapshot: Pan = 90, Battery = 3.72 V
payload: 20 01 02 02 5A 00 03 74 01 0D

STATE push with timestamp (battery, ts = 12345 ms)
payload: 20 11 04 39 30 00 00 03 74 01 4A
wire:    06 20 11 04 39 30 01 05 03 74 01 4A 00
```

### 18.6 Switching to poll mode at 100 ms

```
SET_MODE poll, 100 ms
payload: 30 05 0A 01 64 00 5A
wire:    06 30 05 0A 01 64 02 5A 00
```

### 18.7 The same EVENT in all three checksum modes

```
XOR-8:  10 05 07 01 01 12
CRC-8:  10 06 07 01 01 42
none:   10 04 07 01 01
```

Run the script for the rest (`POLL`, `HEARTBEAT`, `LOG_REQ`, `LOG_PERM`,
`TIME_REQ`, `SCHEMA_RESP`).

---

## 19. Conformance checklist for implementers

**Firmware**

- [ ] Parses COBS frames byte by byte; resyncs on `0x00`; drops oversize frames
- [ ] Verifies the checksum mode it announced; always uses XOR-8 for HELLO/WELCOME
- [ ] Checks token before sending a schema; implements 3-strikes lockout
- [ ] Sends BUSY to a second session
- [ ] Remembers last ACK_REQ SEQ; re-ACKs duplicates without re-executing
- [ ] Validates slider and joystick ranges
- [ ] Enforces heartbeat timeout while DEADMAN controls are active
- [ ] Runs the failsafe on every session end (including after a schema push)
- [ ] Never writes debug text to the active LEV serial port
- [ ] Applies `min_interval_ms` and `period_ms`; INTERRUPT bypasses suppression

**App**

- [ ] Handles frames split and merged arbitrarily by the transport
- [ ] Never has more than one ACK_REQ frame outstanding; 200 ms × 3 retransmit
- [ ] Always sends both UP and DOWN; ACKs the final value of a drag
- [ ] Sends a frame at least every `hb_interval_ms` while a DEADMAN control is active
- [ ] Skips unknown control types using `plen`/`vlen`
- [ ] Discards schema, layout and unsaved logs on exit; never caches by device UID
- [ ] Stops logging at once on `LOG_PERM(0)`; records only `LOGGABLE` controls
- [ ] Prompts before accepting a pushed schema

Pass `tools/levp_ref.py --selftest` before comparing your own encoder with its
vectors.

---

## 20. Decisions and open items

**Confirmed in review**

1. "Retractable" sliders are spring-return sliders (`SPRING` + `rest`).
2. In POLL mode, INTERRUPT-flagged controls are still pushed immediately.
3. Rejecting a pushed schema ends the session; reconnecting fetches the new one.
4. Licence: code `LGPL-2.1-or-later`, documentation CC BY-SA 4.0 (see the README).
5. Logging is **denied by default**; a sketch must opt in (section 12.1).
6. The project is named **lev — Universal MultiControl**.
7. On a schema accept the app keeps in-memory positions by control ID and type;
   to be revisited if it causes trouble (see `TODO.md`).
8. Station-mode Wi-Fi is deferred past v1 (tracked in `TODO.md`).
9. An open access point requires a PIN token (section 14.2).

**Still open**

None at the protocol level. Deferred and future work is tracked in [TODO.md](TODO.md).
