#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""lev_client: a command-line stand-in for the phone app.

Talks LEVP (docs/PROTOCOL.md) to a board over USB Serial, TCP (the board's Wi-Fi
access point) or a local simulator process, prints the controls the board
declares, and lets you operate them. Use it to check firmware without the app.

  python3 tools/lev_client.py --serial /dev/ttyUSB0 --pin 1234
  python3 tools/lev_client.py --tcp 192.168.4.1 --pin 1234
  python3 tools/lev_client.py --exec build/lev_sim --pin 1234 -c "list; set 2 45; wait 1; state"

Serial needs pyserial (pip install pyserial); everything else is standard library.
Commands (also accepted with -c, separated by ';'): see `help`.
"""
import argparse
import os
import queue
import socket
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import levp_ref as L  # noqa: E402

CTYPE = {v: k for k, v in L.C.items()}
STATUS = {0: "OK", 1: "BAD_TOKEN", 2: "VERSION_UNSUPPORTED", 3: "BUSY", 4: "LOCKED_OUT"}


# ------------------------------------------------------------------ transports
SETTLE_SECONDS = 1.5  # after opening a serial port, let a board that reset finish booting


class SerialLink:
    def __init__(self, port, baud):
        try:
            import serial
        except ImportError:
            sys.exit("USB Serial needs pyserial:  pip install pyserial")
        # Opening the port can pulse DTR/RTS, which resets most ESP32 dev boards through their
        # auto-reset circuit. Keep both lines released, then wait for any boot to finish and
        # throw away what it printed: boot text has no 0x00 delimiter and would otherwise be glued
        # to the front of the board's first reply (WELCOME) and corrupt it.
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, baud, 0.05
        s.dtr = False
        s.rts = False
        s.open()
        self.s = s
        time.sleep(SETTLE_SECONDS)
        s.reset_input_buffer()

    def read(self):
        return self.s.read(256)

    def write(self, b):
        self.s.write(b)

    def close(self):
        self.s.close()


class TcpLink:
    def __init__(self, host, port):
        self.s = socket.create_connection((host, port), timeout=5)
        self.s.settimeout(0.05)
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def read(self):
        try:
            d = self.s.recv(256)
            if not d:
                raise ConnectionError("board closed the connection")
            return d
        except socket.timeout:
            return b""

    def write(self, b):
        self.s.sendall(b)

    def close(self):
        self.s.close()


class ExecLink:
    """Runs a simulator that speaks LEVP on stdin/stdout."""

    def __init__(self, argv, trickle=0):
        self.trickle = trickle  # test aid: send N bytes at a time with a pause, like a slow link
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.q = queue.Queue()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        while True:
            d = os.read(self.p.stdout.fileno(), 256)
            if not d:
                self.q.put(None)
                return
            self.q.put(d)

    def read(self):
        try:
            d = self.q.get(timeout=0.05)
        except queue.Empty:
            return b""
        if d is None:
            raise ConnectionError("simulator exited")
        return d

    def write(self, b):
        if self.trickle:
            for i in range(0, len(b), self.trickle):
                self.p.stdin.write(b[i:i + self.trickle])
                self.p.stdin.flush()
                time.sleep(0.002)
            return
        self.p.stdin.write(b)
        self.p.stdin.flush()

    def close(self):
        try:
            self.p.stdin.close()
        except OSError:
            pass
        try:
            self.p.wait(timeout=2)  # let it see the BYE and exit by itself
        except subprocess.TimeoutExpired:
            self.p.terminate()


# ------------------------------------------------------------------ schema
class Control:
    def __init__(self, cid, ctype, flags, group, label, vlen, params):
        self.id, self.type, self.flags, self.group = cid, ctype, flags, group
        self.label, self.vlen, self.params = label, vlen, params
        self.value = None
        p = params[:-4]  # last 4 bytes are the update policy
        self.period, self.min_interval = struct.unpack("<HH", params[-4:])
        self.info = {}
        if ctype == L.C["SLIDER"]:
            mn, mx, step, dec, rest = struct.unpack("<hhHBh", p)
            self.info = dict(min=mn, max=mx, step=step, decimals=dec, rest=rest)
        elif ctype == L.C["DPAD"]:
            self.info = dict(dirs=p[0])
        elif ctype == L.C["JOYSTICK"]:
            self.info = dict(range=struct.unpack("<h", p[:2])[0], axes=p[2])
        elif ctype == L.C["READOUT"]:
            ul = p[2]
            self.info = dict(vtype=p[0], decimals=p[1], unit=p[3:3 + ul].decode("utf-8", "replace"))
            self.info["min"], self.info["max"] = struct.unpack("<ii", p[3 + ul:3 + ul + 8])

    def decode(self, raw):
        t = self.type
        if t == L.C["SLIDER"]:
            return struct.unpack("<h", raw)[0]
        if t == L.C["JOYSTICK"]:
            return struct.unpack("<hh", raw)
        if t == L.C["READOUT"]:
            vt = self.info["vtype"]
            if vt == 3:
                return struct.unpack("<f", raw)[0]
            if vt == 2:
                return struct.unpack("<i", raw)[0]
            if vt == 1:
                return struct.unpack("<h", raw)[0]
            return raw[0]
        return raw[0]

    def show(self):
        v = self.value
        if v is None:
            return "-"
        if self.type == L.C["READOUT"] and self.info["vtype"] != 3 and self.info["decimals"]:
            return "%.*f %s" % (self.info["decimals"], v / 10 ** self.info["decimals"], self.info["unit"])
        if self.type == L.C["READOUT"]:
            return ("%s %s" % (v, self.info["unit"])).strip()
        if self.type == L.C["SLIDER"] and self.info["decimals"]:
            return "%.*f" % (self.info["decimals"], v / 10 ** self.info["decimals"])
        if self.type == L.C["DPAD"]:
            return "".join(n for b, n in ((1, "U"), (2, "D"), (4, "L"), (8, "R")) if v & b) or "-"
        return str(v)

    @property
    def deadman(self):
        return bool(self.flags & L.CF_DEADMAN)

    def at_rest(self, v):
        if self.type == L.C["SLIDER"]:
            return v == self.info["rest"]
        if self.type == L.C["JOYSTICK"]:
            return tuple(v) == (0, 0)
        return v == 0


def parse_schema(blob):
    if blob[0] != 1:
        raise ValueError("unsupported schema format %d" % blob[0])
    rev = struct.unpack_from("<H", blob, 1)[0]
    i = 4
    groups = []
    for _ in range(blob[3]):
        n = blob[i]
        groups.append(blob[i + 1:i + 1 + n].decode("utf-8", "replace"))
        i += 1 + n
    count, i = L.read_varint(blob, i)
    ctrls = []
    for _ in range(count):
        cid, i = L.read_varint(blob, i)
        ctype, flags, grp = blob[i], blob[i + 1], blob[i + 2]
        ll = blob[i + 3]
        label = blob[i + 4:i + 4 + ll].decode("utf-8", "replace")
        i += 4 + ll
        vlen, plen = blob[i], blob[i + 1]
        params = blob[i + 2:i + 2 + plen]
        i += 2 + plen
        c = Control(cid, ctype, flags, grp, label, vlen, params) if ctype in CTYPE else None
        if c is None:  # unknown type: skipped, but kept so STATE parsing can skip it
            c = Control.__new__(Control)
            c.id, c.type, c.flags, c.group, c.label, c.vlen, c.params = cid, ctype, flags, grp, label, vlen, params
            c.value, c.info, c.period, c.min_interval = None, {}, 0, 0
        ctrls.append(c)
    return rev, groups, ctrls


# ------------------------------------------------------------------ client
class Client:
    def __init__(self, link, pin, verbose=False):
        self.link, self.pin, self.verbose = link, pin.encode(), verbose
        self.buf = bytearray()
        self.frames = queue.Queue()
        self.seq = 0
        self.chk = L.CHK_XOR8
        self.lock = threading.Lock()
        self.alive = True
        self.controls = {}
        self.order = []
        self.groups = []
        self.held = set()
        self.hb_interval = 0.2
        self.last_tx = time.time()
        self.welcome = None
        self.errors = []
        self.poll_mode = False
        threading.Thread(target=self._rx, daemon=True).start()
        threading.Thread(target=self._heartbeat, daemon=True).start()

    # -- low level
    def _rx(self):
        while self.alive:
            try:
                d = self.link.read()
            except Exception as e:  # noqa: BLE001
                self.frames.put(("closed", str(e)))
                return
            for b in d:
                if b == 0:
                    if self.buf:
                        try:
                            f = L.parse_payload(L.cobs_decode(bytes(self.buf)))
                            self.frames.put(("frame", f))
                        except ValueError as e:
                            if self.verbose:
                                print("  (dropped bad frame: %s)" % e)
                    self.buf.clear()
                else:
                    self.buf.append(b)

    def send(self, ftype, body=b"", ack=False, chk=None):
        with self.lock:
            p = L.build_payload(ftype, body, self.seq, self.chk if chk is None else chk, ack_req=ack)
            self.seq = (self.seq + 1) & 0xFF
            self.link.write(L.to_wire(p))
            self.last_tx = time.time()

    def _heartbeat(self):
        while self.alive:
            time.sleep(self.hb_interval / 2)
            if self.held and time.time() - self.last_tx >= self.hb_interval * 0.8:
                try:
                    self.send(L.T["HEARTBEAT"])
                except Exception:  # noqa: BLE001
                    return

    def next_frame(self, timeout):
        try:
            kind, f = self.frames.get(timeout=timeout)
        except queue.Empty:
            return None
        if kind == "closed":
            self.alive = False
            raise ConnectionError(f)
        return f

    # -- session
    def connect(self, timeout=8.0):
        hello = b"LEV" + bytes([1, 0]) + struct.pack("<H", 255) + bytes([L.CHK_XOR8, len(self.pin)]) + self.pin
        self.link.write(b"\x00")  # an empty frame: makes the board drop any half-received junk
        end = time.time() + timeout
        f = None
        while f is None and time.time() < end:
            # HELLO may be lost (board still booting), so ask again every 1.5 s. A new HELLO always
            # restarts the board's session (PROTOCOL.md 6.5), so repeating it is safe.
            self.alive = True
            self.send(L.T["HELLO"], hello, chk=L.CHK_XOR8)
            f = self._wait(L.T["WELCOME"], min(1.5, max(0.1, end - time.time())), soft=True)
        if f is None:
            raise SystemExit("no WELCOME from the board. Is the lev sketch running? Is another program "
                             "(Serial Monitor, the Arduino IDE) holding the port? Is it the right port?")
        b = f["body"]
        status = b[0]
        if status != 0:
            extra = ""
            if status == 4 and len(b) >= 5:
                extra = " (retry in %d s)" % struct.unpack_from("<H", b, 3)[0]
            raise SystemExit("board refused: %s%s" % (STATUS.get(status, status), extra))
        (mf, chk, hb, misses, caps, mcu_ms) = struct.unpack_from("<HBHBHI", b, 3)
        i = 3 + 12
        ul = b[i]
        uid = b[i + 1:i + 1 + ul]
        i += 1 + ul
        fl = b[i]
        fw = b[i + 1:i + 1 + fl].decode("utf-8", "replace")
        i += 1 + fl
        nl = b[i]
        name = b[i + 1:i + 1 + nl].decode("utf-8", "replace")
        i += 1 + nl
        rev = struct.unpack_from("<H", b, i)[0]
        self.chk = chk
        self.hb_interval = hb / 1000.0
        self.welcome = dict(name=name, fw=fw, uid=uid.hex(":"), caps=caps, hb_ms=hb, hb_misses=misses,
                            chk=chk, max_frame=mf, rev=rev)
        blob = bytearray()
        while True:
            f = self._wait(L.T["SCHEMA"], timeout)
            blob += f["body"][1:]
            if not f["more"]:
                break
        self.schema_rev, self.groups, ctrls = parse_schema(bytes(blob))
        self.order = ctrls
        self.controls = {c.id: c for c in ctrls}
        self.send(L.T["SCHEMA_RESP"], struct.pack("<HB", self.schema_rev, 1), ack=True)
        self.pump(0.5)  # first STATE snapshot arrives right after

    def _wait(self, ftype, timeout, soft=False):
        end = time.time() + timeout
        while time.time() < end:
            f = self.next_frame(0.1)
            if f is None:
                continue
            if f["type"] == ftype:
                return f
            self._handle(f)
        if soft:
            return None
        raise SystemExit("timeout waiting for %s from the board" % [k for k, v in L.T.items() if v == ftype][0])

    def pump(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            f = self.next_frame(0.05)
            if f:
                self._handle(f)

    def _handle(self, f):
        t, b = f["type"], f["body"]
        if t == L.T["STATE"]:
            i = 0
            while i < len(b):
                cid, i = L.read_varint(b, i)
                c = self.controls.get(cid)
                if c is None:
                    print("  (STATE for unknown control %d)" % cid)
                    break
                if c.vlen == 255:
                    break
                c.value = c.decode(b[i:i + c.vlen]) if c.type in CTYPE else None
                i += c.vlen
                if self.verbose or self.poll_mode is None:
                    pass
        elif t == L.T["ACK"]:
            status = b[1] if len(b) > 1 else 0
            if status:
                print("  ACK error status %d" % status)
        elif t == L.T["ERROR"]:
            self.errors.append(b[0] if b else -1)
            print("  board reports ERROR code %d" % (b[0] if b else -1))
        elif t == L.T["BYE"]:
            print("  board ended the session")
            self.alive = False
        elif self.verbose:
            print("  frame type 0x%02X body %s" % (t, b.hex()))
        if f.get("ack_req"):
            pass

    # -- operations
    def find(self, key):
        if key.isdigit() and int(key) in self.controls:
            return self.controls[int(key)]
        for c in self.order:
            if c.label.lower() == key.lower():
                return c
        raise KeyError("no control '%s'" % key)

    def write_value(self, c, raw):
        self.send(L.T["EVENT"], L.varint(c.id) + raw, ack=True)

    def set_value(self, c, args):
        t = c.type
        if t in (L.C["BUTTON"], L.C["HOLD_BUTTON"]):
            raise ValueError("use tap/down/up for buttons")
        if t == L.C["TOGGLE"]:
            v = {"on": 1, "off": 0, "1": 1, "0": 0}[args[0].lower()]
            raw = bytes([v])
        elif t == L.C["SLIDER"]:
            v = int(float(args[0]) * 10 ** c.info["decimals"]) if "." in args[0] else int(args[0])
            raw = struct.pack("<h", v)
        elif t == L.C["DPAD"]:
            m = {"up": 1, "down": 2, "left": 4, "right": 8, "none": 0}
            v = sum(m[a] for a in args) if args[0] in m else int(args[0], 0)
            raw = bytes([v])
        elif t == L.C["JOYSTICK"]:
            v = (int(args[0]), int(args[1]))
            raw = struct.pack("<hh", *v)
        else:
            raise ValueError("this control is read-only")
        self.write_value(c, raw)
        self._track(c, v)

    def _track(self, c, v):
        if c.deadman:
            if c.at_rest(v):
                self.held.discard(c.id)
            else:
                self.held.add(c.id)

    def button(self, c, down):
        self.write_value(c, bytes([1 if down else 0]))
        self._track(c, 1 if down else 0)

    def set_mode(self, interval_ms):
        mode = 1 if interval_ms else 0
        self.send(L.T["SET_MODE"], struct.pack("<BH", mode, interval_ms), ack=True)
        self.poll_mode = bool(mode)

    def poll(self):
        self.send(L.T["POLL"], b"")

    def bye(self):
        try:
            self.send(L.T["BYE"], bytes([0]))
        except Exception:  # noqa: BLE001
            pass
        self.alive = False


# ------------------------------------------------------------------ commands
HELP = """commands:
  list                     controls the board declared
  state                    current values (as last reported by the board)
  set <ctl> <value...>     toggle: on|off   slider: number   dpad: up/down/left/right or mask
                           joystick: x y
  tap <ctl>                press and release a button
  down <ctl> / up <ctl>    press / release a button (a held button keeps a heartbeat going)
  poll <ms> | poll off     switch the board to poll mode (min 20 ms) or back to broadcast
  get                      ask for a full snapshot now (POLL)
  wait <seconds>           listen for pushes from the board
  help, quit"""


def run(cl, line):
    parts = line.split()
    if not parts:
        return True
    cmd, a = parts[0].lower(), parts[1:]
    if cmd in ("quit", "exit", "q"):
        return False
    if cmd == "help":
        print(HELP)
    elif cmd == "list":
        w = cl.welcome
        print("%s  fw %s  id %s  schema rev 0x%04X  checksum mode %d  heartbeat %d ms" %
              (w["name"], w["fw"], w["uid"], cl.schema_rev, w["chk"], w["hb_ms"]))
        for c in cl.order:
            g = cl.groups[c.group - 1] if c.group else "-"
            fl = [n for bit, n in ((1, "read-only"), (2, "loggable"), (4, "interrupt"), (8, "spring"),
                                   (16, "deadman"), (32, "hidden"), (64, "event-only")) if c.flags & bit]
            print("  %-5d %-10s %-14s group %-10s %s %s" %
                  (c.id, CTYPE.get(c.type, "type 0x%02X" % c.type), c.label, g, " ".join(fl),
                   cl.controls[c.id].info if c.info else ""))
    elif cmd == "state":
        for c in cl.order:
            if not c.flags & L.CF_EVENT_ONLY:
                print("  %-5d %-14s %s" % (c.id, c.label, c.show()))
    elif cmd == "set":
        cl.set_value(cl.find(a[0]), a[1:])
        cl.pump(0.2)
    elif cmd in ("tap", "down", "up"):
        c = cl.find(a[0])
        if cmd in ("tap", "down"):
            cl.button(c, True)
        if cmd == "tap":
            cl.pump(0.1)
        if cmd in ("tap", "up"):
            cl.button(c, False)
        cl.pump(0.2)
    elif cmd == "poll":
        cl.set_mode(0 if a[0] == "off" else int(a[0]))
        cl.pump(0.2)
    elif cmd == "get":
        cl.poll()
        cl.pump(0.3)
    elif cmd == "wait":
        cl.pump(float(a[0]))
    else:
        print("unknown command; type help")
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--serial", metavar="PORT")
    g.add_argument("--tcp", metavar="HOST")
    g.add_argument("--exec", metavar="PROGRAM", help="run a simulator that speaks LEVP on stdin/stdout")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--port", type=int, default=7600, help="TCP port (default 7600)")
    ap.add_argument("--pin", default="", help="the token set with lev.token(...)")
    ap.add_argument("--trickle", type=int, default=0, help=argparse.SUPPRESS)
    ap.add_argument("-c", "--commands", help="run these ';'-separated commands and exit")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()

    if a.serial:
        link = SerialLink(a.serial, a.baud)
        time.sleep(2)  # many boards reset when the port opens
    elif a.tcp:
        link = TcpLink(a.tcp, a.port)
    else:
        link = ExecLink(a.exec.split(), a.trickle)
    cl = Client(link, a.pin, a.verbose)
    cl.connect()
    print("connected to %s" % cl.welcome["name"])
    try:
        if a.commands:
            for line in a.commands.split(";"):
                print("> " + line.strip())
                if not run(cl, line):
                    break
        else:
            print("type help for commands")
            while cl.alive:
                try:
                    line = input("lev> ")
                except EOFError:
                    break
                try:
                    if not run(cl, line):
                        break
                except (KeyError, ValueError, IndexError) as e:
                    print("  error: %s" % e)
    finally:
        cl.bye()
        link.close()


if __name__ == "__main__":
    main()
