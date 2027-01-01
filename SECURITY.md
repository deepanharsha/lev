# Security policy

## Reporting a vulnerability

Please **do not** open a public issue for a security problem. Use GitHub's
private reporting: *Security → Report a vulnerability* on [Security Advisories](https://github.com/deepanharsha/lev/security/advisories). Give the affected version, what an attacker
can do, and how to reproduce it. You will get an answer as soon as the
maintainers can manage; this is a volunteer project, so there is no guaranteed
response time.

## What lev protects, and what it does not

lev is meant for hobby projects. Its security model is deliberately small:

* **A PIN / token** is checked in the handshake, before the board sends its
  controls. Comparison takes constant time. After 3 wrong attempts the board
  refuses every connection for 30 seconds.
* **An open Wi-Fi access point** is refused by the library unless a token is set.
* **Nothing is encrypted.** Frames, including the PIN, travel in clear on Wi-Fi,
  BLE and Serial. Someone who can sniff the radio can read the PIN and take
  control. BLE pairing, if you enable it, is separate and optional.
* **No update or key-management system.** The Wi-Fi passphrase and PIN live in
  your sketch, in flash.
* **The firmware is the authority.** The app can only operate controls the board
  declared, and values are range-checked on the board.

Do not use lev to control anything where unauthorised control could injure
someone or cause damage. Treat a held-control failsafe (the automatic release
after about 0.6 s of silence) as a convenience, not a certified safety function.

## Areas where reports are especially welcome

* Crashes or hangs from malformed frames (the decoder is fuzzed, but more eyes help).
* Ways to bypass the PIN check or the lockout.
* Memory-safety problems in `src/core`.
