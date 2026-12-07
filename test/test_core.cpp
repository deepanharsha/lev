// SPDX-License-Identifier: LGPL-2.1-or-later
// Host-side tests for the portable core (src/core). No framework needed.
// Build and run with `make test` (uses AddressSanitizer and UBSan).
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/core/LevCodec.h"
#include "../src/core/LevFrame.h"
#include "vectors.inc"  // generated from tools/levp_ref.py

static unsigned g_checks = 0, g_failed = 0;
#define CHECK(cond)                                                          \
  do {                                                                       \
    g_checks++;                                                              \
    if (!(cond)) {                                                           \
      g_failed++;                                                            \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                 \
    }                                                                        \
  } while (0)
#define CHECK_MSG(cond, ...)                                                 \
  do {                                                                       \
    g_checks++;                                                              \
    if (!(cond)) {                                                           \
      g_failed++;                                                            \
      printf("FAIL %s:%d: %s -- ", __FILE__, __LINE__, #cond);               \
      printf(__VA_ARGS__);                                                   \
      printf("\n");                                                          \
    }                                                                        \
  } while (0)

// Small deterministic PRNG (xorshift32) so runs are reproducible.
static uint32_t g_rng = 0x2545F491u;
static uint32_t rnd() {
  g_rng ^= g_rng << 13;
  g_rng ^= g_rng >> 17;
  g_rng ^= g_rng << 5;
  return g_rng;
}

// Feeds a whole buffer to the decoder; returns the result of the last
// non-NONE event (so a single frame returns FRAME or ERROR).
static LevRxResult feedAll(LevCobsDecoder& d, const uint8_t* p, size_t n) {
  LevRxResult last = LEV_RX_NONE;
  for (size_t i = 0; i < n; i++) {
    LevRxResult r = d.feed(p[i]);
    if (r != LEV_RX_NONE) last = r;
  }
  return last;
}

// ---------------------------------------------------------------------------
static void testChecksums() {
  const uint8_t s[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  CHECK(levCrc8(s, 9) == 0xF4);  // CRC-8/SMBUS check value
  CHECK(levXor8(s, 9) == 0x31);
  CHECK(levXor8(s, 0) == 0);
  CHECK(levCrc8(s, 0) == 0);
}

static void testVarint() {
  uint8_t b[2];
  for (uint32_t v = 0; v <= 16383; v++) {
    uint8_t* e = levPutVarint(b, (uint16_t)v);
    uint16_t out = 0xFFFF;
    uint8_t used = levGetVarint(b, (uint16_t)(e - b), &out);
    CHECK_MSG(used == (v < 128 ? 1 : 2) && out == v, "v=%u", v);
    if (g_failed) return;
  }
  uint16_t out;
  const uint8_t trunc[] = {0x80};
  CHECK(levGetVarint(trunc, 1, &out) == 0);
  const uint8_t toolong[] = {0x80, 0x80};
  CHECK(levGetVarint(toolong, 2, &out) == 0);
  CHECK(levGetVarint(trunc, 0, &out) == 0);
}

// Reference vectors from the COBS paper (Cheshire & Baker), 0x00-terminated.
static void testCobsPaper() {
  struct { const uint8_t raw[8]; uint8_t n; const uint8_t enc[10]; uint8_t m; } t[] = {
    {{0x00}, 1, {0x01, 0x01, 0x00}, 3},
    {{0x00, 0x00}, 2, {0x01, 0x01, 0x01, 0x00}, 4},
    {{0x11, 0x22, 0x00, 0x33}, 4, {0x03, 0x11, 0x22, 0x02, 0x33, 0x00}, 6},
    {{0x11, 0x22, 0x33, 0x44}, 4, {0x05, 0x11, 0x22, 0x33, 0x44, 0x00}, 6},
    {{0x11, 0x00, 0x00, 0x00}, 4, {0x02, 0x11, 0x01, 0x01, 0x01, 0x00}, 6},
  };
  for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
    uint8_t buf[LEV_COBS_BUF(8)];
    memcpy(buf + 1, t[i].raw, t[i].n);
    uint16_t n = levCobsEncodeInPlace(buf, t[i].n, sizeof(buf));
    CHECK(n == t[i].m && memcmp(buf, t[i].enc, t[i].m) == 0);
  }
}

// Encoder and decoder against the Python reference, byte for byte.
static void testCobsCases() {
  static uint8_t enc[LEV_COBS_BUF(1024) + 8];
  static uint8_t rx[1024];
  LevCobsDecoder d;
  d.init(rx, sizeof(rx));
  for (unsigned i = 0; i < LEV_COBS_CASE_COUNT; i++) {
    const LevCobsCase& c = LEV_COBS_CASES[i];
    // encode
    memcpy(enc + 1, c.raw, c.rawLen);
    uint16_t n = levCobsEncodeInPlace(enc, c.rawLen, sizeof(enc));
    CHECK_MSG(n == c.encLen + 1 && memcmp(enc, c.enc, c.encLen) == 0 && enc[n - 1] == 0,
              "encode case %u (len %u)", i, c.rawLen);
    // decode the reference bytes plus delimiter
    memcpy(enc, c.enc, c.encLen);
    enc[c.encLen] = 0;
    CHECK_MSG(feedAll(d, enc, c.encLen + 1) == LEV_RX_FRAME && d.length() == c.rawLen &&
                  memcmp(d.data(), c.raw, c.rawLen) == 0,
              "decode case %u (len %u)", i, c.rawLen);
    // alternative encoding: an extra 0x01 after a final full 254-byte block is
    // legal COBS and must decode to the same payload
    if (c.rawLen >= 254 && c.encLen >= 255 && c.enc[c.encLen - 255] == 0xFF &&
        c.enc[c.encLen - 1] != 0 && c.rawLen % 254 == 0) {
      memcpy(enc, c.enc, c.encLen);
      enc[c.encLen] = 0x01;
      enc[c.encLen + 1] = 0;
      CHECK_MSG(feedAll(d, enc, c.encLen + 2) == LEV_RX_FRAME && d.length() == c.rawLen &&
                    memcmp(d.data(), c.raw, c.rawLen) == 0,
                "alt-encoding case %u", i);
    }
  }
  // too small a buffer is refused, not overrun
  uint8_t small[8] = {0};
  CHECK(levCobsEncodeInPlace(small, 10, sizeof(small)) == 0);
}

static void testDecoderEdges() {
  uint8_t rx[64];
  LevCobsDecoder d;
  d.init(rx, sizeof(rx));
  // empty frames are ignored
  const uint8_t zeros[] = {0, 0, 0, 0};
  CHECK(feedAll(d, zeros, sizeof(zeros)) == LEV_RX_NONE);
  // truncated block (code says 4 bytes, delimiter arrives after 2)
  const uint8_t trunc[] = {0x05, 0x11, 0x22, 0x00};
  CHECK(feedAll(d, trunc, sizeof(trunc)) == LEV_RX_ERROR);
  // a good frame right after the damage is accepted (resync on 0x00)
  const uint8_t good[] = {0x03, 0x11, 0x22, 0x00};
  CHECK(feedAll(d, good, sizeof(good)) == LEV_RX_FRAME && d.length() == 2 &&
        d.data()[0] == 0x11 && d.data()[1] == 0x22);
  // oversize frame: 100 data bytes into a 64-byte buffer
  uint8_t big[102];
  big[0] = 101;
  memset(big + 1, 0x5A, 100);
  big[101] = 0;
  CHECK(feedAll(d, big, sizeof(big)) == LEV_RX_ERROR);
  CHECK(feedAll(d, good, sizeof(good)) == LEV_RX_FRAME && d.length() == 2);
  // exactly cap bytes fit
  uint8_t fit[66];
  fit[0] = 64 + 1 > 255 ? 255 : 65;
  memset(fit + 1, 0x33, 64);
  fit[65] = 0;
  CHECK(feedAll(d, fit, 66) == LEV_RX_FRAME && d.length() == 64);
  // length-0 payload ("01 00") is a frame of zero bytes, not an ignored one
  const uint8_t emptyPayload[] = {0x01, 0x00};
  CHECK(feedAll(d, emptyPayload, 2) == LEV_RX_FRAME && d.length() == 0);
  // an embedded zero implied after a short block overflowing the buffer
  uint8_t zz[70];
  memset(zz, 0x01, sizeof(zz) - 1);  // 69 blocks of "code 1" -> 68 zeros decoded
  zz[69] = 0;
  CHECK(feedAll(d, zz, sizeof(zz)) == LEV_RX_ERROR);
}

// The protocol vectors: parse, build and in-place build must match Python.
static void testProtocolVectors() {
  static uint8_t rx[LEV_FRAME_ABSOLUTE_MAX];
  static uint8_t tx[LEV_COBS_BUF(LEV_FRAME_ABSOLUTE_MAX)];
  LevCobsDecoder d;
  d.init(rx, sizeof(rx));
  for (unsigned i = 0; i < LEV_VECTOR_COUNT; i++) {
    const LevVector& v = LEV_VECTORS[i];
    // wire -> payload
    CHECK_MSG(feedAll(d, v.wire, v.wireLen) == LEV_RX_FRAME && d.length() == v.payloadLen &&
                  memcmp(d.data(), v.payload, v.payloadLen) == 0,
              "decode: %s", v.name);
    // payload -> fields
    LevFrame f;
    CHECK_MSG(levFrameParse(d.data(), d.length(), &f) == LEV_PARSE_OK, "parse: %s", v.name);
    CHECK_MSG(f.type == v.type && f.chk == v.chk && f.seq == v.seq && f.ackReq == v.ackReq &&
                  f.more == v.more && f.hasTs == v.hasTs && f.ts == v.ts &&
                  f.bodyLen == v.bodyLen && memcmp(f.body, v.body, v.bodyLen) == 0,
              "fields: %s", v.name);
    // fields -> wire, two ways
    LevFrameSpec s = {v.type, v.seq, v.chk, v.ackReq, v.more, v.hasTs, v.ts};
    uint16_t n = levFrameBuild(tx, sizeof(tx), s, v.body, v.bodyLen);
    CHECK_MSG(n == v.wireLen && memcmp(tx, v.wire, v.wireLen) == 0, "build: %s", v.name);
    uint16_t idx = levFrameBegin(tx, s);
    memcpy(tx + idx, v.body, v.bodyLen);
    n = levFrameEnd(tx, sizeof(tx), (uint16_t)(idx + v.bodyLen));
    CHECK_MSG(n == v.wireLen && memcmp(tx, v.wire, v.wireLen) == 0, "in-place: %s", v.name);
  }
}

// Any single flipped bit in a checksummed payload must be detected.
static void testChecksumDetection() {
  for (unsigned i = 0; i < LEV_VECTOR_COUNT; i++) {
    const LevVector& v = LEV_VECTORS[i];
    if (v.chk == LEV_CHK_NONE) continue;
    uint8_t p[LEV_FRAME_ABSOLUTE_MAX];
    for (uint16_t byte = 0; byte < v.payloadLen; byte++) {
      if (byte == 1) continue;  // FLAGS selects the checksum mode / layout itself
      for (int bit = 0; bit < 8; bit++) {
        memcpy(p, v.payload, v.payloadLen);
        p[byte] ^= (uint8_t)(1u << bit);
        LevFrame f;
        CHECK_MSG(levFrameParse(p, v.payloadLen, &f) == LEV_PARSE_CHECKSUM,
                  "%s byte %u bit %d not detected", v.name, byte, bit);
      }
    }
  }
}

static void testParseRejects() {
  LevFrame f;
  const uint8_t shortF[] = {0x10, 0x01};
  CHECK(levFrameParse(shortF, 2, &f) == LEV_PARSE_SHORT);
  const uint8_t reserved[] = {0x10, 0x20, 0x00};  // reserved flag bit 5
  CHECK(levFrameParse(reserved, 3, &f) == LEV_PARSE_RESERVED);
  const uint8_t mode3[] = {0x10, 0x03, 0x00, 0x00};  // checksum mode 3
  CHECK(levFrameParse(mode3, 4, &f) == LEV_PARSE_RESERVED);
  const uint8_t tsShort[] = {0x10, 0x10, 0x00, 0x01, 0x02};  // TS set, only 2 ts bytes
  CHECK(levFrameParse(tsShort, 5, &f) == LEV_PARSE_SHORT);
  const uint8_t chkShort[] = {0x10, 0x01, 0x00};  // XOR-8 set but no checksum byte
  CHECK(levFrameParse(chkShort, 3, &f) == LEV_PARSE_SHORT);
}

static void testBuildLimits() {
  uint8_t tx[LEV_COBS_BUF(LEV_MAX_FRAME)];
  uint8_t body[LEV_MAX_FRAME];
  memset(body, 0xAA, sizeof(body));
  LevFrameSpec s = {0x10, 1, LEV_CHK_XOR8, false, false, false, 0};
  // largest body that fits a max-size payload: header 3 + body + checksum 1
  uint16_t maxBody = (uint16_t)(LEV_MAX_FRAME - 4);
  CHECK(levFrameBuild(tx, sizeof(tx), s, body, maxBody) != 0);
  uint8_t small[16];
  CHECK(levFrameBuild(small, sizeof(small), s, body, 40) == 0);
  CHECK(levFrameBuild(small, sizeof(small), s, body, 4) != 0);
}

// Random frames survive build -> byte-wise decode -> parse, in every mode.
static void testRoundTripRandom() {
  static uint8_t tx[LEV_COBS_BUF(LEV_FRAME_ABSOLUTE_MAX)];
  static uint8_t rx[LEV_FRAME_ABSOLUTE_MAX];
  static uint8_t body[LEV_FRAME_ABSOLUTE_MAX];
  LevCobsDecoder d;
  d.init(rx, sizeof(rx));
  for (int iter = 0; iter < 5000; iter++) {
    LevFrameSpec s;
    s.type = (uint8_t)rnd();
    s.seq = (uint8_t)rnd();
    s.chk = (uint8_t)(rnd() % 3);
    s.ackReq = rnd() & 1;
    s.more = rnd() & 1;
    s.hasTs = rnd() & 1;
    s.ts = rnd();
    uint16_t hdr = s.hasTs ? 7 : 3, ck = s.chk ? 1 : 0;
    uint16_t maxBody = (uint16_t)(LEV_FRAME_ABSOLUTE_MAX - hdr - ck);
    uint16_t bodyLen = (uint16_t)(rnd() % (maxBody + 1));
    uint32_t zeroPct = rnd() % 4 == 0 ? 90 : (rnd() % 4 == 0 ? 0 : 10);
    for (uint16_t i = 0; i < bodyLen; i++)
      body[i] = (rnd() % 100 < zeroPct) ? 0 : (uint8_t)(1 + rnd() % 255);
    uint16_t n = levFrameBuild(tx, sizeof(tx), s, body, bodyLen);
    CHECK(n != 0);
    if (!n) return;
    for (uint16_t i = 0; i + 1 < n; i++) CHECK(tx[i] != 0);
    CHECK(tx[n - 1] == 0);
    CHECK(feedAll(d, tx, n) == LEV_RX_FRAME);
    LevFrame f;
    CHECK(levFrameParse(d.data(), d.length(), &f) == LEV_PARSE_OK);
    CHECK(f.type == s.type && f.seq == s.seq && f.chk == s.chk && f.ackReq == s.ackReq &&
          f.more == s.more && f.hasTs == s.hasTs && (!s.hasTs || f.ts == s.ts) &&
          f.bodyLen == bodyLen && memcmp(f.body, body, bodyLen) == 0);
    if (g_failed) return;
  }
}

// Noise, then a valid frame: the receiver must resynchronise on the delimiter.
static void testResync() {
  uint8_t rx[LEV_FRAME_ABSOLUTE_MAX];
  LevCobsDecoder d;
  d.init(rx, sizeof(rx));
  for (unsigned vi = 0; vi < LEV_VECTOR_COUNT; vi++) {
    const LevVector& v = LEV_VECTORS[vi];
    for (int iter = 0; iter < 200; iter++) {
      uint8_t junk[300];
      uint16_t jn = (uint16_t)(rnd() % sizeof(junk));
      for (uint16_t i = 0; i < jn; i++) junk[i] = (uint8_t)rnd();
      feedAll(d, junk, jn);
      d.feed(0x00);  // sender's leading delimiter (PROTOCOL.md 4.1)
      CHECK(feedAll(d, v.wire, v.wireLen) == LEV_RX_FRAME && d.length() == v.payloadLen &&
            memcmp(d.data(), v.payload, v.payloadLen) == 0);
    }
  }
}

// Arbitrary bytes into decoder + parser: must never crash or overrun
// (ASan/UBSan enforce this) and must keep producing sane results.
static void testFuzz() {
  uint8_t rx[LEV_MAX_FRAME];
  LevCobsDecoder d;
  d.init(rx, sizeof(rx));
  unsigned frames = 0, errors = 0, parsedOk = 0;
  for (uint32_t i = 0; i < 3000000; i++) {
    uint8_t b = (uint8_t)rnd();
    if (rnd() % 16 == 0) b = 0;  // frequent delimiters so frames complete
    LevRxResult r = d.feed(b);
    if (r == LEV_RX_FRAME) {
      frames++;
      CHECK(d.length() <= sizeof(rx));
      LevFrame f;
      if (levFrameParse(d.data(), d.length(), &f) == LEV_PARSE_OK) {
        parsedOk++;
        CHECK(f.body >= d.data() && f.body + f.bodyLen <= d.data() + d.length());
      }
    } else if (r == LEV_RX_ERROR) {
      errors++;
    }
  }
  CHECK(frames > 100 && errors > 1000);
  printf("  fuzz: %u frames, %u decoder errors, %u parsed OK\n", frames, errors, parsedOk);
}

// Corrupt valid frames in realistic ways (bit flips, dropped, inserted and
// duplicated bytes). Nothing may crash; every frame that still parses must have
// passed its checksum, and a clean frame afterwards must always get through.
static void testMutation() {
  uint8_t rx[LEV_MAX_FRAME];
  LevCobsDecoder d;
  d.init(rx, sizeof(rx));
  unsigned survived = 0, total = 0;
  for (unsigned vi = 0; vi < LEV_VECTOR_COUNT; vi++) {
    const LevVector& v = LEV_VECTORS[vi];
    if (v.wireLen > LEV_MAX_FRAME) continue;
    for (int iter = 0; iter < 2000; iter++) {
      uint8_t w[LEV_COBS_BUF(LEV_FRAME_ABSOLUTE_MAX)];
      uint16_t n = v.wireLen;
      memcpy(w, v.wire, n);
      switch (rnd() % 4) {
        case 0: w[rnd() % (n - 1)] ^= (uint8_t)(1u << (rnd() % 8)); break;           // bit flip
        case 1: { uint16_t k = (uint16_t)(rnd() % (n - 1)); memmove(w + k, w + k + 1, n - k - 1); n--; break; }  // drop
        case 2: { uint16_t k = (uint16_t)(rnd() % (n - 1)); memmove(w + k + 1, w + k, n - k); w[k] = (uint8_t)rnd(); n++; break; }  // insert
        default: { uint16_t k = (uint16_t)(rnd() % (n - 1)); memmove(w + k + 1, w + k, n - k); n++; break; }  // duplicate
      }
      total++;
      LevRxResult r = LEV_RX_NONE;
      for (uint16_t i = 0; i < n; i++) {
        LevRxResult x = d.feed(w[i]);
        if (x != LEV_RX_NONE) r = x;
      }
      if (r == LEV_RX_FRAME) {
        LevFrame f;
        if (levFrameParse(d.data(), d.length(), &f) == LEV_PARSE_OK) survived++;
      }
      // a clean frame always gets through afterwards
      d.feed(0x00);
      CHECK(feedAll(d, v.wire, v.wireLen) == LEV_RX_FRAME && d.length() == v.payloadLen);
    }
  }
  // Weak checksums (XOR-8, or none) let some corruption through; just report it.
  printf("  mutation: %u of %u corrupted frames still parsed\n", survived, total);
}

int main() {
  struct { const char* name; void (*fn)(); } tests[] = {
    {"checksums", testChecksums},
    {"varint", testVarint},
    {"cobs paper vectors", testCobsPaper},
    {"cobs python cases", testCobsCases},
    {"decoder edge cases", testDecoderEdges},
    {"protocol vectors", testProtocolVectors},
    {"checksum detection", testChecksumDetection},
    {"parse rejects", testParseRejects},
    {"build limits", testBuildLimits},
    {"random round trip", testRoundTripRandom},
    {"resync after noise", testResync},
    {"fuzz", testFuzz},
    {"mutation", testMutation},
  };
  for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
    unsigned before = g_failed;
    tests[i].fn();
    printf("%s %s\n", g_failed == before ? "ok  " : "FAIL", tests[i].name);
  }
  printf("%u checks, %u failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
