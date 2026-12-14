// Minimal stand-in for the ESP32 WiFi library: lets `make arduino-stubs` check
// that src/LevWifi.h compiles. It does not simulate a network.
#ifndef STUB_WIFI_H
#define STUB_WIFI_H
#include <stddef.h>
#include <stdint.h>
enum { WIFI_AP = 2 };
struct WiFiClient {
  operator bool() const { return false; }
  bool connected() { return false; }
  int available() { return 0; }
  int read() { return -1; }
  size_t write(const uint8_t*, size_t n) { return n; }
  void stop() {}
  void setNoDelay(bool) {}
};
struct WiFiServer {
  explicit WiFiServer(uint16_t) {}
  void begin() {}
  WiFiClient available() { return WiFiClient(); }
};
struct WiFiClass {
  void mode(int) {}
  bool softAP(const char*, const char*) { return true; }
};
static WiFiClass WiFi;
#endif
