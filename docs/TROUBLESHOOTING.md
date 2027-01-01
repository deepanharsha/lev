# Troubleshooting and FAQ

> lev has not yet been run on real boards, so this list is built from how the
> library is designed to behave. If your experience differs, please open an issue.

## The sketch does not start: `lev.begin()` returned false

Print the reason (on a transport that is not `Serial` if you use USB):

```cpp
Serial1.println(lev.error());
```

| Message | Fix |
|---|---|
| `no transport: call use(...) before begin()` | Add `lev.use(usb)`, `lev.use(wifi)` or similar. |
| `duplicate control id` | Two controls have the same explicit id. Remove one or renumber. |
| `control id out of range (1..16383)` | Use an id in that range, or leave it out for automatic numbering. |
| `too many groups (LEV_MAX_GROUPS)` | You used more than 8 group names. Merge some, or raise `LEV_MAX_GROUPS`. |
| `open Wi-Fi access point needs a token` | Either give the access point a passphrase, or call `lev.token("....")`. |
| `schema too large` | You declared an extreme number of controls. Reduce them. |

`begin()` can also fail because a transport could not start. A Wi-Fi passphrase
must be 8 to 63 characters, or empty.

## The phone connects but the controls feel slow

* Is `loop()` free of long `delay()` calls and blocking reads? `lev.update()`
  must run many times per second.
* On BLE, a phone that does not raise the connection speed adds delay; this is
  the app's job and is part of the Android app's design.
* A noisy sensor flooding the link: add `.minInterval(100)` to its readout.

## A motor kept running after I closed the app

Only hold buttons, D-pads, joysticks and spring sliders are released
automatically. A toggle or normal slider stays where it was by design. Stop the
motor in `lev.onDisconnect(fn)`, or use a hold button.

## Wrong PIN, and "locked out"

After 3 wrong PINs in a row lev refuses all connections for 30 seconds. This
protects a board on an open radio link from guessing. It is checked in constant
time and applies across Wi-Fi, BLE and USB together.

## Strange characters, or the connection never completes over USB

* You printed to `Serial` somewhere. Remove every `Serial.print`.
* The baud rate differs between the sketch and the app (default 115200).
* Many boards reset when the host opens the port; wait a second.
* ESP8266 prints a boot message at 74880 baud; ignore it.

## It compiles on ESP32 but not on ESP8266 (or the other way round)

* BLE and Classic Bluetooth exist only on ESP32 chips, and Classic only on the original ESP32.
* `analogWrite` does not exist on arduino-esp32 2.x; use `ledcWrite`, or update to 3.x.
* On ESP8266 the frame buffers are smaller (128 bytes). That only matters if you
  have a huge number of controls in one update; lev splits the data for you.

## FAQ

**Why can the app only talk to one board at a time?** To keep the board's code small. Several boards can each host their own session; the app connects to one.

**Does the phone remember my layout?** No. The board describes itself every
time and the layout is rebuilt each session, so nothing goes stale after you
reflash. Only logs you save are kept.

**Can I log sensor data?** Logging is **off** unless your sketch calls
`lev.allowLogging(true)`. The phone then lets you pick which values to record.

**Is the link encrypted?** No. lev relies on a PIN and on the short range of the
radio. Do not use it to guard anything where a stranger taking control is
dangerous. See [SECURITY.md](../SECURITY.md).

## `timeout waiting for WELCOME` / `board ended the session` over USB

Opening a serial port can reset an ESP32 dev board (the USB chip pulses its reset line).
While it boots it prints text at 115200 baud, and that text has no `0x00` delimiter, so it
gets glued to the front of the board's first reply and the reply is discarded. The board
then waits for an answer that never comes and ends the session.

`tools/lev_client.py` now keeps DTR/RTS released, waits 1.5 s after opening, clears what the
board printed, and repeats HELLO every 1.5 s. If you still see it: close the Serial Monitor
and the Arduino IDE's port (only one program can hold the port), check the COM number, and
press the board's EN/RST button once, then run the client again. An app or tool that talks
LEVP over USB serial must do the same: wait for the boot, drop the pending input, retry HELLO.
