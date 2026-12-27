#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""LEV Protocol (LEVP) v1 - reference codec and test-vector generator.

Pure standard library. This file is the executable companion of
docs/PROTOCOL.md: every hex example in the spec is printed by this script,
so the document and the code cannot silently drift apart.

Usage:
    python3 tools/levp_ref.py            # print all test vectors
    python3 tools/levp_ref.py --selftest # run assertions only
"""
import struct
import sys

# ---------------------------------------------------------------- constants
T = dict(
    HELLO=0x01, WELCOME=0x02, SCHEMA=0x03, SCHEMA_RESP=0x04, SCHEMA_REQ=0x05,
    ACK=0x0F, EVENT=0x10, STATE=0x20, POLL=0x21, SET_MODE=0x30,
    HEARTBEAT=0x40, LOG_REQ=0x50, LOG_PERM=0x51,
    TIME_REQ=0x60, TIME_RESP=0x61, BYE=0xE0, ERROR=0xF0,
)
CHK_NONE, CHK_XOR8, CHK_CRC8 = 0, 1, 2
FF_ACK_REQ, FF_MORE, FF_TS = 0x04, 0x08, 0x10          # frame flags

C = dict(BUTTON=0x01, HOLD_BUTTON=0x02, TOGGLE=0x03, SLIDER=0x04,
         DPAD=0x05, JOYSTICK=0x06, READOUT=0x07, LED=0x08)
CF_READ_ONLY, CF_LOGGABLE, CF_INTERRUPT = 0x01, 0x02, 0x04  # control flags
CF_SPRING, CF_DEADMAN, CF_HIDDEN, CF_EVENT_ONLY = 0x08, 0x10, 0x20, 0x40


# ---------------------------------------------------------------- primitives
def varint(n):
    """Unsigned LEB128, max 14 bits (0..16383) in LEVP v1."""
    assert 0 <= n <= 0x3FFF
    return bytes([n]) if n < 0x80 else bytes([(n & 0x7F) | 0x80, n >> 7])


def read_varint(buf, i):
    b = buf[i]
    if b < 0x80:
        return b, i + 1
    return (b & 0x7F) | (buf[i + 1] << 7), i + 2


def xor8(data):
    r = 0
    for b in data:
        r ^= b
    return r


def crc8(data):
    """CRC-8/SMBUS: poly 0x07, init 0x00, no reflection, xorout 0x00."""
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def cobs_encode(data):
    out = bytearray()
    n, i = len(data), 0
    while True:
        j = i
        while j < n and j - i < 254 and data[j] != 0:
            j += 1
        out.append(j - i + 1)
        out += data[i:j]
        if j - i == 254:            # full block: no implicit zero follows
            i = j
            if i >= n:
                break
            continue
        if j >= n:                  # data ended inside this block
            break
        i = j + 1                   # skip the zero this block stood for
    return bytes(out)


def cobs_decode(enc):
    out = bytearray()
    i = 0
    while i < len(enc):
        code = enc[i]
        if code == 0:
            raise ValueError("zero byte inside COBS block")
        i += 1
        if i + code - 1 > len(enc):
            raise ValueError("truncated COBS block")
        out += enc[i:i + code - 1]
        i += code - 1
        if code != 0xFF and i < len(enc):
            out.append(0)
    return bytes(out)


def lstr(text):
    b = text.encode("utf-8")
    assert len(b) <= 255
    return bytes([len(b)]) + b


# ---------------------------------------------------------------- frames
def build_payload(ftype, body=b"", seq=0, chk=CHK_XOR8,
                  ack_req=False, more=False, ts=None):
    flags = chk | (FF_ACK_REQ if ack_req else 0) | (FF_MORE if more else 0)
    head = bytes([ftype])
    if ts is not None:
        flags |= FF_TS
    head += bytes([flags, seq & 0xFF])
    if ts is not None:
        head += struct.pack("<I", ts)
    p = head + body
    if chk == CHK_XOR8:
        p += bytes([xor8(p)])
    elif chk == CHK_CRC8:
        p += bytes([crc8(p)])
    return p


def to_wire(payload):
    return cobs_encode(payload) + b"\x00"


def parse_payload(p):
    if len(p) < 3:
        raise ValueError("frame too short")
    ftype, flags, seq = p[0], p[1], p[2]
    if flags & 0xE0 or (flags & 0x03) == 3:
        raise ValueError("reserved flag bits set")
    chk = flags & 0x03
    i = 3
    ts = None
    need = 3 + (4 if flags & FF_TS else 0) + (1 if chk else 0)
    if len(p) < need:
        raise ValueError("frame too short for its flags")
    if flags & FF_TS:
        ts = struct.unpack_from("<I", p, i)[0]
        i += 4
    end = len(p)
    if chk != CHK_NONE:
        end -= 1
        want = xor8(p[:end]) if chk == CHK_XOR8 else crc8(p[:end])
        if want != p[end]:
            raise ValueError("checksum mismatch")
    return dict(type=ftype, chk=chk, ack_req=bool(flags & FF_ACK_REQ),
                more=bool(flags & FF_MORE), seq=seq, ts=ts, body=p[i:end])


def from_wire(wire):
    assert wire[-1] == 0
    return parse_payload(cobs_decode(wire[:-1]))


# ---------------------------------------------------------------- schema
def policy(period_ms=0, min_interval_ms=0):
    return struct.pack("<HH", period_ms, min_interval_ms)


def control(cid, ctype, flags, group, label, vlen, params):
    return (varint(cid) + bytes([ctype, flags, group]) + lstr(label)
            + bytes([vlen, len(params)]) + params)


def schema_blob(rev, groups, controls):
    b = bytes([1]) + struct.pack("<H", rev) + bytes([len(groups)])
    for g in groups:
        b += lstr(g)
    b += varint(len(controls))
    for c in controls:
        b += c
    return b


def example_schema():
    c1 = control(1, C["HOLD_BUTTON"], CF_DEADMAN | CF_EVENT_ONLY, 1,
                 "Forward", 1, policy())
    c2 = control(2, C["SLIDER"], 0, 1, "Pan", 2,
                 struct.pack("<hhHBh", 0, 180, 1, 0, 90) + policy())
    c3 = control(3, C["READOUT"], CF_READ_ONLY | CF_LOGGABLE, 2, "Battery", 2,
                 bytes([1, 2]) + lstr("V") + struct.pack("<ii", 0, 500)
                 + policy(period_ms=1000))
    return schema_blob(0xA1B2, ["Drive", "Telemetry"], [c1, c2, c3])


# ---------------------------------------------------------------- vectors
def hx(b):
    return " ".join(f"{x:02X}" for x in b)


def vectors():
    v = []

    def add(name, payload, note=""):
        v.append((name, payload, to_wire(payload), note))

    add("HELLO",
        build_payload(T["HELLO"], b"LEV" + bytes([1, 0]) + struct.pack("<H", 128)
                      + bytes([CHK_XOR8, 4]) + b"1234", seq=0))
    uid = bytes.fromhex("240AC4123456")
    add("WELCOME (OK)",
        build_payload(T["WELCOME"],
                      bytes([0, 1, 0]) + struct.pack("<H", 128)
                      + bytes([CHK_XOR8]) + struct.pack("<H", 200)
                      + bytes([3]) + struct.pack("<H", 0x000F)
                      + struct.pack("<I", 5000) + bytes([len(uid)]) + uid
                      + lstr("1.0.0") + lstr("Rover")
                      + struct.pack("<H", 0xA1B2), seq=0))
    blob = example_schema()
    add("SCHEMA (1 chunk)",
        build_payload(T["SCHEMA"], bytes([0]) + blob, seq=1))
    add("SCHEMA_RESP accept",
        build_payload(T["SCHEMA_RESP"], struct.pack("<H", 0xA1B2) + bytes([1]),
                      seq=1, ack_req=True))
    add("STATE initial snapshot",
        build_payload(T["STATE"], varint(2) + struct.pack("<h", 90)
                      + varint(3) + struct.pack("<h", 372), seq=2))
    add("EVENT hold button DOWN (ack requested)",
        build_payload(T["EVENT"], varint(1) + bytes([1]), seq=7, ack_req=True))
    add("ACK for seq 7",
        build_payload(T["ACK"], bytes([7, 0]), seq=3))
    add("EVENT slider value 135 (no ack)",
        build_payload(T["EVENT"], varint(2) + struct.pack("<h", 135), seq=8))
    add("EVENT hold button UP (ack requested)",
        build_payload(T["EVENT"], varint(1) + bytes([0]), seq=9, ack_req=True))
    add("STATE push with timestamp (battery 3.72 V)",
        build_payload(T["STATE"], varint(3) + struct.pack("<h", 372),
                      seq=4, ts=12345))
    add("SET_MODE poll @100 ms",
        build_payload(T["SET_MODE"], bytes([1]) + struct.pack("<H", 100),
                      seq=10, ack_req=True))
    add("POLL", build_payload(T["POLL"], b"", seq=11))
    add("HEARTBEAT", build_payload(T["HEARTBEAT"], b"", seq=12))
    add("LOG_REQ", build_payload(T["LOG_REQ"], b"", seq=13, ack_req=True))
    add("LOG_PERM granted", build_payload(T["LOG_PERM"], bytes([1]), seq=5))
    add("TIME_REQ token=0xDEADBEEF",
        build_payload(T["TIME_REQ"], struct.pack("<I", 0xDEADBEEF), seq=14))
    add("EVENT, CRC-8 mode",
        build_payload(T["EVENT"], varint(1) + bytes([1]), seq=7,
                      chk=CHK_CRC8, ack_req=True))
    add("EVENT, no checksum",
        build_payload(T["EVENT"], varint(1) + bytes([1]), seq=7,
                      chk=CHK_NONE, ack_req=True))
    return v, blob


def selftest():
    # CRC-8/SMBUS check value
    assert crc8(b"123456789") == 0xF4
    # COBS reference vectors (Cheshire & Baker)
    cases = [
        (b"\x00", b"\x01\x01"),
        (b"\x00\x00", b"\x01\x01\x01"),
        (b"\x11\x22\x00\x33", b"\x03\x11\x22\x02\x33"),
        (b"\x11\x22\x33\x44", b"\x05\x11\x22\x33\x44"),
        (b"\x11\x00\x00\x00", b"\x02\x11\x01\x01\x01"),
    ]
    for raw, enc in cases:
        assert cobs_encode(raw) == enc, (raw, cobs_encode(raw), enc)
        assert cobs_decode(enc) == raw
    big = bytes(range(1, 255))            # 254 non-zero bytes: single 0xFF block
    assert cobs_encode(big) == b"\xff" + big
    assert cobs_decode(cobs_encode(big)) == big
    big2 = bytes([7]) * 600 + b"\x00" + bytes([9]) * 3
    assert cobs_decode(cobs_encode(big2)) == big2
    for n in (0, 1, 127, 128, 300, 16383):
        assert read_varint(varint(n), 0)[0] == n
    vs, _ = vectors()
    for name, payload, wire, _note in vectors()[0]:
        assert 0 not in wire[:-1] and wire[-1] == 0, name
        assert from_wire(wire)["type"] == payload[0], name
    bad = bytearray(vs[5][2])
    bad[2] ^= 0x10
    try:
        from_wire(bytes(bad))
    except ValueError:
        pass
    else:
        raise AssertionError("corruption not detected")
    print("selftest OK")


def cobs_cases():
    """Deterministic COBS test payloads: edge lengths, zero densities, long runs."""
    import random
    rng = random.Random(0x1E5)
    cases = [b"", b"\x00", b"\x00\x00", b"\x01", b"\x11\x22\x00\x33",
             b"\x11\x22\x33\x44", b"\x11\x00\x00\x00"]
    for n in (253, 254, 255, 256, 507, 508, 509, 762):      # around full blocks
        cases.append(bytes([(i % 255) + 1 for i in range(n)]))   # all non-zero
    for n in (1, 2, 63, 64, 127, 128, 200, 300, 511, 1024):
        for zero_pct in (0, 2, 50, 100):
            cases.append(bytes(0 if rng.randrange(100) < zero_pct
                               else rng.randrange(1, 256) for _ in range(n)))
    cases.append(bytes([7]) * 254 + b"\x00" + bytes([9]) * 254)   # zero right after a full block
    cases.append(bytes([7]) * 254 + b"\x00")
    return cases


def _arr(b):
    rows = []
    for i in range(0, len(b), 16):
        rows.append("  " + ", ".join(f"0x{x:02X}" for x in b[i:i + 16]) + ",")
    return "\n".join(rows) if rows else "  0x00,  // (empty)"


def export_cpp(path):
    """Write test/vectors.inc: protocol vectors and COBS cases for the C++ tests."""
    vs, blob = vectors()
    out = ["// GENERATED by tools/levp_ref.py --export-cpp. Do not edit by hand.",
           "// Regenerate with: make vectors", ""]
    out.append(f"static const uint8_t LEV_SCHEMA_BLOB[] = {{\n{_arr(blob)}\n}};")
    out.append("")
    for i, (name, payload, wire, _note) in enumerate(vs):
        out.append(f"static const uint8_t v{i}_payload[] = {{\n{_arr(payload)}\n}};")
        out.append(f"static const uint8_t v{i}_wire[] = {{\n{_arr(wire)}\n}};")
        f = parse_payload(payload)
        out.append(f"static const uint8_t v{i}_body[] = {{\n{_arr(f['body'])}\n}};")
    out.append("")
    out.append("struct LevVector {\n  const char* name;\n"
               "  const uint8_t* payload; uint16_t payloadLen;\n"
               "  const uint8_t* wire; uint16_t wireLen;\n"
               "  uint8_t type, chk, seq; bool ackReq, more, hasTs; uint32_t ts;\n"
               "  const uint8_t* body; uint16_t bodyLen;\n};")
    out.append("static const LevVector LEV_VECTORS[] = {")
    for i, (name, payload, wire, _note) in enumerate(vs):
        f = parse_payload(payload)
        out.append(
            f'  {{"{name}", v{i}_payload, {len(payload)}, v{i}_wire, {len(wire)}, '
            f'0x{f["type"]:02X}, {f["chk"]}, {f["seq"]}, '
            f'{"true" if f["ack_req"] else "false"}, {"true" if f["more"] else "false"}, '
            f'{"true" if f["ts"] is not None else "false"}, {f["ts"] or 0}u, '
            f'v{i}_body, {len(f["body"])}}},')
    out.append("};")
    out.append("static const unsigned LEV_VECTOR_COUNT = sizeof(LEV_VECTORS) / sizeof(LEV_VECTORS[0]);")
    out.append("")
    cc = cobs_cases()
    for i, raw in enumerate(cc):
        out.append(f"static const uint8_t c{i}_raw[] = {{\n{_arr(raw)}\n}};")
        out.append(f"static const uint8_t c{i}_enc[] = {{\n{_arr(cobs_encode(raw))}\n}};")
    out.append("struct LevCobsCase { const uint8_t* raw; uint16_t rawLen; const uint8_t* enc; uint16_t encLen; };")
    out.append("static const LevCobsCase LEV_COBS_CASES[] = {")
    for i, raw in enumerate(cc):
        out.append(f"  {{c{i}_raw, {len(raw)}, c{i}_enc, {len(cobs_encode(raw))}}},")
    out.append("};")
    out.append("static const unsigned LEV_COBS_CASE_COUNT = sizeof(LEV_COBS_CASES) / sizeof(LEV_COBS_CASES[0]);")
    with open(path, "w", newline="\n") as fh:
        fh.write("\n".join(out) + "\n")


def export_tsv(path):
    """Write a dependency-free text export of the vectors for non-C++ test suites (Kotlin).

    Lines (tab separated): S blob_hex | V name payload wire type chk seq ack more hasTs ts body | C raw enc
    """
    vs, blob = vectors()
    out = ["# GENERATED by tools/levp_ref.py --export-tsv. Do not edit by hand.", "S\t" + blob.hex()]
    for name, payload, wire, _note in vs:
        f = parse_payload(payload)
        out.append("\t".join(["V", name, payload.hex(), wire.hex(), str(f["type"]), str(f["chk"]), str(f["seq"]),
                              "1" if f["ack_req"] else "0", "1" if f["more"] else "0",
                              "1" if f["ts"] is not None else "0", str(f["ts"] or 0), f["body"].hex()]))
    for raw in cobs_cases():
        out.append("\t".join(["C", raw.hex(), cobs_encode(raw).hex()]))
    with open(path, "w", newline="\n") as fh:
        fh.write("\n".join(out) + "\n")


def main():
    selftest()
    if "--export-tsv" in sys.argv:
        export_tsv(sys.argv[sys.argv.index("--export-tsv") + 1])
        return
    if "--export-cpp" in sys.argv:
        export_cpp(sys.argv[sys.argv.index("--export-cpp") + 1])
        return
    if "--selftest" in sys.argv:
        return
    vs, blob = vectors()
    print(f"\nschema blob ({len(blob)} bytes):\n  {hx(blob)}\n")
    for name, payload, wire, note in vs:
        print(f"## {name}")
        print(f"payload ({len(payload)} B): {hx(payload)}")
        print(f"wire    ({len(wire)} B): {hx(wire)}\n")


if __name__ == "__main__":
    main()
