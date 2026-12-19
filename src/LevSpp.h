// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: Classic Bluetooth SPP transport (ESP32 only).
//
//   LevSpp spp("Rover");
//   lev.token("1234").use(spp);
//
// Needs the Bluedroid stack: it cannot be combined with the NimBLE backend, and
// it is not available on ESP32-S3/C3/C6 (no Classic Bluetooth). Android only.
// Include this file explicitly: it pulls in BluetoothSerial.
//
// NOT YET TESTED ON HARDWARE (see docs/TODO.md).
#ifndef LEV_SPP_H
#define LEV_SPP_H

#if defined(ESP32)

#if defined(LEV_BLE_BACKEND) && defined(LEV_BLE_NIMBLE) && LEV_BLE_BACKEND == LEV_BLE_NIMBLE
#error "LevSpp needs the Bluedroid stack; it cannot be used together with the NimBLE backend"
#endif

#include <BluetoothSerial.h>

#include "LevTransport.h"

class LevSpp : public LevTransport {
 public:
  explicit LevSpp(const char* name) : name_(name) {}

  bool begin() { return bt_.begin(name_); }
  bool connected() { return bt_.hasClient(); }
  int read() { return bt_.available() > 0 ? bt_.read() : -1; }
  bool write(const uint8_t* d, uint16_t n) { return bt_.write(d, n) == n; }
  void disconnect() { bt_.disconnect(); }

 private:
  const char* name_;
  BluetoothSerial bt_;
};

#endif  // ESP32
#endif  // LEV_SPP_H
