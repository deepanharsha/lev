#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""End-to-end test: tools/lev_client.py <-> build/lev_sim (the real C++ firmware code)."""
import subprocess
import sys

failed = 0
checks = 0


def run(pin, commands, extra=(), exe="build/lev_sim"):
    p = subprocess.run([sys.executable, "tools/lev_client.py", "--exec", exe, "--pin", pin,
                        *extra, "-c", commands], capture_output=True, text=True, timeout=60)
    return p.returncode, p.stdout, p.stderr


def check(cond, what):
    global failed, checks
    checks += 1
    if not cond:
        failed += 1
        print("FAIL:", what)


# 1. handshake, schema, snapshot
rc, out, err = run("1234", "list; state")
check(rc == 0, "client exits cleanly (%r)" % err)
check("lev_sim" in out and "schema rev" in out, "welcome info printed")
for name in ("Forward", "Pan", "Battery", "Light", "Move", "Stick", "Steer"):
    check(name in out, "control %s listed" % name)
check("HOLD_BUTTON" in out and "SLIDER" in out and "READOUT" in out and "JOYSTICK" in out, "types listed")
check("3.72 V" in out, "battery snapshot 3.72 V in: " + out)
check(" 90" in out, "pan snapshot 90")

# 2. events reach the firmware callbacks
rc, out, err = run("1234", "set pan 45; set light on; set move up right; set stick 30 -40; "
                           "tap forward; set steer 20; set steer 0")
check(rc == 0, "event run exits cleanly")
check("Pan = 45" in err, "Pan event: " + err)
check("Light on" in err, "Light event")
check("Move mask 9" in err, "dpad mask")
check("Stick 30,-40" in err, "stick")
check("Forward HELD" in err and "Forward released" in err, "button down and up")
check("Steer 20" in err and "Steer 0" in err, "spring slider")
check("disconnected" in err, "firmware saw the disconnect (BYE)")
check("ACK error" not in out, "no ACK errors")

# 3. out-of-range value is refused by the firmware
rc, out, err = run("1234", "set pan 500")
check("ACK error" in out and "Pan = 500" not in err, "range violation refused: " + out)

# 4. a push from the board arrives (battery drains every 1.5 s)
rc, out, err = run("1234", "wait 3.5; state")
check("3.72 V" not in out.split("> state")[1], "battery value was pushed")

# 5. poll mode
rc, out, err = run("1234", "poll 100; wait 2; get; state")
check(rc == 0 and "Battery" in out, "poll mode works")

# 6. wrong PIN
rc, out, err = run("0000", "list")
check(rc != 0 and "BAD_TOKEN" in (out + err), "wrong PIN refused: " + out + err)

# 6b. a slow link: bytes arrive one at a time (like BLE chunks or a slow UART)
rc, out, err = run("1234", "set pan 100; set light on; tap forward", extra=("--trickle", "1"))
check(rc == 0 and "Pan = 100" in err and "Light on" in err and "Forward HELD" in err, "1-byte trickle: " + err)
rc, out, err = run("1234", "list", extra=("--trickle", "3"))
check(rc == 0 and "Battery" in out, "3-byte trickle")

# 7. held control released by the failsafe when the client vanishes
p = subprocess.Popen([sys.executable, "tools/lev_client.py", "--exec", "build/lev_sim", "--pin", "1234"],
                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
try:
    o, e = p.communicate("down forward\nwait 1\nquit\n", timeout=30)
    check("Forward HELD" in e and "Forward released" in e, "held button released on quit: " + e)
finally:
    p.kill()

# 8. a board that prints boot text (no 0x00 delimiter) before it starts, as a real ESP32 does
#    when the serial port opens and resets it; and one that is late enough to miss the first HELLO
import os
import tempfile

for label, pre in (("boot text before the reply", 'printf "rst:0x1 (POWERON_RESET)\\nentry 0x400805e4\\n"; '),
                   ("slow start (first HELLO missed)", 'sleep 2; printf "ets Jun  8 2016\\nready\\n"; ')):
    with tempfile.TemporaryDirectory() as d:
        sh = os.path.join(d, "board.sh")
        with open(sh, "w") as fh:
            fh.write("#!/bin/sh\n%sexec %s\n" % (pre, os.path.abspath("build/lev_sim")))
        os.chmod(sh, 0o755)
        rc, out, err = run("1234", "list; set pan 45; state", exe=sh)
        check(rc == 0 and "Pan" in out, "handshake survives: %s (rc=%d %r %r)" % (label, rc, out[-200:], err[-200:]))

print("test_client: %d checks, %d failed" % (checks, failed))
sys.exit(1 if failed else 0)
