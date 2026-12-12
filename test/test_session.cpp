// SPDX-License-Identifier: LGPL-2.1-or-later
// Host-side tests for the session engine (src/core/LevSession). A simulated app
// talks to the real session through bytes only, against a fake device and a
// fake clock. Handshake bytes are compared with the Python reference vectors.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/core/LevCodec.h"
#include "../src/core/LevFrame.h"
#include "../src/core/LevSession.h"
#include "vectors.inc"  // generated from tools/levp_ref.py

static unsigned g_checks = 0, g_failed = 0;
#define CHECK(cond)                                                 \
  do {                                                              \
    g_checks++;                                                     \
    if (!(cond)) {                                                  \
      g_failed++;                                                   \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
    }                                                               \
  } while (0)

static uint32_t g_rng = 0x1234ABCDu;
static uint32_t rnd() {
  g_rng ^= g_rng << 13;
  g_rng ^= g_rng >> 17;
  g_rng ^= g_rng << 5;
  return g_rng;
}

// ---------------------------------------------------------------------------
// Fake device + simulated app

static const int MAXOUT = 128;
static const uint16_t kSchemaRev = 0xA1B2;

struct Rx {  // one decoded frame the session sent
  uint8_t type, seq, chk;
  bool ackReq, more, hasTs;
  uint32_t ts;
  uint8_t body[LEV_FRAME_ABSOLUTE_MAX];
  uint16_t bodyLen;
  uint16_t payloadLen;
};

struct Rig {
  uint32_t* clock;
  LevSession s;
  uint8_t rxb[LEV_MAX_FRAME];
  uint8_t txb[LEV_COBS_BUF(LEV_MAX_FRAME)];
  LevSessionConfig cfg;
  LevHooks hooks;
  LevShared ownShared;
  LevShared* shared;

  // fake device state
  bool pressed;
  int slider;
  int applyCalls, releaseCount, connectCount, disconnectCount, closeCount, customCalls;
  uint16_t lastVarLen;
  bool logAllow;
  int extraEntries;  // extra STATE entries, to force multi-frame snapshots
  uint8_t token[8];
  uint8_t uid[6];

  // captured output
  struct { uint8_t w[LEV_COBS_BUF(LEV_MAX_FRAME)]; uint16_t n; } out[MAXOUT];
  int nout;
  int outOverflow;
  bool writeOk;
  Rx rx[MAXOUT];
  int nrx;
  bool checkSeq;
  uint8_t nextSeq;
};

static Rig g_a, g_b;  // two rigs so the "one session at a time" rule can be tested

// ---- hooks
static uint32_t hMillis(void* c) { return *((Rig*)c)->clock; }
static bool hWrite(void* c, const uint8_t* w, uint16_t n) {
  Rig* r = (Rig*)c;
  if (!r->writeOk) return false;
  if (r->nout >= MAXOUT) {
    r->outOverflow++;
    return true;
  }
  memcpy(r->out[r->nout].w, w, n);
  r->out[r->nout].n = n;
  r->nout++;
  return true;
}
static uint16_t hSchemaRev(void*) { return kSchemaRev; }
static uint16_t hSchemaSize(void*) { return (uint16_t)sizeof(LEV_SCHEMA_BLOB); }
static uint16_t hSchemaRead(void*, uint16_t off, uint8_t* out, uint16_t max) {
  if (off >= sizeof(LEV_SCHEMA_BLOB)) return 0;
  uint16_t n = (uint16_t)(sizeof(LEV_SCHEMA_BLOB) - off);
  if (n > max) n = max;
  memcpy(out, LEV_SCHEMA_BLOB + off, n);
  return n;
}
static int16_t hValueLen(void*, uint16_t id) {
  switch (id) {
    case 1: return 1;     // hold button
    case 2: return 2;     // slider 0..180
    case 3: return 2;     // read-only readout
    case 9: return 255;   // variable-length text
    default: return -1;
  }
}
static uint8_t hApply(void* c, uint16_t id, const uint8_t* v, uint8_t len) {
  Rig* r = (Rig*)c;
  r->applyCalls++;
  if (id == 1) {
    r->pressed = v[0] != 0;
    return LEV_S_OK;
  }
  if (id == 2) {
    int x = (int16_t)(v[0] | (v[1] << 8));
    if (x < 0 || x > 180) return LEV_S_OUT_OF_RANGE;
    r->slider = x;
    return LEV_S_OK;
  }
  if (id == 9) {
    r->lastVarLen = len;
    return LEV_S_OK;
  }
  return LEV_S_UNSUPPORTED;  // id 3 is read-only
}
static uint16_t hStateFill(void* c, uint16_t* cursor, uint8_t* body, uint16_t cap, bool* more) {
  Rig* r = (Rig*)c;
  const int total = 2 + r->extraEntries;
  uint8_t* p = body;
  while ((int)*cursor < total) {
    uint8_t* q = p;
    uint16_t id = *cursor == 0 ? 2 : (*cursor == 1 ? 3 : (uint16_t)(100 + (*cursor - 2)));
    int16_t val = *cursor == 0 ? 90 : (*cursor == 1 ? 372 : (int16_t)*cursor);
    q = levPutVarint(q, id);
    if ((uint16_t)((q - body) + 2) > cap) break;
    *q++ = (uint8_t)val;
    *q++ = (uint8_t)(val >> 8);
    p = q;
    (*cursor)++;
  }
  *more = (int)*cursor < total;
  return (uint16_t)(p - body);
}
static bool hDeadman(void* c) { return ((Rig*)c)->pressed; }
static void hRelease(void* c) {
  Rig* r = (Rig*)c;
  r->pressed = false;
  r->releaseCount++;
}
static bool hLogPerm(void* c) { return ((Rig*)c)->logAllow; }
static void hConnect(void* c) { ((Rig*)c)->connectCount++; }
static void hDisconnect(void* c) { ((Rig*)c)->disconnectCount++; }
static uint8_t hCustom(void* c, uint8_t, const uint8_t*, uint16_t) {
  ((Rig*)c)->customCalls++;
  return LEV_S_OK;
}
static void hClose(void* c) { ((Rig*)c)->closeCount++; }

// ---- rig setup
static void rigInit(Rig& r, uint32_t* clock, LevShared* shared) {
  memset(&r, 0, sizeof(r));
  r.clock = clock;
  r.writeOk = true;
  r.checkSeq = true;
  r.slider = 90;
  memcpy(r.token, "1234", 4);
  const uint8_t uid[6] = {0x24, 0x0A, 0xC4, 0x12, 0x34, 0x56};
  memcpy(r.uid, uid, 6);
  levSessionConfigDefaults(&r.cfg);
  r.cfg.maxFrame = 128;
  r.cfg.chkMode = LEV_CHK_XOR8;
  r.cfg.caps = LEV_CAP_LOGGING | LEV_CAP_POLL | LEV_CAP_TIMESTAMPS | LEV_CAP_SCHEMA_PUSH;  // 0x000F
  r.cfg.token = r.token;
  r.cfg.tokenLen = 4;
  r.cfg.uid = r.uid;
  r.cfg.uidLen = 6;
  r.cfg.fwVersion = "1.0.0";
  r.cfg.deviceName = "Rover";
  r.hooks.ctx = &r;
  r.hooks.millis = hMillis;
  r.hooks.write = hWrite;
  r.hooks.schemaRev = hSchemaRev;
  r.hooks.schemaSize = hSchemaSize;
  r.hooks.schemaRead = hSchemaRead;
  r.hooks.controlValueLen = hValueLen;
  r.hooks.applyEvent = hApply;
  r.hooks.stateFill = hStateFill;
  r.hooks.deadmanActive = hDeadman;
  r.hooks.releaseDeadman = hRelease;
  r.hooks.logPermission = hLogPerm;
  r.hooks.onConnect = hConnect;
  r.hooks.onDisconnect = hDisconnect;
  r.hooks.customFrame = hCustom;
  r.hooks.closeLink = hClose;
  r.shared = shared ? shared : &r.ownShared;
  levSharedInit(r.shared);
}
static void rigStart(Rig& r) {
  r.s.init(&r.cfg, &r.hooks, r.shared, r.rxb, r.txb);
  r.s.linkUp();
}

// Decodes everything the session wrote into r.rx[], then clears the raw output.
static void collect(Rig& r) {
  static uint8_t buf[LEV_FRAME_ABSOLUTE_MAX];
  r.nrx = 0;
  for (int i = 0; i < r.nout; i++) {
    LevCobsDecoder d;
    d.init(buf, sizeof(buf));
    LevRxResult res = LEV_RX_NONE;
    for (uint16_t k = 0; k < r.out[i].n; k++) {
      LevRxResult x = d.feed(r.out[i].w[k]);
      if (x != LEV_RX_NONE) res = x;
    }
    CHECK(res == LEV_RX_FRAME);
    LevFrame f;
    CHECK(levFrameParse(d.data(), d.length(), &f) == LEV_PARSE_OK);
    Rx& x = r.rx[r.nrx++];
    x.type = f.type;
    x.seq = f.seq;
    x.chk = f.chk;
    x.ackReq = f.ackReq;
    x.more = f.more;
    x.hasTs = f.hasTs;
    x.ts = f.ts;
    x.bodyLen = f.bodyLen;
    x.payloadLen = d.length();
    memcpy(x.body, f.body, f.bodyLen);
    if (r.checkSeq) {  // our own frames are numbered 0,1,2,... and restart at WELCOME
      if (f.type == LEV_T_WELCOME) r.nextSeq = 0;
      CHECK(f.seq == r.nextSeq);
      r.nextSeq = (uint8_t)(f.seq + 1);
    }
  }
  r.nout = 0;
}

static void appSend(Rig& r, uint8_t type, uint8_t seq, const uint8_t* body, uint16_t n,
                    bool ackReq = false, uint8_t chk = LEV_CHK_XOR8) {
  uint8_t buf[LEV_COBS_BUF(LEV_FRAME_ABSOLUTE_MAX)];
  LevFrameSpec s = {type, seq, chk, ackReq, false, false, 0};
  uint16_t w = levFrameBuild(buf, sizeof(buf), s, body, n);
  CHECK(w != 0);
  for (uint16_t i = 0; i < w; i++) r.s.onByte(buf[i]);
}

static void sendHelloN(Rig& r, const uint8_t* token, uint8_t tl, uint8_t major = 1,
                       uint16_t maxFrame = 128, uint8_t seq = 0) {
  uint8_t b[64];
  uint8_t n = 0;
  b[n++] = 'L'; b[n++] = 'E'; b[n++] = 'V';
  b[n++] = major;
  b[n++] = 0;
  b[n++] = (uint8_t)maxFrame;
  b[n++] = (uint8_t)(maxFrame >> 8);
  b[n++] = LEV_CHK_XOR8;
  b[n++] = tl;
  memcpy(b + n, token, tl);
  n = (uint8_t)(n + tl);
  appSend(r, LEV_T_HELLO, seq, b, n);
}
static void sendHello(Rig& r, const char* token, uint8_t major = 1, uint16_t maxFrame = 128,
                      uint8_t seq = 0) {
  sendHelloN(r, (const uint8_t*)token, (uint8_t)strlen(token), major, maxFrame, seq);
}

static void sendSchemaResp(Rig& r, bool accept, uint8_t seq = 1, uint16_t rev = kSchemaRev,
                           bool ackReq = true) {
  const uint8_t b[3] = {(uint8_t)rev, (uint8_t)(rev >> 8), (uint8_t)(accept ? 1 : 0)};
  appSend(r, LEV_T_SCHEMA_RESP, seq, b, 3, ackReq);
}

static void sendEvent(Rig& r, uint8_t seq, uint16_t id, int16_t v, bool ackReq = true) {
  uint8_t b[8];
  uint8_t* p = levPutVarint(b, id);
  if (id == 1) {
    *p++ = (uint8_t)v;
  } else {
    *p++ = (uint8_t)v;
    *p++ = (uint8_t)(v >> 8);
  }
  appSend(r, LEV_T_EVENT, seq, b, (uint16_t)(p - b), ackReq);
}

// Brings a rig to READY and clears the captured output.
static void connect(Rig& r, const char* token = "1234", uint16_t maxFrame = 128) {
  rigStart(r);
  sendHello(r, token, 1, maxFrame);
  sendSchemaResp(r, true, 200);  // high seq: tests below can reuse small ones freely
  collect(r);
}

static const LevVector* findVector(const char* name) {
  for (unsigned i = 0; i < LEV_VECTOR_COUNT; i++)
    if (strcmp(LEV_VECTORS[i].name, name) == 0) return &LEV_VECTORS[i];
  return 0;
}
static bool wireEquals(const Rig& r, int i, const LevVector* v) {
  return r.out[i].n == v->wireLen && memcmp(r.out[i].w, v->wire, v->wireLen) == 0;
}

// ---------------------------------------------------------------------------
static void testHandshakeMatchesPython() {
  uint32_t clk = 5000;
  rigInit(g_a, &clk, 0);
  rigStart(g_a);
  const LevVector* hello = findVector("HELLO");
  const LevVector* welcome = findVector("WELCOME (OK)");
  const LevVector* schema = findVector("SCHEMA (1 chunk)");
  const LevVector* resp = findVector("SCHEMA_RESP accept");
  const LevVector* state = findVector("STATE initial snapshot");
  CHECK(hello && welcome && schema && resp && state);
  for (uint16_t i = 0; i < hello->wireLen; i++) g_a.s.onByte(hello->wire[i]);
  CHECK(g_a.nout == 2);
  CHECK(wireEquals(g_a, 0, welcome));  // byte-for-byte what tools/levp_ref.py produces
  CHECK(wireEquals(g_a, 1, schema));
  CHECK(g_a.s.state() == LEV_ST_AWAIT_SCHEMA);
  CHECK(!g_a.s.ready());
  collect(g_a);

  for (uint16_t i = 0; i < resp->wireLen; i++) g_a.s.onByte(resp->wire[i]);
  CHECK(g_a.nout == 2);
  collect(g_a);
  CHECK(g_a.rx[0].type == LEV_T_ACK && g_a.rx[0].bodyLen == 2 && g_a.rx[0].body[0] == 1 &&
        g_a.rx[0].body[1] == LEV_S_OK);
  CHECK(g_a.rx[1].type == LEV_T_STATE && g_a.rx[1].hasTs && g_a.rx[1].ts == 5000);
  CHECK(g_a.rx[1].bodyLen == state->bodyLen && memcmp(g_a.rx[1].body, state->body, state->bodyLen) == 0);
  CHECK(g_a.s.state() == LEV_ST_READY && g_a.s.ready());
  CHECK(g_a.connectCount == 1);
}

static void testAuthLockout() {
  uint32_t clk = 1000;
  rigInit(g_a, &clk, 0);
  rigStart(g_a);
  for (int i = 0; i < 3; i++) {
    sendHello(g_a, "9999");
    collect(g_a);
    CHECK(g_a.nrx == 1 && g_a.rx[0].type == LEV_T_WELCOME && g_a.rx[0].body[0] == LEV_W_BAD_TOKEN);
    CHECK(g_a.rx[0].bodyLen == 5 && g_a.rx[0].body[1] == 1 && g_a.rx[0].body[2] == 0);
  }
  CHECK(g_a.closeCount == 3);
  CHECK(g_a.s.state() == LEV_ST_IDLE);
  // locked out, even with the right token
  sendHello(g_a, "1234");
  collect(g_a);
  CHECK(g_a.nrx == 1 && g_a.rx[0].body[0] == LEV_W_LOCKED_OUT);
  CHECK(g_a.rx[0].body[3] == 30 && g_a.rx[0].body[4] == 0);  // retry_after_s = 30
  clk += 10000;
  sendHello(g_a, "1234");
  collect(g_a);
  CHECK(g_a.rx[0].body[0] == LEV_W_LOCKED_OUT && g_a.rx[0].body[3] == 20);
  clk += 19999;  // 1 ms before the lockout ends
  sendHello(g_a, "1234");
  collect(g_a);
  CHECK(g_a.rx[0].body[0] == LEV_W_LOCKED_OUT && g_a.rx[0].body[3] == 1);
  clk += 1;
  sendHello(g_a, "1234");
  collect(g_a);
  CHECK(g_a.rx[0].body[0] == LEV_W_OK);
  CHECK(g_a.shared->failures == 0 && !g_a.shared->locked);

  // a success resets the counter: bad, bad, good, bad, bad -> still not locked
  rigInit(g_a, &clk, 0);
  rigStart(g_a);
  sendHello(g_a, "x"); sendHello(g_a, "y");
  sendHello(g_a, "1234");
  sendHello(g_a, "x"); sendHello(g_a, "y");
  collect(g_a);
  CHECK(g_a.nrx >= 5 && !g_a.shared->locked);
  sendHello(g_a, "z");  // third in a row after the reset
  CHECK(g_a.shared->locked);

  // length matters: a prefix or an extension of the token is wrong
  rigInit(g_a, &clk, 0);
  rigStart(g_a);
  sendHello(g_a, "123");
  sendHello(g_a, "12345");
  sendHello(g_a, "");
  collect(g_a);
  for (int i = 0; i < g_a.nrx; i++) CHECK(g_a.rx[i].body[0] == LEV_W_BAD_TOKEN);

  // binary tokens: trailing zero bytes count, so {1,2} is not {1,2,0}
  rigInit(g_a, &clk, 0);
  const uint8_t bin[3] = {1, 2, 0};
  g_a.cfg.token = bin;
  g_a.cfg.tokenLen = 3;
  g_a.cfg.maxAuthFailures = 0;
  rigStart(g_a);
  sendHelloN(g_a, bin, 2);
  sendHelloN(g_a, bin, 3);
  collect(g_a);
  CHECK(g_a.nrx >= 1 && g_a.rx[0].body[0] == LEV_W_BAD_TOKEN);
  CHECK(g_a.rx[1].body[0] == LEV_W_OK);
  rigInit(g_a, &clk, 0);
  g_a.cfg.token = bin;
  g_a.cfg.tokenLen = 2;  // configured {1,2}; app sends {1,2,0}
  g_a.cfg.maxAuthFailures = 0;
  rigStart(g_a);
  sendHelloN(g_a, bin, 3);
  collect(g_a);
  CHECK(g_a.rx[0].body[0] == LEV_W_BAD_TOKEN);

  // open mode: no token configured, anything is accepted
  rigInit(g_a, &clk, 0);
  g_a.cfg.token = 0;
  g_a.cfg.tokenLen = 0;
  rigStart(g_a);
  sendHello(g_a, "whatever");
  collect(g_a);
  CHECK(g_a.rx[0].body[0] == LEV_W_OK);

  // lockout can be switched off
  rigInit(g_a, &clk, 0);
  g_a.cfg.maxAuthFailures = 0;
  rigStart(g_a);
  for (int i = 0; i < 20; i++) sendHello(g_a, "nope");
  collect(g_a);
  CHECK(!g_a.shared->locked);
}

static void testVersionAndFraming() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  rigStart(g_a);
  sendHello(g_a, "1234", 2);  // unsupported major version
  collect(g_a);
  CHECK(g_a.nrx == 1 && g_a.rx[0].body[0] == LEV_W_VERSION_UNSUPPORTED && g_a.rx[0].body[1] == 1);
  // malformed HELLOs are ignored like noise
  uint8_t junk[3] = {'X', 'Y', 'Z'};
  appSend(g_a, LEV_T_HELLO, 0, junk, 3);
  uint8_t bad[9] = {'L', 'E', 'V', 1, 0, 0x20, 0x00, 1, 0};  // max_frame 32 < 64
  appSend(g_a, LEV_T_HELLO, 0, bad, 9);
  collect(g_a);
  CHECK(g_a.nrx == 0 && g_a.s.droppedFrames() >= 2);
  // HELLO must use XOR-8
  uint8_t ok[9 + 4] = {'L', 'E', 'V', 1, 0, 0x80, 0x00, 1, 4, '1', '2', '3', '4'};
  appSend(g_a, LEV_T_HELLO, 0, ok, 13, false, LEV_CHK_NONE);
  appSend(g_a, LEV_T_HELLO, 0, ok, 13, false, LEV_CHK_CRC8);
  collect(g_a);
  CHECK(g_a.nrx == 0);
}

static void testPreAuthAndChecksumMode() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  rigStart(g_a);
  sendEvent(g_a, 5, 1, 1);  // before HELLO
  collect(g_a);
  CHECK(g_a.nrx == 1 && g_a.rx[0].type == LEV_T_ERROR && g_a.rx[0].body[0] == LEV_S_NOT_AUTHENTICATED &&
        g_a.rx[0].body[1] == 5);
  CHECK(g_a.applyCalls == 0);
  const uint8_t zero[2] = {0, 0};
  appSend(g_a, LEV_T_ACK, 1, zero, 2);  // never answered, to avoid error loops
  appSend(g_a, LEV_T_ERROR, 1, zero, 2);
  appSend(g_a, LEV_T_BYE, 1, zero, 0);
  collect(g_a);
  CHECK(g_a.nrx == 0);

  // negotiated checksum mode "none": frames using another mode are dropped
  rigInit(g_a, &clk, 0);
  g_a.cfg.chkMode = LEV_CHK_NONE;
  rigStart(g_a);
  sendHello(g_a, "1234");
  collect(g_a);
  CHECK(g_a.rx[0].type == LEV_T_WELCOME && g_a.rx[0].chk == LEV_CHK_XOR8 && g_a.rx[0].body[5] == 0);
  CHECK(g_a.nrx >= 2 && g_a.rx[1].type == LEV_T_SCHEMA && g_a.rx[1].chk == LEV_CHK_NONE);
  const uint8_t resp[3] = {(uint8_t)kSchemaRev, (uint8_t)(kSchemaRev >> 8), 1};
  appSend(g_a, LEV_T_SCHEMA_RESP, 1, resp, 3, true, LEV_CHK_XOR8);  // wrong mode: dropped
  collect(g_a);
  CHECK(g_a.nrx == 0 && g_a.s.state() == LEV_ST_AWAIT_SCHEMA);
  appSend(g_a, LEV_T_SCHEMA_RESP, 1, resp, 3, true, LEV_CHK_NONE);
  collect(g_a);
  CHECK(g_a.s.state() == LEV_ST_READY);
  appSend(g_a, LEV_T_EVENT, 2, (const uint8_t*)"\x01\x01", 2, true, LEV_CHK_CRC8);  // also dropped
  CHECK(g_a.applyCalls == 0);
  appSend(g_a, LEV_T_EVENT, 3, (const uint8_t*)"\x01\x01", 2, true, LEV_CHK_NONE);
  CHECK(g_a.applyCalls == 1);

  // CRC-8 mode works end to end
  rigInit(g_a, &clk, 0);
  g_a.cfg.chkMode = LEV_CHK_CRC8;
  rigStart(g_a);
  sendHello(g_a, "1234");
  appSend(g_a, LEV_T_SCHEMA_RESP, 1, resp, 3, true, LEV_CHK_CRC8);
  collect(g_a);
  CHECK(g_a.s.state() == LEV_ST_READY);
  for (int i = 1; i < g_a.nrx; i++) CHECK(g_a.rx[i].chk == LEV_CHK_CRC8);
}

static void testBusy() {
  uint32_t clk = 0;
  LevShared shared;
  levSharedInit(&shared);
  rigInit(g_a, &clk, &shared);
  rigInit(g_b, &clk, &shared);
  g_a.shared = g_b.shared = &shared;
  connect(g_a);
  CHECK(g_a.s.ready());
  rigStart(g_b);
  sendHello(g_b, "9999");  // wrong token while A is active: BUSY, and no failure counted
  collect(g_b);
  CHECK(g_b.rx[0].body[0] == LEV_W_BUSY && shared.failures == 0);
  sendHello(g_b, "1234");
  collect(g_b);
  CHECK(g_b.rx[0].body[0] == LEV_W_BUSY && g_b.s.state() == LEV_ST_IDLE);
  // A leaves, B can connect
  appSend(g_a, LEV_T_BYE, 9, 0, 0);
  CHECK(g_a.s.state() == LEV_ST_IDLE && !shared.ownerActive);
  sendHello(g_b, "1234");
  collect(g_b);
  CHECK(g_b.rx[0].body[0] == LEV_W_OK);
  // failures are shared across transports
  levSharedInit(&shared);
  g_b.s.linkDown();
  sendHello(g_a, "x"); sendHello(g_b, "y"); sendHello(g_a, "z");
  CHECK(shared.locked);
}

static void testEvents() {
  uint32_t clk = 100;
  rigInit(g_a, &clk, 0);
  connect(g_a);
  Rig& r = g_a;
  sendEvent(r, 7, 1, 1);  // hold button down, ACK requested
  collect(r);
  CHECK(r.pressed && r.applyCalls == 1);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_ACK && r.rx[0].body[0] == 7 && r.rx[0].body[1] == LEV_S_OK);
  // the same frame again (a retransmission): acknowledged again, not applied again
  sendEvent(r, 7, 1, 1);
  collect(r);
  CHECK(r.applyCalls == 1);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_ACK && r.rx[0].body[0] == 7 && r.rx[0].body[1] == LEV_S_OK);
  // slider within range, no ACK requested -> no reply
  sendEvent(r, 8, 2, 135, false);
  collect(r);
  CHECK(r.slider == 135 && r.nrx == 0);
  // out of range is refused and reported
  sendEvent(r, 9, 2, 200);
  collect(r);
  CHECK(r.slider == 135 && r.rx[0].body[0] == 9 && r.rx[0].body[1] == LEV_S_OUT_OF_RANGE);
  // unknown control
  sendEvent(r, 10, 77, 1);
  collect(r);
  CHECK(r.rx[0].body[1] == LEV_S_UNKNOWN_CONTROL);
  // read-only control; the other entry in the same frame still applies
  {
    const uint8_t b[] = {3, 0x10, 0x00, 2, 0x2A, 0x00};
    appSend(r, LEV_T_EVENT, 11, b, sizeof(b), true);
    collect(r);
    CHECK(r.slider == 42 && r.rx[0].body[1] == LEV_S_UNSUPPORTED);
  }
  // several entries in one frame
  {
    const uint8_t b[] = {2, 0x0A, 0x00, 1, 0x00};
    appSend(r, LEV_T_EVENT, 12, b, sizeof(b), true);
    collect(r);
    CHECK(r.slider == 10 && !r.pressed && r.rx[0].body[1] == LEV_S_OK);
  }
  // variable-length entry
  {
    const uint8_t b[] = {9, 5, 'h', 'e', 'l', 'l', 'o'};
    appSend(r, LEV_T_EVENT, 13, b, sizeof(b), true);
    collect(r);
    CHECK(r.lastVarLen == 5 && r.rx[0].body[1] == LEV_S_OK);
  }
  // truncated entries are reported, not read past the end
  {
    const uint8_t b[] = {2, 0x0A};
    appSend(r, LEV_T_EVENT, 14, b, sizeof(b), true);
    const uint8_t v[] = {9, 9, 'a'};
    appSend(r, LEV_T_EVENT, 15, v, sizeof(v), true);
    const uint8_t w[] = {0x80};  // varint cut short
    appSend(r, LEV_T_EVENT, 16, w, sizeof(w), true);
    collect(r);
    CHECK(r.nrx == 3);
    for (int i = 0; i < 3; i++) CHECK(r.rx[i].body[1] == LEV_S_BAD_FRAME);
  }
  // an ACK_REQ frame that is not a duplicate of the LAST one is executed
  const int calls = r.applyCalls;
  sendEvent(r, 7, 1, 1);  // seq 7 again, but the last acknowledged seq is now 16
  CHECK(r.applyCalls == calls + 1);
}

static void testHeartbeat() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  connect(g_a);
  Rig& r = g_a;
  clk = 1000;
  sendEvent(r, 1, 1, 1);  // press and hold at t=1000
  collect(r);
  clk = 1599;
  r.s.tick();
  collect(r);
  CHECK(r.pressed && r.releaseCount == 0);  // 599 ms of silence: still fine
  clk = 1600;
  r.s.tick();  // 3 intervals of 200 ms
  collect(r);
  CHECK(!r.pressed && r.releaseCount == 1);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_ERROR && r.rx[0].body[0] == LEV_S_HEARTBEAT_TIMEOUT);
  clk = 5000;
  r.s.tick();  // no repeat while nothing is held
  collect(r);
  CHECK(r.nrx == 0 && r.releaseCount == 1);

  // heartbeats keep a held control alive, and are answered
  clk = 10000;
  sendEvent(r, 2, 1, 1);
  collect(r);
  for (int i = 0; i < 20; i++) {
    clk += 200;
    appSend(r, LEV_T_HEARTBEAT, (uint8_t)(10 + i), 0, 0);
    r.s.tick();
    collect(r);
    CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_HEARTBEAT && r.rx[0].bodyLen == 0);
  }
  CHECK(r.pressed && r.releaseCount == 1);
  // any valid frame counts as a heartbeat, e.g. a slider update
  clk += 500;
  sendEvent(r, 40, 2, 5, false);
  clk += 500;
  r.s.tick();
  CHECK(r.pressed);
  clk += 100;
  r.s.tick();
  CHECK(!r.pressed);
  collect(r);

  // an idle session without held controls never times out
  clk += 3600000;
  r.s.tick();
  collect(r);
  CHECK(r.nrx == 0 && r.s.state() == LEV_ST_READY);

  // the clock may wrap around
  rigInit(g_a, &clk, 0);
  clk = 0xFFFFFF00u;
  connect(g_a);
  sendEvent(r, 1, 1, 1);
  clk += 599;
  r.s.tick();
  CHECK(r.pressed);
  clk += 1;
  r.s.tick();
  CHECK(!r.pressed);

  // configurable timing
  rigInit(g_a, &clk, 0);
  g_a.cfg.hbIntervalMs = 100;
  g_a.cfg.hbMisses = 5;
  clk = 0;
  connect(g_a);
  sendEvent(r, 1, 1, 1);
  clk = 499;
  r.s.tick();
  CHECK(r.pressed);
  clk = 500;
  r.s.tick();
  CHECK(!r.pressed);
}

static void testModes() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  connect(g_a);
  Rig& r = g_a;
  const uint8_t poll100[] = {LEV_MODE_POLL, 100, 0};
  appSend(r, LEV_T_SET_MODE, 1, poll100, 3, true);
  collect(r);
  CHECK(r.s.pollMode() && r.s.pollIntervalMs() == 100);
  CHECK(r.rx[0].type == LEV_T_ACK && r.rx[0].body[1] == LEV_S_OK && r.rx[0].bodyLen == 2);
  const uint8_t poll5[] = {LEV_MODE_POLL, 5, 0};  // below the 20 ms minimum
  appSend(r, LEV_T_SET_MODE, 2, poll5, 3, true);
  collect(r);
  CHECK(r.s.pollMode() && r.s.pollIntervalMs() == 20);
  CHECK(r.rx[0].body[1] == LEV_S_LIMIT && r.rx[0].bodyLen == 4 && r.rx[0].body[2] == 20 && r.rx[0].body[3] == 0);
  appSend(r, LEV_T_SET_MODE, 2, poll5, 3, true);  // a retransmission repeats the same answer
  collect(r);
  CHECK(r.rx[0].body[1] == LEV_S_LIMIT && r.rx[0].bodyLen == 4 && r.rx[0].body[2] == 20);

  appSend(r, LEV_T_POLL, 3, 0, 0);  // a poll returns a full snapshot
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_STATE && r.rx[0].bodyLen == 6);

  const uint8_t bc[] = {LEV_MODE_BROADCAST, 0, 0};
  appSend(r, LEV_T_SET_MODE, 4, bc, 3, true);
  collect(r);
  CHECK(!r.s.pollMode() && r.rx[0].body[1] == LEV_S_OK);
  const uint8_t bad[] = {2, 0, 0};
  appSend(r, LEV_T_SET_MODE, 5, bad, 3, true);
  collect(r);
  CHECK(r.rx[0].body[1] == LEV_S_UNSUPPORTED);
  appSend(r, LEV_T_SET_MODE, 6, bad, 1, true);
  collect(r);
  CHECK(r.rx[0].body[1] == LEV_S_BAD_FRAME);

  // poll mode does not survive into the next session
  appSend(r, LEV_T_SET_MODE, 7, poll100, 3, true);
  CHECK(r.s.pollMode());
  sendHello(r, "1234");
  CHECK(!r.s.pollMode());

  // firmware without poll support
  rigInit(g_a, &clk, 0);
  g_a.cfg.caps = LEV_CAP_SCHEMA_PUSH;
  connect(g_a);
  appSend(g_a, LEV_T_SET_MODE, 1, poll100, 3, true);
  collect(g_a);
  CHECK(!g_a.s.pollMode() && g_a.rx[0].body[1] == LEV_S_UNSUPPORTED);
}

static void testLoggingTimeCustom() {
  uint32_t clk = 777;
  rigInit(g_a, &clk, 0);
  connect(g_a);
  Rig& r = g_a;
  // denied by default
  appSend(r, LEV_T_LOG_REQ, 1, 0, 0, true);
  collect(r);
  CHECK(r.nrx == 2 && r.rx[0].type == LEV_T_ACK && r.rx[0].body[1] == LEV_S_OK);
  CHECK(r.rx[1].type == LEV_T_LOG_PERM && r.rx[1].body[0] == 0);
  r.logAllow = true;
  appSend(r, LEV_T_LOG_REQ, 2, 0, 0, true);
  collect(r);
  CHECK(r.rx[1].type == LEV_T_LOG_PERM && r.rx[1].body[0] == 1);
  CHECK(r.s.sendLogPerm(false));  // the MCU can revoke at any time
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_LOG_PERM && r.rx[0].body[0] == 0);
  // firmware compiled without logging never grants
  rigInit(g_b, &clk, 0);
  g_b.cfg.caps = LEV_CAP_POLL;
  g_b.logAllow = true;
  connect(g_b);
  appSend(g_b, LEV_T_LOG_REQ, 1, 0, 0, true);
  collect(g_b);
  CHECK(g_b.rx[1].body[0] == 0);

  // time sync
  clk = 123456;
  const uint8_t tr[] = {0xEF, 0xBE, 0xAD, 0xDE};
  appSend(r, LEV_T_TIME_REQ, 3, tr, 4);
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_TIME_RESP && r.rx[0].bodyLen == 8);
  CHECK(memcmp(r.rx[0].body, tr, 4) == 0);
  uint32_t ms = (uint32_t)r.rx[0].body[4] | (r.rx[0].body[5] << 8) | (r.rx[0].body[6] << 16) |
                ((uint32_t)r.rx[0].body[7] << 24);
  CHECK(ms == 123456);

  // custom frames
  const uint8_t cd[] = {1, 2, 3};
  appSend(r, 0x85, 4, cd, 3, true);
  collect(r);
  CHECK(r.customCalls == 1 && r.rx[0].type == LEV_T_ACK && r.rx[0].body[1] == LEV_S_OK);
  CHECK(r.s.sendCustom(0x86, cd, 3));
  CHECK(!r.s.sendCustom(0x10, cd, 3));  // not in the custom range
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == 0x86 && r.rx[0].bodyLen == 3);
  // unknown reserved types are ignored without any answer
  appSend(r, 0x77, 5, cd, 3, true);
  appSend(r, 0xB0, 6, cd, 3);
  collect(r);
  CHECK(r.nrx == 0);
  // custom frames without a hook are reported as unsupported
  rigInit(g_b, &clk, 0);
  g_b.hooks.customFrame = 0;
  connect(g_b);
  appSend(g_b, 0x85, 4, cd, 3, true);
  collect(g_b);
  CHECK(g_b.rx[0].body[1] == LEV_S_UNSUPPORTED);
}

static void testSessionEnd() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  Rig& r = g_a;
  connect(r);
  // schema accepted by the app is covered elsewhere; here: app BYE releases held controls
  sendEvent(r, 1, 1, 1);
  CHECK(r.pressed);
  appSend(r, LEV_T_BYE, 2, 0, 0);
  CHECK(r.s.state() == LEV_ST_IDLE && !r.pressed && r.releaseCount == 1 && r.disconnectCount == 1);
  CHECK(!r.shared->ownerActive);
  // transport drop does the same
  connect(r);
  sendEvent(r, 1, 1, 1);
  r.s.linkDown();
  CHECK(!r.pressed && r.disconnectCount == 2 && r.s.state() == LEV_ST_IDLE);
  // a new HELLO on a live session resets it
  connect(r);
  sendEvent(r, 1, 1, 1);
  const int before = r.disconnectCount;
  collect(r);
  sendHello(r, "1234");
  collect(r);
  CHECK(!r.pressed && r.disconnectCount == before + 1);
  CHECK(r.rx[0].type == LEV_T_WELCOME && r.rx[0].seq == 0 && r.s.state() == LEV_ST_AWAIT_SCHEMA);
  // MCU-initiated close
  sendSchemaResp(r, true);
  collect(r);
  r.s.close(LEV_BYE_INTERNAL);
  collect(r);
  CHECK(r.rx[0].type == LEV_T_BYE && r.rx[0].body[0] == LEV_BYE_INTERNAL && r.s.state() == LEV_ST_IDLE);
  CHECK(r.closeCount >= 1);
}

static void testSchemaFlow() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  Rig& r = g_a;
  // rejecting the first schema ends the session
  rigStart(r);
  sendHello(r, "1234");
  collect(r);
  sendSchemaResp(r, false, 1);
  collect(r);
  CHECK(r.nrx == 2 && r.rx[0].type == LEV_T_ACK && r.rx[1].type == LEV_T_BYE &&
        r.rx[1].body[0] == LEV_BYE_SCHEMA_REJECTED);
  CHECK(r.s.state() == LEV_ST_IDLE && r.closeCount >= 1);
  // an answer for a stale schema revision is refused, the session keeps waiting
  sendHello(r, "1234");
  collect(r);
  sendSchemaResp(r, true, 1, 0x1111);
  collect(r);
  CHECK(r.rx[0].body[1] == LEV_S_BAD_FRAME && r.s.state() == LEV_ST_AWAIT_SCHEMA);
  // controls are not usable before the app accepted the schema
  sendEvent(r, 2, 1, 1);
  collect(r);
  CHECK(r.applyCalls == 0 && r.rx[0].body[1] == LEV_S_NOT_AUTHENTICATED);
  // no answer in time
  clk += 4999;
  r.s.tick();
  CHECK(r.s.state() == LEV_ST_AWAIT_SCHEMA);
  clk += 1;
  collect(r);
  r.s.tick();
  collect(r);
  CHECK(r.s.state() == LEV_ST_IDLE && r.rx[0].type == LEV_T_BYE && r.rx[0].body[0] == LEV_BYE_TIMEOUT);

  // the app can ask for the schema again; it must then answer it
  connect(r);
  appSend(r, LEV_T_SCHEMA_REQ, 5, 0, 0);
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_SCHEMA && !r.s.ready());
  sendSchemaResp(r, true, 6);
  collect(r);
  CHECK(r.s.ready() && r.rx[r.nrx - 1].type == LEV_T_STATE);
}

static void testSchemaReqRateLimit() {
  uint32_t clk = 10000;
  rigInit(g_a, &clk, 0);
  Rig& r = g_a;
  connect(r);
  appSend(r, LEV_T_SCHEMA_REQ, 1, 0, 0);
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_SCHEMA);
  sendSchemaResp(r, true, 2);
  collect(r);
  // Repeats inside the limit are dropped without an answer.
  clk += 999;
  appSend(r, LEV_T_SCHEMA_REQ, 3, 0, 0);
  collect(r);
  CHECK(r.nrx == 0);
  clk += 1;
  appSend(r, LEV_T_SCHEMA_REQ, 4, 0, 0);
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_SCHEMA);
  sendSchemaResp(r, true, 5);
  collect(r);
  // The limit starts afresh with every session.
  r.s.linkDown();
  connect(r);
  appSend(r, LEV_T_SCHEMA_REQ, 1, 0, 0);
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_SCHEMA);
  // 0 turns the limit off.
  rigInit(g_b, &clk, 0);
  g_b.cfg.schemaReqMinMs = 0;
  connect(g_b);
  appSend(g_b, LEV_T_SCHEMA_REQ, 1, 0, 0);
  appSend(g_b, LEV_T_SCHEMA_REQ, 2, 0, 0);
  collect(g_b);
  CHECK(g_b.nrx == 2);
}

static void testSchemaPush() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  Rig& r = g_a;
  connect(r);
  sendEvent(r, 1, 1, 1);
  collect(r);  // drop the ACK so only the pushed schema remains
  CHECK(r.pressed);
  const int dis = r.disconnectCount;
  CHECK(r.s.pushSchema());
  CHECK(!r.pressed && r.releaseCount == 1 && r.disconnectCount == dis + 1);  // PROTOCOL.md 11.1
  collect(r);
  CHECK(r.nrx == 1 && r.rx[0].type == LEV_T_SCHEMA && !r.s.ready());
  uint8_t dummy[2] = {0, 0};
  CHECK(!r.s.sendState(dummy, 2));  // no state pushes while the prompt is open
  CHECK(!r.s.pushSchema());         // and no second push
  // heartbeats and events keep working while the app shows its prompt
  appSend(r, LEV_T_HEARTBEAT, 3, 0, 0);
  sendEvent(r, 4, 2, 50);
  collect(r);
  CHECK(r.slider == 50 && r.nrx == 2);
  sendSchemaResp(r, true, 5);
  collect(r);
  CHECK(r.s.ready() && r.rx[r.nrx - 1].type == LEV_T_STATE);
  CHECK(r.connectCount == 1);  // onConnect is for the first schema only

  // rejecting a pushed schema ends the session
  CHECK(r.s.pushSchema());
  collect(r);
  sendSchemaResp(r, false, 6);
  collect(r);
  CHECK(r.rx[1].type == LEV_T_BYE && r.rx[1].body[0] == LEV_BYE_SCHEMA_REJECTED);
  CHECK(r.s.state() == LEV_ST_IDLE);

  // no answer to a push: timeout
  connect(r);
  CHECK(r.s.pushSchema());
  clk += 5000;
  collect(r);
  r.s.tick();
  collect(r);
  CHECK(r.rx[0].type == LEV_T_BYE && r.rx[0].body[0] == LEV_BYE_TIMEOUT);

  // firmware without schema push support
  rigInit(g_b, &clk, 0);
  g_b.cfg.caps = LEV_CAP_POLL;
  connect(g_b);
  CHECK(!g_b.s.pushSchema());
}

static void testChunking() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  Rig& r = g_a;
  g_a.extraEntries = 60;
  rigStart(r);
  sendHello(r, "1234", 1, 64);  // the app can only take 64-byte frames
  collect(r);
  CHECK(r.rx[0].type == LEV_T_WELCOME);
  // schema: 92 bytes in chunks of 59 + 33
  uint8_t re[256];
  uint16_t got = 0;
  int chunks = 0;
  for (int i = 1; i < r.nrx; i++) {
    CHECK(r.rx[i].type == LEV_T_SCHEMA && r.rx[i].payloadLen <= 64);
    CHECK(r.rx[i].body[0] == chunks);
    CHECK(r.rx[i].more == (i + 1 < r.nrx));
    memcpy(re + got, r.rx[i].body + 1, r.rx[i].bodyLen - 1);
    got = (uint16_t)(got + r.rx[i].bodyLen - 1);
    chunks++;
  }
  CHECK(chunks == 2 && got == sizeof(LEV_SCHEMA_BLOB) && memcmp(re, LEV_SCHEMA_BLOB, got) == 0);

  // snapshot with 62 entries spreads over several frames of at most 64 bytes
  sendSchemaResp(r, true, 1);
  collect(r);
  int entries = 0, frames = 0;
  for (int i = 0; i < r.nrx; i++) {
    if (r.rx[i].type != LEV_T_STATE) continue;
    frames++;
    CHECK(r.rx[i].payloadLen <= 64);
    uint16_t pos = 0;
    while (pos < r.rx[i].bodyLen) {
      uint16_t id;
      uint8_t u = levGetVarint(r.rx[i].body + pos, (uint16_t)(r.rx[i].bodyLen - pos), &id);
      CHECK(u != 0);
      pos = (uint16_t)(pos + u + 2);
      entries++;
    }
    CHECK(r.rx[i].more == (entries < 62));
  }
  CHECK(entries == 62 && frames > 3);

  // an exact multiple of the frame capacity does not leave a dangling MORE
  for (int extra = 0; extra < 40; extra++) {
    rigInit(g_a, &clk, 0);
    g_a.extraEntries = extra;
    rigStart(g_a);
    sendHello(g_a, "1234", 1, 64);
    sendSchemaResp(g_a, true, 1);
    collect(g_a);
    int total = 0;
    bool lastMore = true;
    for (int i = 0; i < g_a.nrx; i++) {
      if (g_a.rx[i].type != LEV_T_STATE) continue;
      lastMore = g_a.rx[i].more;
      uint16_t pos = 0;
      while (pos < g_a.rx[i].bodyLen) {
        uint16_t id;
        pos = (uint16_t)(pos + levGetVarint(g_a.rx[i].body + pos, (uint16_t)(g_a.rx[i].bodyLen - pos), &id) + 2);
        total++;
      }
    }
    CHECK(total == 2 + extra && !lastMore);
  }

  // states pushed by the firmware respect the app's frame limit
  rigInit(g_a, &clk, 0);
  clk = 4242;
  connect(g_a, "1234", 64);
  const uint16_t cap = g_a.s.maxStateBody();
  CHECK(cap == 64 - 7 - 1);  // timestamps are on in this config
  uint8_t big[100];
  memset(big, 1, sizeof(big));
  CHECK(!g_a.s.sendState(big, (uint16_t)(cap + 1)));
  const uint8_t one[] = {2, 0x5A, 0x00};
  CHECK(g_a.s.sendState(one, 3));
  collect(g_a);
  CHECK(g_a.nrx == 1 && g_a.rx[0].type == LEV_T_STATE && g_a.rx[0].hasTs && g_a.rx[0].ts == 4242 &&
        g_a.rx[0].bodyLen == 3);
}

static void testTimeouts() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  rigStart(g_a);  // linkUp at t=0
  clk = 4999;
  g_a.s.tick();
  CHECK(g_a.closeCount == 0);
  clk = 5000;
  g_a.s.tick();
  CHECK(g_a.closeCount == 1);  // no HELLO in time (PROTOCOL.md 6.5)
  clk = 9000;
  g_a.s.tick();
  CHECK(g_a.closeCount == 1);
  // serial: no timeout
  rigInit(g_a, &clk, 0);
  g_a.cfg.helloTimeoutMs = 0;
  rigStart(g_a);
  clk += 600000;
  g_a.s.tick();
  CHECK(g_a.closeCount == 0);
  // a HELLO in time cancels the timeout
  rigInit(g_a, &clk, 0);
  rigStart(g_a);
  clk += 100;
  sendHello(g_a, "1234");
  clk += 4900;
  g_a.s.tick();
  CHECK(g_a.closeCount == 0);
}

static void testTxFailure() {
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  g_a.writeOk = false;
  g_a.checkSeq = false;
  rigStart(g_a);
  sendHello(g_a, "1234");
  sendSchemaResp(g_a, true);
  CHECK(g_a.s.txFailures() >= 2);
  g_a.writeOk = true;
  appSend(g_a, LEV_T_HEARTBEAT, 3, 0, 0);
  collect(g_a);
  CHECK(g_a.nrx == 1 && g_a.rx[0].type == LEV_T_HEARTBEAT);
}

// Garbage and random frames must never crash or overrun, and everything the
// session sends must itself be a valid frame within the peer's size limit.
static void testFuzz() {
  const unsigned failedBefore = g_failed;
  uint32_t clk = 0;
  rigInit(g_a, &clk, 0);
  g_a.checkSeq = false;
  g_a.extraEntries = 20;
  rigStart(g_a);
  for (uint32_t i = 0; i < 1000000; i++) {
    g_a.s.onByte((uint8_t)(rnd() % 8 == 0 ? 0 : rnd()));
    if (g_a.nout > MAXOUT / 2) collect(g_a);
  }
  collect(g_a);

  // random well-formed frames of every type, after a valid handshake
  rigInit(g_a, &clk, 0);
  g_a.checkSeq = false;
  g_a.extraEntries = 20;
  rigStart(g_a);
  uint16_t peerMax = 128;
  sendHello(g_a, "1234", 1, peerMax);
  sendSchemaResp(g_a, true);
  collect(g_a);
  unsigned frames = 0;
  for (uint32_t i = 0; i < 300000; i++) {
    clk += rnd() % 300;
    uint8_t body[80];
    const uint16_t n = (uint16_t)(rnd() % sizeof(body));
    for (uint16_t k = 0; k < n; k++) body[k] = (uint8_t)rnd();
    uint8_t type;
    switch (rnd() % 6) {
      case 0: type = LEV_T_EVENT; break;
      case 1: type = (uint8_t)(0x10 + rnd() % 0x60); break;
      case 2: type = (uint8_t)rnd(); break;
      case 3: type = LEV_T_SCHEMA_RESP; break;
      case 4: type = LEV_T_SET_MODE; break;
      default: type = LEV_T_HEARTBEAT; break;
    }
    if (type == LEV_T_HELLO) continue;
    if (type == LEV_T_EVENT && n > 0 && rnd() % 2) body[0] = (uint8_t)(1 + rnd() % 3);
    appSend(g_a, type, (uint8_t)rnd(), body, n, rnd() % 2);
    if (rnd() % 7 == 0) g_a.s.tick();
    if (rnd() % 400 == 0) {  // sometimes a fresh, valid handshake
      peerMax = (rnd() & 1) ? 64 : 128;
      sendHello(g_a, "1234", 1, peerMax);
    }
    if (g_a.s.state() == LEV_ST_AWAIT_SCHEMA && rnd() % 2) sendSchemaResp(g_a, true);
    CHECK(g_a.s.state() <= LEV_ST_READY);
    for (int k = 0; k < g_a.nout; k++) {
      frames++;
      CHECK(g_a.out[k].n <= LEV_COBS_BUF(peerMax) + 2u);
    }
    collect(g_a);
    for (int k = 0; k < g_a.nrx; k++) CHECK(g_a.rx[k].payloadLen <= peerMax);
    if (g_failed > failedBefore) break;
  }
  printf("  fuzz: %u frames sent by the session, all valid\n", frames);
}

int main() {
  struct { const char* name; void (*fn)(); } tests[] = {
    {"handshake bytes match python", testHandshakeMatchesPython},
    {"auth and lockout", testAuthLockout},
    {"version and framing", testVersionAndFraming},
    {"pre-auth and checksum modes", testPreAuthAndChecksumMode},
    {"one session at a time", testBusy},
    {"events, acks and duplicates", testEvents},
    {"heartbeat and failsafe", testHeartbeat},
    {"poll and broadcast modes", testModes},
    {"logging, time sync, custom frames", testLoggingTimeCustom},
    {"session end and reset", testSessionEnd},
    {"schema accept, reject, timeout", testSchemaFlow},
    {"schema push", testSchemaPush},
    {"schema request rate limit", testSchemaReqRateLimit},
    {"chunking to the peer's frame size", testChunking},
    {"hello timeout", testTimeouts},
    {"write failures", testTxFailure},
    {"fuzz", testFuzz},
  };
  for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
    unsigned before = g_failed;
    tests[i].fn();
    printf("%s %s\n", g_failed == before ? "ok  " : "FAIL", tests[i].name);
  }
  printf("%u checks, %u failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
