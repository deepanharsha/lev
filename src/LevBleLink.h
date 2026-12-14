// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: the stack-independent half of the BLE transport.
// A backend (NimBLE or Bluedroid, see LevBle.h) feeds it received bytes and
// connection events from the Bluetooth task and implements notify(); this
// class turns that into the polled LevTransport the library expects.
#ifndef LEV_BLE_LINK_H
#define LEV_BLE_LINK_H

#include <stdint.h>

#include "LevTransport.h"

#ifndef LEV_BLE_RX_BYTES
#define LEV_BLE_RX_BYTES 512  // must be a power of two
#endif

// GATT identifiers (PROTOCOL.md 14.3)
#define LEV_BLE_SERVICE_UUID "327ef519-a81b-42b0-8c4a-b5a32c6ee118"
#define LEV_BLE_RX_UUID "b3135268-83fa-41a6-8f4d-39ade28d68fd"  // app -> MCU, write without response
#define LEV_BLE_TX_UUID "cf835575-a324-4288-8e2c-c0a5fc792fb9"  // MCU -> app, notify

class LevBleLink : public LevTransport {
 public:
  LevBleLink() : head_(0), tail_(0), conn_(false), mtu_(23), dropped_(0) {}

  // ---- LevTransport ----
  bool connected() { return conn_; }
  int read() {
    if (tail_ == head_) return -1;
    const uint8_t b = ring_[tail_];
    tail_ = (uint16_t)((tail_ + 1) & (LEV_BLE_RX_BYTES - 1));
    return b;
  }
  // Splits the frame into MTU-3 byte notifications (PROTOCOL.md 14.3).
  bool write(const uint8_t* d, uint16_t n) {
    if (!conn_) return false;
    uint16_t chunk = (uint16_t)(mtu_ > 3 ? mtu_ - 3 : 20);
    if (chunk > 244) chunk = 244;
    for (uint16_t off = 0; off < n;) {
      uint16_t k = (uint16_t)(n - off);
      if (k > chunk) k = chunk;
      if (!notify(d + off, k)) return false;
      off = (uint16_t)(off + k);
    }
    return true;
  }

  uint32_t droppedBytes() const { return dropped_; }  // RX ring overflow counter
  uint16_t mtu() const { return mtu_; }

  // ---- for backends: call these from the Bluetooth callbacks ----
  void onRx(const uint8_t* d, uint16_t n) {  // single producer (the BT task)
    for (uint16_t i = 0; i < n; i++) {
      const uint16_t next = (uint16_t)((head_ + 1) & (LEV_BLE_RX_BYTES - 1));
      if (next == tail_) { dropped_++; continue; }  // full: drop, COBS resyncs
      ring_[head_] = d[i];
      head_ = next;
    }
  }
  void onConnection(bool up) {
    if (!up) mtu_ = 23;
    conn_ = up;
  }
  void onMtu(uint16_t mtu) { mtu_ = mtu; }

 protected:
  // Send one notification of at most MTU-3 bytes. Return false if it was refused.
  virtual bool notify(const uint8_t* d, uint16_t n) = 0;

 private:
  uint8_t ring_[LEV_BLE_RX_BYTES];
  volatile uint16_t head_, tail_;
  volatile bool conn_;
  volatile uint16_t mtu_;
  uint32_t dropped_;
};

#endif  // LEV_BLE_LINK_H
