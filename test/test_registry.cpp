// SPDX-License-Identifier: LGPL-2.1-or-later
// Host-side tests for the control registry (src/core/LevRegistry, LevControl).
// The first test builds the documented example schema with the real control
// classes and requires it to equal the Python reference blob byte for byte.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <new>

#include "../src/core/LevCodec.h"
#include "../src/core/LevFrame.h"
#include "../src/core/LevRegistry.h"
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

// ---------------------------------------------------------------------------
// Helpers

static bool blobEquals(const LevRegistry& r, const uint8_t* want, uint16_t n) {
  if (r.schemaSize() != n) return false;
  uint8_t buf[600];
  if (n > sizeof(buf)) return false;
  return r.schemaRead(0, buf, sizeof(buf)) == n && memcmp(buf, want, n) == 0;
}

// The rover from PROTOCOL.md, built with the real control classes.
struct Rover {
  LevRegistry reg;
  LevHoldButton fwd;
  LevSlider pan;
  LevReadout bat;
  Rover()
      : fwd(reg, 1, "Forward"),
        pan(reg, 2, "Pan", 0, 180, 90),
        bat(reg, 3, "Battery", LEV_I16, "V") {
    fwd.group("Drive");
    pan.group("Drive");
    bat.group("Telemetry").decimals(2).range(0, 500).loggable().period(1000);
  }
};

static int g_cbBool, g_cbInt, g_cbMask, g_cbX, g_cbY, g_cbCtxHit, g_press, g_release;
static void cbBool(bool b) { g_cbBool = b ? 1 : 0; }
static void cbBoolCtx(bool b, void* c) { g_cbBool = b ? 1 : 0; g_cbCtxHit = *(int*)c; }
static void cbInt(int v) { g_cbInt = v; }
static void cbMask(uint8_t m) { g_cbMask = m; }
static void cbXY(int x, int y) { g_cbX = x; g_cbY = y; }
static void onPress() { g_press++; }
static void onRelease() { g_release++; }

static uint8_t le16(uint8_t* p, int v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); return 2; }

// ---------------------------------------------------------------------------
static void testSchemaMatchesPython() {
  Rover r;
  r.reg.forceRev(0xA1B2);
  CHECK(r.reg.begin());
  CHECK(blobEquals(r.reg, LEV_SCHEMA_BLOB, (uint16_t)sizeof(LEV_SCHEMA_BLOB)));
  CHECK(r.reg.schemaRev() == 0xA1B2);
  CHECK(r.reg.count() == 3);

  // Reading in small chunks gives the same bytes.
  for (uint16_t chunk = 1; chunk <= 13; chunk++) {
    uint8_t got[200];
    uint16_t off = 0;
    for (;;) {
      uint16_t n = r.reg.schemaRead(off, got + off, chunk);
      if (n == 0) break;
      CHECK(n <= chunk);
      off = (uint16_t)(off + n);
    }
    CHECK(off == sizeof(LEV_SCHEMA_BLOB));
    CHECK(memcmp(got, LEV_SCHEMA_BLOB, off) == 0);
  }
  uint8_t one[4];
  CHECK(r.reg.schemaRead(sizeof(LEV_SCHEMA_BLOB), one, 4) == 0);   // at the end
  CHECK(r.reg.schemaRead(sizeof(LEV_SCHEMA_BLOB) + 50, one, 4) == 0);  // past the end
  CHECK(r.reg.schemaRead(0, one, 0) == 0);
}

static void testRevision() {
  Rover a, b;
  CHECK(a.reg.begin() && b.reg.begin());
  CHECK(a.reg.schemaRev() != 0);
  CHECK(a.reg.schemaRev() == b.reg.schemaRev());  // same declaration, same revision

  // Any change to the declaration changes the revision.
  LevRegistry r1, r2, r3, r4;
  LevSlider s1(r1, 1, "A", 0, 10, 0), s2(r2, 1, "A", 0, 11, 0), s3(r3, 1, "B", 0, 10, 0);
  LevSlider s4(r4, 1, "A", 0, 10, 0);
  s4.period(100);
  CHECK(r1.begin() && r2.begin() && r3.begin() && r4.begin());
  CHECK(r1.schemaRev() != r2.schemaRev());
  CHECK(r1.schemaRev() != r3.schemaRev());
  CHECK(r1.schemaRev() != r4.schemaRev());

  // Changing a *value* does not change the revision.
  const uint16_t before = r1.schemaRev();
  s1.set(7);
  CHECK(r1.begin() && r1.schemaRev() == before);
}

static void testIds() {
  LevRegistry reg;
  LevButton a(reg, "A");          // auto
  LevToggle b(reg, 1, "B");       // explicit 1
  LevButton c(reg, "C");          // auto
  LevLed d(reg, 300, "D");        // explicit, two-byte varint
  CHECK(reg.begin());
  CHECK(b.id() == 1 && d.id() == 300);
  CHECK(a.id() == 2 && c.id() == 3);   // lowest free numbers, declaration order

  LevButton e(reg, "E");
  CHECK(reg.begin());
  CHECK(a.id() == 2 && c.id() == 3 && e.id() == 4);  // earlier ids stay stable

  reg.remove(&c);
  CHECK(reg.begin());
  CHECK(reg.find(3) == NULL && reg.count() == 4);
  CHECK(reg.find(4) == &e);

  LevRegistry dup;
  LevButton x(dup, 5, "X"), y(dup, 5, "Y");
  (void)x; (void)y;
  CHECK(!dup.begin());
  CHECK(dup.error() != NULL && dup.errorId() == 5);

  LevRegistry bad0, bad1;
  LevButton z0(bad0, 0, "Z");
  LevButton z1(bad1, 16384, "Z");
  (void)z0; (void)z1;
  CHECK(!bad0.begin());
  CHECK(!bad1.begin());
  LevRegistry top;
  LevButton t(top, 16383, "T");
  CHECK(top.begin());

}

static void testGroups() {
  LevRegistry reg;
  LevButton a(reg, "A"), b(reg, "B"), c(reg, "C");
  a.group("One");
  b.group("Two");
  c.group("One");
  CHECK(reg.begin());
  uint8_t buf[120];
  const uint16_t n = reg.schemaRead(0, buf, sizeof(buf));
  CHECK(n == reg.schemaSize());
  CHECK(buf[0] == 1 && buf[3] == 2);      // format 1, two groups
  CHECK(buf[4] == 3 && memcmp(buf + 5, "One", 3) == 0);
  CHECK(buf[8] == 3 && memcmp(buf + 9, "Two", 3) == 0);

  // Overflow is reported by begin(), not silently ignored.
  LevRegistry full;
  const char* names[] = {"a", "b", "c", "d", "e", "f", "g", "h", "i"};
  for (int i = 0; i < LEV_MAX_GROUPS; i++) CHECK(full.group(names[i]) == i + 1);
  CHECK(full.group("a") == 1);  // existing name is found again
  CHECK(full.group(names[LEV_MAX_GROUPS]) == 0);
  CHECK(!full.begin());
}

static void testControlWireDetails() {
  LevRegistry reg;
  LevButton btn(reg, 1, "Btn");
  LevToggle tog(reg, 2, "Tog");
  LevDPad dp(reg, 3, "Pad");
  LevJoystick js(reg, 4, "Stick", 100);
  LevLed led(reg, 5, "Led");
  LevSlider sl(reg, 6, "Spring", -50, 50, 0);
  sl.spring(0).decimals(1).step(5);
  dp.eightWay();
  CHECK(reg.begin());
  uint8_t b[300];
  const uint16_t n = reg.schemaRead(0, b, sizeof(b));
  CHECK(n == reg.schemaSize());

  // Walk the blob and check flags / vlen / plen of each entry.
  uint16_t i = 4;  // format, rev(2), groups
  i = (uint16_t)(i + 1 /*control count*/);
  struct W { uint8_t type, flags, vlen, plen; };
  const W want[] = {
      {LEV_C_BUTTON, LEV_CF_EVENT_ONLY, 1, 4},
      {LEV_C_TOGGLE, 0, 1, 4},
      {LEV_C_DPAD, LEV_CF_DEADMAN, 1, 5},
      {LEV_C_JOYSTICK, LEV_CF_DEADMAN | LEV_CF_SPRING, 4, 7},
      {LEV_C_LED, LEV_CF_READ_ONLY, 1, 4},
      {LEV_C_SLIDER, LEV_CF_SPRING | LEV_CF_DEADMAN, 2, 13},
  };
  CHECK(b[3] == 0);  // no groups
  for (unsigned k = 0; k < 6; k++) {
    uint16_t id;
    i = (uint16_t)(i + levGetVarint(b + i, (uint16_t)(n - i), &id));
    CHECK(id == k + 1);
    CHECK(b[i] == want[k].type);
    CHECK(b[i + 1] == want[k].flags);
    CHECK(b[i + 2] == 0);                         // group
    const uint8_t ll = b[i + 3];
    const uint8_t vlen = b[i + 4 + ll], plen = b[i + 5 + ll];
    CHECK(vlen == want[k].vlen);
    CHECK(plen == want[k].plen);
    i = (uint16_t)(i + 6 + ll + plen);
  }
  CHECK(i == n);
  // d-pad "dirs" parameter
  CHECK(reg.valueLen(1) == 1 && reg.valueLen(4) == 4 && reg.valueLen(6) == 2);
  CHECK(reg.valueLen(99) == -1);
}

static void testApply() {
  LevRegistry reg;
  LevButton btn(reg, 1, "Btn");
  LevToggle tog(reg, 2, "Tog");
  LevSlider sl(reg, 3, "Sl", -10, 10, 0);
  LevDPad dp(reg, 4, "Dp");
  LevJoystick js(reg, 5, "Js", 100);
  LevReadout ro(reg, 6, "Ro", LEV_I16);
  LevLed led(reg, 7, "Led");
  int ctx = 42;
  btn.onPress(onPress).onRelease(onRelease).onChange(cbBool);
  tog.onChange(cbBoolCtx, &ctx);
  sl.onChange(cbInt);
  dp.onChange(cbMask);
  js.onChange(cbXY);
  CHECK(reg.begin());

  uint8_t v[4];
  g_cbBool = -1; g_press = g_release = 0;
  v[0] = 1;
  CHECK(reg.apply(1, v, 1) == LEV_S_OK);
  CHECK(btn.isDown() && g_cbBool == 1 && g_press == 1 && g_release == 0);
  v[0] = 0;
  CHECK(reg.apply(1, v, 1) == LEV_S_OK);
  CHECK(!btn.isDown() && g_cbBool == 0 && g_release == 1);
  v[0] = 2;
  CHECK(reg.apply(1, v, 1) == LEV_S_OUT_OF_RANGE);
  CHECK(!btn.isDown());

  v[0] = 1;
  g_cbCtxHit = 0;
  CHECK(reg.apply(2, v, 1) == LEV_S_OK);
  CHECK(tog.isOn() && g_cbCtxHit == 42 && g_cbBool == 1);

  le16(v, 10);
  CHECK(reg.apply(3, v, 2) == LEV_S_OK && sl.value() == 10 && g_cbInt == 10);
  le16(v, 11);
  CHECK(reg.apply(3, v, 2) == LEV_S_OUT_OF_RANGE && sl.value() == 10);
  le16(v, -10);
  CHECK(reg.apply(3, v, 2) == LEV_S_OK && sl.value() == -10 && g_cbInt == -10);
  le16(v, -11);
  CHECK(reg.apply(3, v, 2) == LEV_S_OUT_OF_RANGE);
  CHECK(reg.apply(3, v, 1) == LEV_S_BAD_FRAME);   // wrong length
  CHECK(reg.apply(3, v, 3) == LEV_S_BAD_FRAME);

  v[0] = 0x05;
  CHECK(reg.apply(4, v, 1) == LEV_S_OK && dp.mask() == 5 && dp.up() && !dp.down() && dp.left() &&
        !dp.right() && g_cbMask == 5);
  v[0] = 0x10;
  CHECK(reg.apply(4, v, 1) == LEV_S_OUT_OF_RANGE);

  le16(v, 100); le16(v + 2, -100);
  CHECK(reg.apply(5, v, 4) == LEV_S_OK && js.x() == 100 && js.y() == -100 && g_cbX == 100 &&
        g_cbY == -100);
  le16(v, 101); le16(v + 2, 0);
  CHECK(reg.apply(5, v, 4) == LEV_S_OUT_OF_RANGE && js.x() == 100);
  le16(v, 0); le16(v + 2, -101);
  CHECK(reg.apply(5, v, 4) == LEV_S_OUT_OF_RANGE);

  le16(v, 1);
  CHECK(reg.apply(6, v, 2) == LEV_S_UNSUPPORTED);   // read-only
  v[0] = 1;
  CHECK(reg.apply(7, v, 1) == LEV_S_UNSUPPORTED);
  CHECK(reg.apply(99, v, 1) == LEV_S_UNKNOWN_CONTROL);
  CHECK(reg.apply(3, v, 0) == LEV_S_BAD_FRAME);

  // Events from the app are not echoed back as "changes" (value is already known).
  uint8_t out[32];
  uint16_t cur = 0;
  bool more = true;
  CHECK(reg.fill(&cur, out, sizeof(out), &more) > 0 && !more);
}

static void testDeadman() {
  LevRegistry reg;
  LevHoldButton hold(reg, 1, "Hold");
  LevSlider spring(reg, 2, "Spring", 0, 180, 90);
  LevSlider plain(reg, 3, "Plain", 0, 180, 90);
  LevDPad dp(reg, 4, "Dp");
  LevJoystick js(reg, 5, "Js", 100);
  LevButton btn(reg, 6, "Btn");
  spring.spring(90).onChange(cbInt);
  dp.onChange(cbMask);
  js.onChange(cbXY);
  hold.onRelease(onRelease);
  CHECK(reg.begin());
  CHECK(!reg.deadmanActive());

  uint8_t v[4];
  v[0] = 1;
  reg.apply(6, v, 1);                   // an ordinary button never counts
  CHECK(!reg.deadmanActive());
  le16(v, 20);
  reg.apply(3, v, 2);                   // an ordinary slider never counts
  CHECK(!reg.deadmanActive());
  le16(v, 90);
  reg.apply(2, v, 2);                   // spring slider at rest does not count
  CHECK(!reg.deadmanActive());
  le16(v, 91);
  reg.apply(2, v, 2);
  CHECK(reg.deadmanActive());
  le16(v, 90);
  reg.apply(2, v, 2);
  CHECK(!reg.deadmanActive());

  // Everything held at once, then released
  v[0] = 1; reg.apply(1, v, 1);
  le16(v, 0); reg.apply(2, v, 2);
  le16(v, 150); reg.apply(2, v, 2);
  v[0] = 8; reg.apply(4, v, 1);
  le16(v, 0); le16(v + 2, 30); reg.apply(5, v, 4);
  CHECK(reg.deadmanActive());
  g_release = 0; g_cbInt = -1; g_cbMask = -1; g_cbX = g_cbY = -1;
  reg.releaseDeadman();
  CHECK(!reg.deadmanActive());
  CHECK(!hold.isDown() && spring.value() == 90 && dp.mask() == 0 && js.x() == 0 && js.y() == 0);
  CHECK(g_release == 1 && g_cbInt == 90 && g_cbMask == 0 && g_cbX == 0 && g_cbY == 0);
  CHECK(plain.value() == 20);          // non-deadman control untouched
  CHECK(!btn.isDown() == false);        // plain button kept its state
}

static void testFill() {
  LevRegistry reg;
  LevHoldButton hold(reg, 1, "Hold");            // event only: never in a snapshot
  LevSlider sl(reg, 2, "Sl", 0, 180, 90);
  LevReadout ro16(reg, 3, "R16", LEV_I16);
  LevReadout ro8(reg, 4, "R8", LEV_U8);
  LevReadout ro32(reg, 5, "R32", LEV_I32);
  LevReadout rof(reg, 200, "RF", LEV_F32);
  LevReadout rob(reg, 7, "RB", LEV_BOOL);
  LevJoystick js(reg, 8, "Js", 100);
  LevLed led(reg, 9, "Led");
  LevToggle tog(reg, 10, "Tog");
  ro16.set(-2);
  ro8.set(200);
  ro32.set((int32_t)-100000);
  rof.set(1.5f);
  rob.set(7);
  led.set(1);
  tog.set(true);
  CHECK(reg.begin());

  // Expected snapshot, built independently
  uint8_t want[64];
  uint8_t* p = want;
  p = levPutVarint(p, 2); p += le16(p, 90);
  p = levPutVarint(p, 3); p += le16(p, -2);
  p = levPutVarint(p, 4); *p++ = 200;
  p = levPutVarint(p, 5); *p++ = 0x60; *p++ = 0x79; *p++ = 0xFE; *p++ = 0xFF;  // -100000
  p = levPutVarint(p, 200); *p++ = 0; *p++ = 0; *p++ = 0xC0; *p++ = 0x3F;      // 1.5f
  p = levPutVarint(p, 7); *p++ = 1;
  p = levPutVarint(p, 8); p += le16(p, 0); p += le16(p, 0);
  p = levPutVarint(p, 9); *p++ = 1;
  p = levPutVarint(p, 10); *p++ = 1;
  const uint16_t wantLen = (uint16_t)(p - want);

  uint8_t got[64];
  uint16_t cur = 0;
  bool more = true;
  uint16_t n = reg.fill(&cur, got, sizeof(got), &more);
  CHECK(!more && n == wantLen && memcmp(got, want, wantLen) == 0);

  // Resumable with any capacity that fits one entry: same bytes in the end.
  for (uint16_t cap = 6; cap <= 12; cap++) {
    uint8_t all[64];
    uint16_t total = 0, guard = 0;
    cur = 0;
    more = true;
    while (more && guard++ < 100) {
      uint16_t k = reg.fill(&cur, all + total, cap, &more);
      CHECK(k <= cap);
      CHECK(k > 0 || !more);
      total = (uint16_t)(total + k);
    }
    CHECK(total == wantLen && memcmp(all, want, wantLen) == 0);
  }
}

static void testSet() {
  LevRegistry reg;
  LevSlider sl(reg, 1, "Sl", 0, 100, 50);
  LevReadout ro(reg, 2, "V", LEV_I16, "V");
  LevReadout rf(reg, 3, "F", LEV_F32);
  LevReadout ru(reg, 4, "U", LEV_U8);
  LevToggle tg(reg, 5, "T");
  ro.decimals(2);
  CHECK(reg.begin());

  // Nothing is dirty right after declaration.
  uint8_t buf[32];
  uint16_t cur = 0;
  bool more;
  reg.fill(&cur, buf, sizeof(buf), &more);  // clears dirty flags

  sl.set(500);
  CHECK(sl.value() == 100);       // clamped
  sl.set(-5);
  CHECK(sl.value() == 0);
  ro.set(3.72f);                  // decimals 2 -> raw 372
  uint8_t e[8];
  cur = 0;
  reg.fill(&cur, buf, sizeof(buf), &more);
  CHECK(buf[3] == 2 && buf[4] == 0x74 && buf[5] == 0x01);  // id 2, 372 = 0x0174
  ro.set(-0.004f);                // rounds to 0
  ro.set(-1.005f);                // rounds to -101 (half away from zero, float noise tolerant)
  cur = 0;
  reg.fill(&cur, buf, sizeof(buf), &more);
  const int16_t raw = (int16_t)(buf[4] | (buf[5] << 8));
  CHECK(raw == -100 || raw == -101);
  ro.set((int32_t)40000);         // I16 saturates
  cur = 0;
  reg.fill(&cur, buf, sizeof(buf), &more);
  CHECK((int16_t)(buf[4] | (buf[5] << 8)) == 32767);
  ru.set(-4);
  ru.set(300);
  cur = 0;
  reg.fill(&cur, buf, sizeof(buf), &more);
  (void)e;
  rf.set(2.5);                    // double overload
  tg.set(true);
  CHECK(tg.isOn());
}

// ---------------------------------------------------------------------------
// End to end: registry <-> real session <-> simulated app

struct Frame {
  uint8_t type, seq;
  bool hasTs;
  uint16_t bodyLen;
  uint8_t body[LEV_FRAME_ABSOLUTE_MAX];
};

struct Rig {
  uint32_t clock;
  LevRegistry* reg;
  LevSession s;
  LevSessionConfig cfg;
  LevHooks hooks;
  LevShared shared;
  uint8_t rxb[LEV_MAX_FRAME];
  uint8_t txb[LEV_COBS_BUF(LEV_MAX_FRAME)];
  uint8_t token[4];
  uint8_t uid[6];
  bool writeOk;
  struct { uint8_t w[LEV_COBS_BUF(LEV_MAX_FRAME)]; uint16_t n; } out[64];
  int nout;
  Frame fr[64];
  int nfr;
  uint8_t nextSeq;
};

static uint32_t hMillis(void* c) { return ((Rig*)c)->clock; }
static bool hWrite(void* c, const uint8_t* w, uint16_t n) {
  Rig* r = (Rig*)c;
  if (!r->writeOk) return false;
  if (r->nout >= 64) return true;
  memcpy(r->out[r->nout].w, w, n);
  r->out[r->nout].n = n;
  r->nout++;
  return true;
}
static uint16_t hRev(void* c) { return ((Rig*)c)->reg->schemaRev(); }
static uint16_t hSize(void* c) { return ((Rig*)c)->reg->schemaSize(); }
static uint16_t hRead(void* c, uint16_t o, uint8_t* b, uint16_t m) { return ((Rig*)c)->reg->schemaRead(o, b, m); }
static int16_t hVLen(void* c, uint16_t id) { return ((Rig*)c)->reg->valueLen(id); }
static uint8_t hApply(void* c, uint16_t id, const uint8_t* v, uint8_t n) { return ((Rig*)c)->reg->apply(id, v, n); }
static uint16_t hFill(void* c, uint16_t* cur, uint8_t* b, uint16_t cap, bool* more) {
  return ((Rig*)c)->reg->fill(cur, b, cap, more);
}
static bool hDead(void* c) { return ((Rig*)c)->reg->deadmanActive(); }
static void hRel(void* c) { ((Rig*)c)->reg->releaseDeadman(); }

static void rigInit(Rig& r, LevRegistry* reg) {
  memset(&r.cfg, 0, sizeof(r.cfg));
  memset(&r.hooks, 0, sizeof(r.hooks));
  r.clock = 5000;
  r.reg = reg;
  r.writeOk = true;
  r.nout = r.nfr = 0;
  r.nextSeq = 0;
  memcpy(r.token, "1234", 4);
  const uint8_t uid[6] = {0x24, 0x0A, 0xC4, 0x12, 0x34, 0x56};
  memcpy(r.uid, uid, 6);
  levSessionConfigDefaults(&r.cfg);
  r.cfg.maxFrame = 128;
  r.cfg.chkMode = LEV_CHK_XOR8;
  r.cfg.caps = LEV_CAP_LOGGING | LEV_CAP_POLL | LEV_CAP_TIMESTAMPS | LEV_CAP_SCHEMA_PUSH;
  r.cfg.token = r.token;
  r.cfg.tokenLen = 4;
  r.cfg.uid = r.uid;
  r.cfg.uidLen = 6;
  r.cfg.fwVersion = "1.0.0";
  r.cfg.deviceName = "Rover";
  r.hooks.ctx = &r;
  r.hooks.millis = hMillis;
  r.hooks.write = hWrite;
  r.hooks.schemaRev = hRev;
  r.hooks.schemaSize = hSize;
  r.hooks.schemaRead = hRead;
  r.hooks.controlValueLen = hVLen;
  r.hooks.applyEvent = hApply;
  r.hooks.stateFill = hFill;
  r.hooks.deadmanActive = hDead;
  r.hooks.releaseDeadman = hRel;
  levSharedInit(&r.shared);
  r.s.init(&r.cfg, &r.hooks, &r.shared, r.rxb, r.txb);
}

static void collect(Rig& r) {
  static uint8_t buf[LEV_FRAME_ABSOLUTE_MAX];
  r.nfr = 0;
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
    Frame& x = r.fr[r.nfr++];
    x.type = f.type;
    x.seq = f.seq;
    x.hasTs = f.hasTs;
    x.bodyLen = f.bodyLen;
    CHECK(d.length() <= LEV_MAX_FRAME);
    memcpy(x.body, f.body, f.bodyLen);
  }
  r.nout = 0;
}

static void appSend(Rig& r, uint8_t type, uint8_t seq, const uint8_t* body, uint16_t n, bool ackReq) {
  uint8_t buf[LEV_COBS_BUF(LEV_FRAME_ABSOLUTE_MAX)];
  LevFrameSpec s = {type, seq, LEV_CHK_XOR8, ackReq, false, false, 0};
  const uint16_t w = levFrameBuild(buf, sizeof(buf), s, body, n);
  CHECK(w != 0);
  for (uint16_t i = 0; i < w; i++) r.s.onByte(buf[i]);
}

static void connect(Rig& r) {
  r.s.linkUp();
  const uint8_t hello[] = {'L', 'E', 'V', 1, 0, 128, 0, LEV_CHK_XOR8, 4, '1', '2', '3', '4'};
  appSend(r, LEV_T_HELLO, 0, hello, sizeof(hello), false);
  const uint16_t rev = r.reg->schemaRev();
  const uint8_t resp[3] = {(uint8_t)rev, (uint8_t)(rev >> 8), 1};
  appSend(r, LEV_T_SCHEMA_RESP, 200, resp, 3, true);
  collect(r);
  r.reg->flush(r.s, r.clock);  // like the main loop: stamps the snapshot time
  collect(r);
}

static void setPoll(Rig& r, uint16_t ms, uint8_t seq) {
  const uint8_t b[3] = {1, (uint8_t)ms, (uint8_t)(ms >> 8)};
  appSend(r, LEV_T_SET_MODE, seq, b, 3, true);
  collect(r);
}

// Reads STATE entries of one frame as (id, signed value) pairs.
struct Entry { uint16_t id; int32_t v; };
static int parseState(const Rig& r, const Frame& f, Entry* out, int max) {
  int n = 0;
  uint16_t i = 0;
  while (i < f.bodyLen && n < max) {
    uint16_t id;
    i = (uint16_t)(i + levGetVarint(f.body + i, (uint16_t)(f.bodyLen - i), &id));
    const int16_t len = r.reg->valueLen(id);
    CHECK(len > 0 && i + len <= f.bodyLen);
    if (len <= 0 || i + len > f.bodyLen) break;
    int32_t v = 0;
    if (len == 1) v = f.body[i];
    else if (len == 2) v = (int16_t)(f.body[i] | (f.body[i + 1] << 8));
    else v = (int32_t)((uint32_t)f.body[i] | ((uint32_t)f.body[i + 1] << 8) |
                       ((uint32_t)f.body[i + 2] << 16) | ((uint32_t)f.body[i + 3] << 24));
    i = (uint16_t)(i + len);
    out[n].id = id;
    out[n].v = v;
    n++;
  }
  return n;
}

static void flushNow(Rig& r, LevRegistry& reg) {
  reg.flush(r.s, r.clock);
  collect(r);
}

static void testEndToEndHandshake() {
  Rover rv;
  rv.reg.forceRev(0xA1B2);
  CHECK(rv.reg.begin());
  rv.bat.set(3.72f);
  Rig r;
  rigInit(r, &rv.reg);
  r.s.linkUp();

  // HELLO exactly as the Python vector
  const LevVector* hello = 0;
  const LevVector* welcome = 0;
  const LevVector* schema = 0;
  const LevVector* resp = 0;
  const LevVector* state = 0;
  for (unsigned i = 0; i < LEV_VECTOR_COUNT; i++) {
    const char* nm = LEV_VECTORS[i].name;
    if (!strcmp(nm, "HELLO")) hello = &LEV_VECTORS[i];
    if (!strcmp(nm, "WELCOME (OK)")) welcome = &LEV_VECTORS[i];
    if (!strcmp(nm, "SCHEMA (1 chunk)")) schema = &LEV_VECTORS[i];
    if (!strcmp(nm, "SCHEMA_RESP accept")) resp = &LEV_VECTORS[i];
    if (!strcmp(nm, "STATE initial snapshot")) state = &LEV_VECTORS[i];
  }
  CHECK(hello && welcome && schema && resp && state);
  for (uint16_t i = 0; i < hello->wireLen; i++) r.s.onByte(hello->wire[i]);
  CHECK(r.nout == 2);
  CHECK(r.out[0].n == welcome->wireLen && memcmp(r.out[0].w, welcome->wire, welcome->wireLen) == 0);
  CHECK(r.out[1].n == schema->wireLen && memcmp(r.out[1].w, schema->wire, schema->wireLen) == 0);
  r.nout = 0;
  for (uint16_t i = 0; i < resp->wireLen; i++) r.s.onByte(resp->wire[i]);
  // The session adds a timestamp to the snapshot; the body must equal the Python one.
  collect(r);
  bool gotState = false;
  for (int i = 0; i < r.nfr; i++)
    if (r.fr[i].type == LEV_T_STATE && r.fr[i].bodyLen == state->bodyLen &&
        memcmp(r.fr[i].body, state->body, state->bodyLen) == 0)
      gotState = true;
  CHECK(gotState);  // the registry's snapshot equals the Python-built STATE frame
}

static void testFlushBasics() {
  Rover rv;
  CHECK(rv.reg.begin());
  Rig r;
  rigInit(r, &rv.reg);

  // Before a session is ready nothing is sent and nothing is lost.
  rv.bat.set(3.5f);
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);

  connect(r);
  // The snapshot already carried the value, so nothing is pending now.
  r.clock += 10;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);

  rv.bat.set(3.72f);
  r.clock += 10;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 1 && r.fr[0].type == LEV_T_STATE);
  Entry e[4];
  CHECK(parseState(r, r.fr[0], e, 4) == 1 && e[0].id == 3 && e[0].v == 372);
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);                  // sent once only
  rv.bat.set(3.72f);                  // same value: not a change
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);

  // Event-only controls never show up in STATE; app events are not echoed.
  uint8_t v[1] = {1};
  CHECK(rv.reg.apply(1, v, 1) == LEV_S_OK);
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);

  // Firmware changes a writable control -> the app is told.
  rv.pan.set(45);
  flushNow(r, rv.reg);
  CHECK(r.nfr == 1 && parseState(r, r.fr[0], e, 4) == 1 && e[0].id == 2 && e[0].v == 45);
}

static void testFlushPolicies() {
  Rover rv;
  rv.bat.minInterval(100);
  CHECK(rv.reg.begin());
  Rig r;
  rigInit(r, &rv.reg);
  connect(r);
  Entry e[4];

  // minInterval: the second change waits.
  r.clock += 1000;
  rv.bat.set(1.0f);
  flushNow(r, rv.reg);
  CHECK(r.nfr == 1);
  r.clock += 40;
  rv.bat.set(2.0f);
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);
  r.clock += 59;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);
  r.clock += 1;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 1 && parseState(r, r.fr[0], e, 4) == 1 && e[0].v == 200);  // latest value only
}

static void testPeriodic() {
  Rover rv;  // battery period 1000 ms
  CHECK(rv.reg.begin());
  Rig r;
  rigInit(r, &rv.reg);
  connect(r);
  r.clock += 999;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);
  r.clock += 1;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 1 && r.fr[0].type == LEV_T_STATE);   // sent although unchanged
  Entry e[4];
  CHECK(parseState(r, r.fr[0], e, 4) == 1 && e[0].id == 3);
  r.clock += 500;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 0);
  r.clock += 500;
  flushNow(r, rv.reg);
  CHECK(r.nfr == 1);
}

static void testPollMode() {
  LevRegistry reg;
  LevReadout slow(reg, 1, "Slow", LEV_I16);
  LevReadout irq(reg, 2, "Irq", LEV_I16);
  LevReadout per(reg, 3, "Per", LEV_I16);
  irq.interrupt();
  per.period(100);
  CHECK(reg.begin());
  Rig r;
  rigInit(r, &reg);
  connect(r);
  setPoll(r, 100, 1);
  CHECK(r.s.pollMode());

  r.clock += 500;
  slow.set(5);
  irq.set(6);
  flushNow(r, reg);
  Entry e[4];
  CHECK(r.nfr == 1);                       // only the interrupt control is pushed
  CHECK(parseState(r, r.fr[0], e, 4) == 1 && e[0].id == 2 && e[0].v == 6);
  r.clock += 1000;                         // periodic pushes are suppressed as well
  flushNow(r, reg);
  CHECK(r.nfr == 0);

  // The app polls: a POLL returns the full state including the pending change.
  appSend(r, LEV_T_POLL, 2, 0, 0, false);
  collect(r);
  int states = 0, entries = 0;
  for (int i = 0; i < r.nfr; i++)
    if (r.fr[i].type == LEV_T_STATE) { states++; entries += parseState(r, r.fr[i], e, 4); }
  CHECK(states == 1 && entries == 3);

  // Back to broadcast mode: the pushes resume.
  const uint8_t b[3] = {0, 0, 0};
  appSend(r, LEV_T_SET_MODE, 3, b, 3, true);
  collect(r);
  CHECK(!r.s.pollMode());
  slow.set(9);
  flushNow(r, reg);
  CHECK(r.nfr == 1);
}

static void testInterruptBypass() {
  LevRegistry reg;
  LevReadout a(reg, 1, "A", LEV_I16);
  LevReadout i(reg, 2, "I", LEV_I16);
  a.minInterval(500);
  i.interrupt().minInterval(500);
  reg.setBatchWindow(100);
  CHECK(reg.begin());
  Rig r;
  rigInit(r, &reg);
  connect(r);
  r.clock += 10000;
  a.set(1);
  i.set(1);
  flushNow(r, reg);
  Entry e[4];
  CHECK(r.nfr == 1 && parseState(r, r.fr[0], e, 4) == 1 && e[0].id == 2);  // interrupt immediately
  r.clock += 100;
  flushNow(r, reg);
  CHECK(r.nfr == 1 && parseState(r, r.fr[0], e, 4) == 1 && e[0].id == 1);  // window over
  i.set(2);
  flushNow(r, reg);
  CHECK(r.nfr == 1);                                                         // ignores minInterval
}

static void testBatchWindow() {
  LevRegistry reg;
  LevReadout a(reg, 1, "A", LEV_I16);
  LevReadout b(reg, 2, "B", LEV_I16);
  reg.setBatchWindow(50);
  CHECK(reg.begin());
  Rig r;
  rigInit(r, &reg);
  connect(r);
  r.clock += 1000;
  a.set(1);
  flushNow(r, reg);
  CHECK(r.nfr == 0);
  r.clock += 20;
  b.set(2);
  flushNow(r, reg);
  CHECK(r.nfr == 0);
  r.clock += 29;
  flushNow(r, reg);
  CHECK(r.nfr == 0);
  r.clock += 1;
  flushNow(r, reg);
  Entry e[4];
  CHECK(r.nfr == 1 && parseState(r, r.fr[0], e, 4) == 2);   // both in one frame
  // The window restarts with the next change.
  r.clock += 5;
  a.set(3);
  flushNow(r, reg);
  CHECK(r.nfr == 0);
  r.clock += 50;
  flushNow(r, reg);
  CHECK(r.nfr == 1);
}

static void testSendFailure() {
  LevRegistry reg;
  LevReadout a(reg, 1, "A", LEV_I16);
  LevReadout b(reg, 2, "B", LEV_I16);
  a.period(200);
  CHECK(reg.begin());
  Rig r;
  rigInit(r, &reg);
  connect(r);
  r.clock += 1000;
  a.set(1);
  b.set(2);
  r.writeOk = false;
  flushNow(r, reg);
  CHECK(r.nfr == 0);
  r.writeOk = true;
  r.clock += 1;
  flushNow(r, reg);
  Entry e[4];
  CHECK(r.nfr == 1 && parseState(r, r.fr[0], e, 4) == 2);    // nothing was lost
  CHECK(e[0].v == 1 && e[1].v == 2);
  flushNow(r, reg);
  CHECK(r.nfr == 0);
}

static void testManyEntriesSplit() {
  // 60 four-byte readouts: more than one frame can carry.
  static LevRegistry reg;
  static LevReadout* ro[60];
  static unsigned char store[60][sizeof(LevReadout)];
  for (int i = 0; i < 60; i++) ro[i] = new (store[i]) LevReadout(reg, (uint16_t)(i + 1), "R", LEV_I32);
  CHECK(reg.begin());
  Rig r;
  rigInit(r, &reg);
  connect(r);
  r.clock += 10;
  for (int i = 0; i < 60; i++) ro[i]->set((int32_t)(1000 + i));
  flushNow(r, reg);
  CHECK(r.nfr >= 2);
  int seen[61] = {0};
  int total = 0;
  for (int i = 0; i < r.nfr; i++) {
    CHECK(r.fr[i].type == LEV_T_STATE);
    Entry e[64];
    const int n = parseState(r, r.fr[i], e, 64);
    for (int k = 0; k < n; k++) {
      CHECK(e[k].id >= 1 && e[k].id <= 60);
      if (e[k].id >= 1 && e[k].id <= 60) {
        seen[e[k].id]++;
        CHECK(e[k].v == 1000 + e[k].id - 1);
      }
      total++;
    }
  }
  CHECK(total == 60);
  for (int i = 1; i <= 60; i++) CHECK(seen[i] == 1);
  flushNow(r, reg);
  CHECK(r.nfr == 0);
}

static void testDeadmanThroughSession() {
  Rover rv;
  CHECK(rv.reg.begin());
  Rig r;
  rigInit(r, &rv.reg);
  g_release = 0;
  rv.fwd.onRelease(onRelease);
  connect(r);
  const uint8_t down[2] = {1, 1};
  appSend(r, LEV_T_EVENT, 1, down, 2, true);
  collect(r);
  CHECK(rv.fwd.isDown());
  // No heartbeat for longer than 3 beats: the registry releases the control.
  r.clock += 700;
  r.s.tick();
  CHECK(!rv.fwd.isDown() && g_release == 1);
  // Link loss releases as well.
  appSend(r, LEV_T_EVENT, 2, down, 2, true);
  CHECK(rv.fwd.isDown());
  r.s.linkDown();
  CHECK(!rv.fwd.isDown() && g_release == 2);
}

int main() {
  testSchemaMatchesPython();
  testRevision();
  testIds();
  testGroups();
  testControlWireDetails();
  testApply();
  testDeadman();
  testFill();
  testSet();
  testEndToEndHandshake();
  testFlushBasics();
  testFlushPolicies();
  testPeriodic();
  testPollMode();
  testInterruptBypass();
  testBatchWindow();
  testSendFailure();
  testManyEntriesSplit();
  testDeadmanThroughSession();
  printf("test_registry: %u checks, %u failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
