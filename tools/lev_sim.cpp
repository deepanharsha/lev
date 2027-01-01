// SPDX-License-Identifier: LGPL-2.1-or-later
// lev_sim: the real firmware library running on a computer. It speaks LEVP on
// stdin/stdout (a "wire" transport), so tools/lev_client.py can talk to it:
//   python3 tools/lev_client.py --exec build/lev_sim --pin 1234
// It declares the rover from docs/PROTOCOL.md plus a few more controls, and logs
// what the firmware callbacks receive to stderr.
#include <poll.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include "../src/LevMain.h"

struct StdioStream {
  uint8_t buf[512];
  int head, tail;
  bool eof;
  StdioStream() : head(0), tail(0), eof(false) {}
  void fill() {
    if (head < tail || eof) return;
    pollfd p = {0, POLLIN, 0};
    if (poll(&p, 1, 0) > 0 && (p.revents & (POLLIN | POLLHUP))) {
      ssize_t n = ::read(0, buf, sizeof(buf));
      if (n <= 0) { eof = true; return; }
      head = 0;
      tail = (int)n;
    }
  }
  int available() { fill(); return tail - head; }
  int read() { fill(); return head < tail ? buf[head++] : -1; }
  size_t write(const uint8_t* d, size_t n) {
    size_t off = 0;
    while (off < n) {
      ssize_t k = ::write(1, d + off, n - off);
      if (k <= 0) return off;
      off += (size_t)k;
    }
    return n;
  }
};

static uint32_t nowMs() {
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static StdioStream io;
static Lev lev;
static LevStreamTransport<StdioStream> wire(io);

static LevHoldButton forwardBtn(lev, 1, "Forward");
static LevSlider pan(lev, 2, "Pan", 0, 180, 90);
static LevReadout battery(lev, 3, "Battery", LEV_I16, "V");
static LevToggle light(lev, 4, "Light");
static LevDPad dpad(lev, 5, "Move");
static LevJoystick stick(lev, 6, "Stick", 100);
static LevSlider steer(lev, 7, "Steer", -90, 90, 0);

static void onForward(bool held) { fprintf(stderr, "[fw] Forward %s\n", held ? "HELD" : "released"); }
static void onPan(int v) { fprintf(stderr, "[fw] Pan = %d\n", v); }
static void onLight(bool on) { fprintf(stderr, "[fw] Light %s\n", on ? "on" : "off"); }
static void onMove(uint8_t m) { fprintf(stderr, "[fw] Move mask %d\n", m); }
static void onStick(int x, int y) { fprintf(stderr, "[fw] Stick %d,%d\n", x, y); }
static void onSteer(int v) { fprintf(stderr, "[fw] Steer %d\n", v); }
static void onDisc() { fprintf(stderr, "[fw] disconnected\n"); }

int main() {
  forwardBtn.group("Drive").onChange(onForward);
  pan.group("Drive").onChange(onPan);
  battery.group("Telemetry").decimals(2).range(0, 500).loggable().period(1000);
  battery.set(3.72f);
  light.onChange(onLight);
  dpad.onChange(onMove);
  stick.onChange(onStick);
  steer.spring(0).onChange(onSteer);
  lev.deviceName("lev_sim").firmwareVersion("sim").token("1234").onDisconnect(onDisc).use(wire).clock(nowMs);
  if (!lev.begin()) {
    fprintf(stderr, "begin failed: %s\n", lev.error());
    return 1;
  }
  uint32_t lastBat = nowMs();
  float volts = 3.72f;
  while (!io.eof) {
    lev.update();
    const uint32_t t = nowMs();
    if (t - lastBat >= 1500) {  // a slowly draining battery, to see pushes arrive
      lastBat = t;
      volts -= 0.01f;
      battery.set(volts);
    }
    usleep(1000);
  }
  return 0;
}
