// Stand-in for the ESP32 BluetoothSerial library (syntax checks only).
#ifndef STUB_BTSERIAL_H
#define STUB_BTSERIAL_H
#include <stddef.h>
#include <stdint.h>
struct BluetoothSerial {
  bool begin(const char*) { return true; }
  bool hasClient() { return false; }
  int available() { return 0; }
  int read() { return -1; }
  size_t write(const uint8_t*, size_t n) { return n; }
  bool disconnect() { return true; }
};
#endif
