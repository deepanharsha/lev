// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: the interface every link (Wi-Fi, BLE, SPP,
// USB Serial, or your own) implements. The library polls it from Lev::update();
// a transport never blocks and never calls back into the library.
#ifndef LEV_TRANSPORT_H
#define LEV_TRANSPORT_H

#include <stdint.h>

class LevTransport {
 public:
  virtual ~LevTransport() {}
  // Start the link (open the access point, start advertising, ...). Called once
  // from Lev::begin(). Return false if it could not start.
  virtual bool begin() = 0;
  // True while a client is connected. For a wire (USB Serial) this is always true.
  virtual bool connected() = 0;
  // Next received byte, or -1 if none is waiting.
  virtual int read() = 0;
  // Send one complete frame. Return false if it could not be sent right now.
  virtual bool write(const uint8_t* data, uint16_t len) = 0;
  // Drop the current client (after a BYE).
  virtual void disconnect() {}
  // True for a plain wire: there is no "client connected" moment, so the
  // library does not time out a missing HELLO.
  virtual bool isWire() const { return false; }
  // True if anyone in radio range can connect (open Wi-Fi AP). Lev::begin()
  // refuses to start such a link without a token (PROTOCOL.md 6.4).
  virtual bool isOpenLink() const { return false; }
};

// USB Serial / UART: wraps anything with Arduino's Stream interface
// (available(), read(), write(buf, n)) without including Arduino headers here.
template <class S>
class LevStreamTransport : public LevTransport {
 public:
  explicit LevStreamTransport(S& stream) : s_(stream) {}
  bool begin() { return true; }  // the sketch calls Serial.begin(baud)
  bool connected() { return true; }
  int read() { return s_.available() > 0 ? (int)s_.read() : -1; }
  bool write(const uint8_t* d, uint16_t n) { return (uint16_t)s_.write(d, n) == n; }
  bool isWire() const { return true; }

 private:
  S& s_;
};

#endif  // LEV_TRANSPORT_H
