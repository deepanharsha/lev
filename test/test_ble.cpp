// SPDX-License-Identifier: LGPL-2.1-or-later
// Host tests for the stack-independent BLE logic (src/LevBleLink.h).
#include <stdio.h>
#include <string.h>

#include "../src/LevBleLink.h"

static unsigned g_checks = 0, g_failed = 0;
#define CHECK(cond)                                          \
  do {                                                       \
    g_checks++;                                              \
    if (!(cond)) {                                           \
      g_failed++;                                            \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                        \
  } while (0)

struct Fake : public LevBleLink {
  uint8_t got[2048];
  int total, chunks, maxChunk, failAfter;
  Fake() : total(0), chunks(0), maxChunk(0), failAfter(-1) {}
  bool begin() { return true; }
 protected:
  bool notify(const uint8_t* d, uint16_t n) {
    if (failAfter >= 0 && chunks >= failAfter) return false;
    memcpy(got + total, d, n);
    total += n;
    chunks++;
    if (n > maxChunk) maxChunk = n;
    return true;
  }
};

static void testChunking() {
  uint8_t frame[600];
  for (int i = 0; i < 600; i++) frame[i] = (uint8_t)(i * 7 + 1);
  Fake f;
  CHECK(!f.write(frame, 10));  // nobody connected
  f.onConnection(true);
  CHECK(f.connected() && f.mtu() == 23);
  CHECK(f.write(frame, 100));  // default MTU 23 -> 20-byte chunks
  CHECK(f.total == 100 && f.maxChunk == 20 && f.chunks == 5 && memcmp(f.got, frame, 100) == 0);

  Fake g;
  g.onConnection(true);
  g.onMtu(247);
  CHECK(g.write(frame, 600));
  CHECK(g.maxChunk == 244 && g.chunks == 3 && g.total == 600 && memcmp(g.got, frame, 600) == 0);
  g.onMtu(517);  // never more than 244 per notification
  g.total = g.chunks = g.maxChunk = 0;
  CHECK(g.write(frame, 600) && g.maxChunk == 244);

  CHECK(g.write(frame, 0));  // empty write is a no-op
  Fake h;
  h.onConnection(true);
  h.failAfter = 2;
  CHECK(!h.write(frame, 100) && h.chunks == 2);  // a refused notification is reported

  g.onConnection(false);
  CHECK(!g.connected() && g.mtu() == 23);  // MTU is per connection
}

static void testRing() {
  Fake f;
  CHECK(f.read() == -1);
  const uint8_t a[5] = {1, 2, 3, 4, 5};
  f.onRx(a, 5);
  for (int i = 1; i <= 5; i++) CHECK(f.read() == i);
  CHECK(f.read() == -1);

  // wrap around many times, in uneven pieces, in order
  uint8_t next = 0, expect = 0;
  for (int round = 0; round < 500; round++) {
    uint8_t buf[37];
    const int n = 1 + (round * 13) % 37;
    for (int i = 0; i < n; i++) buf[i] = next++;
    f.onRx(buf, (uint16_t)n);
    int b;
    while ((b = f.read()) >= 0) CHECK(b == expect++);
  }
  CHECK(expect == next && f.droppedBytes() == 0);

  // overflow drops the newest bytes and counts them; earlier bytes survive
  Fake g;
  static uint8_t big[LEV_BLE_RX_BYTES + 50];
  for (unsigned i = 0; i < sizeof(big); i++) big[i] = (uint8_t)i;
  g.onRx(big, sizeof(big));
  CHECK(g.droppedBytes() == 51);  // one slot is kept free
  for (unsigned i = 0; i < LEV_BLE_RX_BYTES - 1; i++) CHECK(g.read() == (int)(uint8_t)i);
  CHECK(g.read() == -1);
}

int main() {
  testChunking();
  testRing();
  printf("test_ble: %u checks, %u failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
