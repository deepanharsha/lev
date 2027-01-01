// Minimal stand-in for Arduino.h so `make arduino-stubs` can syntax-check the
// sketch-facing headers and examples. Not a simulation.
#ifndef STUB_ARDUINO_H
#define STUB_ARDUINO_H
#include <stddef.h>
#include <stdint.h>
enum { OUTPUT = 1, INPUT = 0, HIGH = 1, LOW = 0, LED_BUILTIN = 2, A0 = 17 };
inline void pinMode(uint8_t, uint8_t) {}
inline void digitalWrite(uint8_t, uint8_t) {}
inline void delayMicroseconds(uint32_t) {}
inline unsigned long pulseIn(uint8_t, uint8_t, unsigned long = 1000000UL) { return 0; }
inline void analogWrite(uint8_t, int) {}
inline int analogRead(uint8_t) { return 0; }
inline uint32_t millis() { return 0; }
inline void delay(uint32_t) {}
struct HardwareSerial {
  void begin(unsigned long) {}
  int available() { return 0; }
  int read() { return -1; }
  size_t write(const uint8_t*, size_t n) { return n; }
  void println(int) {}
};
static HardwareSerial Serial;
static HardwareSerial Serial1;
#define abs(x) ((x) < 0 ? -(x) : (x))
#endif
