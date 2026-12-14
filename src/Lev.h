// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: the object a sketch talks to.
//
//   Lev lev;
//   LevStreamTransport<HardwareSerial> usb(Serial);
//   LevSlider pan(lev, "Pan", 0, 180, 90);
//
//   void setup() { Serial.begin(115200); lev.deviceName("Rover").token("1234").use(usb); lev.begin(); }
//   void loop()  { lev.update(); }
//
// Lev is a LevRegistry, so controls are declared against it directly.
#ifndef LEV_H
#define LEV_H

#include "LevTransport.h"
#include "core/LevRegistry.h"
#include "core/LevSession.h"

#ifndef LEV_MAX_TRANSPORTS
#define LEV_MAX_TRANSPORTS 2
#endif

class Lev : public LevRegistry {
 public:
  Lev();

  // ---- configuration (before begin()); every call returns *this ----
  Lev& deviceName(const char* name) { name_ = name; return *this; }
  Lev& firmwareVersion(const char* v) { fw_ = v; return *this; }
  // PIN / token the app must send. Omit for open mode (only allowed on links
  // that are not an open radio access point; transports decide).
  Lev& token(const char* t);
  Lev& uid(const uint8_t* id, uint8_t len);
  // Logging is denied unless the sketch allows it (PROTOCOL.md 12).
  Lev& allowLogging(bool allow) { allowLogging_ = allow; return *this; }
  Lev& heartbeat(uint16_t intervalMs, uint8_t misses);
  Lev& onConnect(void (*fn)()) { onConnect_ = fn; return *this; }
  Lev& onDisconnect(void (*fn)()) { onDisconnect_ = fn; return *this; }
  Lev& use(LevTransport& t);  // up to LEV_MAX_TRANSPORTS
  Lev& clock(uint32_t (*millisFn)()) { clock_ = millisFn; return *this; }

  // ---- run ----
  bool begin();   // checks the controls, starts the transports; false = see error()
  void update();  // call from loop(): never blocks
  // Call after adding or removing controls at runtime: the app is asked to accept the new layout.
  bool schemaChanged();
  bool connected() const;  // an app is connected and ready

 private:
  struct Slot {
    Lev* lev;
    LevTransport* t;
    bool up;
    LevSession s;
    LevSessionConfig cfg;
    LevHooks hooks;
    uint8_t rx[LEV_MAX_FRAME];
    uint8_t tx[LEV_COBS_BUF(LEV_MAX_FRAME)];
  };
  static uint32_t hMillis(void* c);
  static bool hWrite(void* c, const uint8_t* w, uint16_t n);
  static uint16_t hRev(void* c);
  static uint16_t hSize(void* c);
  static uint16_t hRead(void* c, uint16_t o, uint8_t* b, uint16_t m);
  static int16_t hVLen(void* c, uint16_t id);
  static uint8_t hApply(void* c, uint16_t id, const uint8_t* v, uint8_t n);
  static uint16_t hFill(void* c, uint16_t* cur, uint8_t* b, uint16_t cap, bool* more);
  static bool hDead(void* c);
  static void hRel(void* c);
  static bool hLog(void* c);
  static void hConnect(void* c);
  static void hDisconnect(void* c);
  static void hClose(void* c);

  const char* name_;
  const char* fw_;
  uint8_t token_[32];
  uint8_t tokenLen_;
  uint8_t uid_[16];
  uint8_t uidLen_;
  bool allowLogging_;
  uint16_t hbMs_;
  uint8_t hbMisses_;
  void (*onConnect_)();
  void (*onDisconnect_)();
  uint32_t (*clock_)();
  LevShared shared_;
  Slot slots_[LEV_MAX_TRANSPORTS];
  uint8_t nSlots_;
  bool started_;
};

#endif  // LEV_H
