// SPDX-License-Identifier: LGPL-2.1-or-later
// Host tests for the Lev facade (src/Lev.cpp) with a fake transport.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/LevMain.h"
#include "../src/core/LevCodec.h"
#include "../src/core/LevFrame.h"

static unsigned g_checks = 0, g_failed = 0;
#define CHECK(cond)                                                 \
  do {                                                              \
    g_checks++;                                                     \
    if (!(cond)) {                                                  \
      g_failed++;                                                   \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
    }                                                               \
  } while (0)

static uint32_t g_clock = 1000;
static uint32_t fakeMillis() { return g_clock; }

struct Fake : public LevTransport {
  bool up, wire, beginOk, openLink;
  uint8_t rxq[2048];
  int rxHead, rxTail;
  struct { uint8_t type, body[300]; uint16_t n; } fr[32];
  int nfr;
  int disconnects;
  Fake() : up(false), wire(false), beginOk(true), openLink(false), rxHead(0), rxTail(0), nfr(0), disconnects(0) {}
  bool begin() { return beginOk; }
  bool connected() { return up; }
  int read() { return rxHead < rxTail ? rxq[rxHead++] : -1; }
  bool write(const uint8_t* d, uint16_t n) {
    uint8_t buf[LEV_FRAME_ABSOLUTE_MAX];
    LevCobsDecoder dec;
    dec.init(buf, sizeof(buf));
    LevRxResult r = LEV_RX_NONE;
    for (uint16_t i = 0; i < n; i++) { LevRxResult x = dec.feed(d[i]); if (x != LEV_RX_NONE) r = x; }
    CHECK(r == LEV_RX_FRAME);
    LevFrame f;
    CHECK(levFrameParse(dec.data(), dec.length(), &f) == LEV_PARSE_OK);
    if (nfr < 32) { fr[nfr].type = f.type; fr[nfr].n = f.bodyLen; memcpy(fr[nfr].body, f.body, f.bodyLen); nfr++; }
    return true;
  }
  void disconnect() { disconnects++; up = false; }
  bool isWire() const { return wire; }
  bool isOpenLink() const { return openLink; }

  void send(uint8_t type, uint8_t seq, const uint8_t* body, uint16_t n, bool ack = false) {
    uint8_t buf[LEV_COBS_BUF(LEV_FRAME_ABSOLUTE_MAX)];
    LevFrameSpec s = {type, seq, LEV_CHK_XOR8, ack, false, false, 0};
    uint16_t w = levFrameBuild(buf, sizeof(buf), s, body, n);
    CHECK(w != 0);
    memcpy(rxq + rxTail, buf, w);
    rxTail += w;
  }
  void hello(const char* tok) {
    uint8_t b[64], n = 0;
    b[n++] = 'L'; b[n++] = 'E'; b[n++] = 'V'; b[n++] = 1; b[n++] = 0; b[n++] = 128; b[n++] = 0;
    b[n++] = LEV_CHK_XOR8; b[n++] = (uint8_t)strlen(tok);
    memcpy(b + n, tok, strlen(tok)); n = (uint8_t)(n + strlen(tok));
    send(LEV_T_HELLO, 0, b, n);
  }
  int count(uint8_t type) { int c = 0; for (int i = 0; i < nfr; i++) c += fr[i].type == type; return c; }
  void clear() { nfr = 0; rxHead = rxTail = 0; }
};

static int g_conn, g_disc, g_slider;
static void onConn() { g_conn++; }
static void onDisc() { g_disc++; }
static void onSlider(int v) { g_slider = v; }

static void acceptSchema(Fake& f, Lev& lev) {
  const uint16_t rev = lev.schemaRev();
  const uint8_t r[3] = {(uint8_t)rev, (uint8_t)(rev >> 8), 1};
  f.send(LEV_T_SCHEMA_RESP, 200, r, 3, true);
}

static void testBasics() {
  g_conn = g_disc = 0;
  Lev lev;
  Fake t;
  LevSlider pan(lev, "Pan", 0, 180, 90);
  LevReadout bat(lev, "Battery", LEV_I16, "V");
  pan.onChange(onSlider);
  bat.decimals(2);
  lev.deviceName("Rover").token("1234").onConnect(onConn).onDisconnect(onDisc).use(t).clock(fakeMillis);
  CHECK(lev.begin());
  CHECK(pan.id() == 1 && bat.id() == 2);

  lev.update();
  CHECK(!lev.connected() && t.nfr == 0);

  t.up = true;
  t.hello("1234");
  lev.update();
  CHECK(t.count(LEV_T_WELCOME) == 1 && t.count(LEV_T_SCHEMA) == 1);
  t.nfr = 0;
  acceptSchema(t, lev);
  lev.update();
  CHECK(lev.connected() && g_conn == 1 && t.count(LEV_T_STATE) == 1);
  t.nfr = 0;

  // event from the app reaches the sketch's callback
  const uint8_t ev[3] = {1, 45, 0};
  t.send(LEV_T_EVENT, 1, ev, 3, true);
  lev.update();
  CHECK(g_slider == 45 && pan.value() == 45 && t.count(LEV_T_ACK) == 1);
  t.nfr = 0;

  // value changed by the sketch is pushed
  g_clock += 10;
  bat.set(3.72f);
  lev.update();
  CHECK(t.count(LEV_T_STATE) == 1);

  // link loss: failsafe hook runs
  t.up = false;
  lev.update();
  CHECK(g_disc == 1 && !lev.connected());
}

static void testWrongToken() {
  Lev lev;
  Fake t;
  LevButton b(lev, "B");
  lev.token("1234").use(t).clock(fakeMillis);
  CHECK(lev.begin());
  t.up = true;
  t.hello("9999");
  lev.update();
  CHECK(t.count(LEV_T_WELCOME) == 1 && t.count(LEV_T_SCHEMA) == 0 && !lev.connected());
}

static void testBeginErrors() {
  Lev a;  // no transport
  LevButton ba(a, "B");
  a.clock(fakeMillis);
  CHECK(!a.begin() && a.error() != NULL);

  Lev b;  // duplicate ids
  Fake t;
  LevButton x(b, 3, "X"), y(b, 3, "Y");
  (void)x; (void)y;
  b.use(t).clock(fakeMillis);
  CHECK(!b.begin() && b.error() != NULL);

  Lev c;  // transport that fails to start still lets the others run
  Fake bad, good;
  bad.beginOk = false;
  LevButton z(c, "Z");
  c.use(bad).use(good).clock(fakeMillis);
  CHECK(!c.begin());
  good.up = true;
  good.hello("");
  c.update();
  CHECK(good.count(LEV_T_WELCOME) == 1);
}

static void testTwoTransportsOneSession() {
  Lev lev;
  Fake a, b;
  LevButton btn(lev, "B");
  lev.use(a).use(b).clock(fakeMillis);
  CHECK(lev.begin());
  a.up = true;
  a.hello("");
  lev.update();
  acceptSchema(a, lev);
  lev.update();
  CHECK(lev.connected());
  a.nfr = 0;
  b.up = true;
  b.hello("");
  lev.update();
  CHECK(b.count(LEV_T_WELCOME) == 1 && b.count(LEV_T_SCHEMA) == 0);  // BUSY, no schema
  CHECK(b.fr[0].body[0] == LEV_W_BUSY);
}

static void testOpenLinkNeedsToken() {
  Lev a;
  Fake t;
  t.openLink = true;
  LevButton b(a, "B");
  a.use(t).clock(fakeMillis);
  CHECK(!a.begin() && a.error() != NULL);
  Lev c;
  Fake u;
  u.openLink = true;
  LevButton b2(c, "B");
  c.token("1234").use(u).clock(fakeMillis);
  CHECK(c.begin());
}

static void testWireNoHelloTimeout() {
  Lev lev;
  Fake t;
  t.wire = true;
  t.up = true;
  LevButton btn(lev, "B");
  lev.use(t).clock(fakeMillis);
  CHECK(lev.begin());
  lev.update();
  g_clock += 60000;
  lev.update();
  CHECK(t.disconnects == 0);
  // wireless link: silence closes it
  Lev l2;
  Fake w;
  LevButton b2(l2, "B");
  l2.use(w).clock(fakeMillis);
  CHECK(l2.begin());
  w.up = true;
  l2.update();
  g_clock += 6000;
  l2.update();
  CHECK(w.disconnects == 1);
}

static void testLoggingDeniedByDefault() {
  Lev lev;
  Fake t;
  LevButton b(lev, "B");
  lev.use(t).clock(fakeMillis);
  CHECK(lev.begin());
  t.up = true;
  t.hello("");
  lev.update();
  acceptSchema(t, lev);
  lev.update();
  t.nfr = 0;
  t.send(LEV_T_LOG_REQ, 1, 0, 0, true);
  lev.update();
  CHECK(t.count(LEV_T_LOG_PERM) == 1);
  for (int i = 0; i < t.nfr; i++) if (t.fr[i].type == LEV_T_LOG_PERM) CHECK(t.fr[i].body[0] == 0);

  Lev l2;
  Fake u;
  LevButton b2(l2, "B");
  l2.allowLogging(true).use(u).clock(fakeMillis);
  CHECK(l2.begin());
  u.up = true;
  u.hello("");
  l2.update();
  acceptSchema(u, l2);
  l2.update();
  u.nfr = 0;
  u.send(LEV_T_LOG_REQ, 1, 0, 0, true);
  l2.update();
  for (int i = 0; i < u.nfr; i++) if (u.fr[i].type == LEV_T_LOG_PERM) CHECK(u.fr[i].body[0] == 1);
}

static void testNullConfig() {
  Lev lev;
  Fake t;
  LevButton b(lev, "B");
  lev.token(NULL).uid(NULL, 6).deviceName("x").use(t).clock(fakeMillis);  // must not crash; open mode
  CHECK(lev.begin());
  t.up = true;
  t.hello("anything");
  lev.update();
  CHECK(t.count(LEV_T_WELCOME) == 1 && t.fr[0].body[0] == 0);  // accepted: no token set
}

static void testSchemaChanged() {
  Lev lev;
  Fake t;
  LevButton b(lev, "B");
  lev.use(t).clock(fakeMillis);
  CHECK(lev.begin());
  t.up = true;
  t.hello("");
  lev.update();
  acceptSchema(t, lev);
  lev.update();
  t.nfr = 0;
  LevToggle extra(lev, "Extra");
  const uint16_t before = lev.schemaRev();
  CHECK(lev.schemaChanged());
  CHECK(lev.schemaRev() != before && extra.id() == 2);
  CHECK(t.count(LEV_T_SCHEMA) == 1);
}

int main() {
  testBasics();
  testWrongToken();
  testBeginErrors();
  testTwoTransportsOneSession();
  testOpenLinkNeedsToken();
  testWireNoHelloTimeout();
  testLoggingDeniedByDefault();
  testNullConfig();
  testSchemaChanged();
  printf("test_lev: %u checks, %u failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
