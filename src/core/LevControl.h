// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: the control model (PROTOCOL.md section 7).
//
// Controls register themselves with a LevRegistry when they are constructed.
// All state (value, parameters, callbacks) lives in the LevControl base so the
// registry can work through plain pointers without virtual functions; the
// derived classes are thin, typed front ends with fluent configuration:
//
//   LevSlider pan(reg, 4, "Pan", 0, 180, 90);
//   pan.group("Arm").step(5).onChange(movePan);
//
// Portable C++11, no heap, no Arduino includes.
#ifndef LEV_CONTROL_H
#define LEV_CONTROL_H

#include <stdint.h>

#include "LevConfig.h"

class LevRegistry;

// Control types on the wire (PROTOCOL.md 7.4)
enum LevControlType {
  LEV_C_BUTTON = 0x01, LEV_C_HOLD_BUTTON = 0x02, LEV_C_TOGGLE = 0x03,
  LEV_C_SLIDER = 0x04, LEV_C_DPAD = 0x05, LEV_C_JOYSTICK = 0x06,
  LEV_C_READOUT = 0x07, LEV_C_LED = 0x08
};

// Control flags on the wire (PROTOCOL.md 7.5)
#define LEV_CF_READ_ONLY 0x01
#define LEV_CF_LOGGABLE 0x02
#define LEV_CF_INTERRUPT 0x04
#define LEV_CF_SPRING 0x08
#define LEV_CF_DEADMAN 0x10
#define LEV_CF_HIDDEN 0x20
#define LEV_CF_EVENT_ONLY 0x40

#define LEV_ID_AUTO 0xFFFF  // "assign an id for me" (assigned by LevRegistry::begin())
#define LEV_ID_MAX 16383

// Readout value types (PROTOCOL.md 7.4)
enum LevValueType { LEV_U8 = 0, LEV_I16 = 1, LEV_I32 = 2, LEV_F32 = 3, LEV_BOOL = 4 };

enum { LEV_CB_NONE = 0, LEV_CB_PLAIN = 1, LEV_CB_CTX = 2 };

class LevControl {
 public:
  uint16_t id() const { return id_; }
  const char* label() const { return label_; }

 protected:
  LevControl(LevRegistry& reg, uint16_t id, uint8_t type, uint8_t flags, const char* label);
  void setGroup(const char* name);

  friend class LevRegistry;

  LevControl* next_;
  LevRegistry* reg_;
  const char* label_;
  uint16_t id_;
  uint8_t type_;
  uint8_t flags_;
  uint8_t group_;
  uint16_t period_;       // update policy: push at least this often (0 = never)
  uint16_t minInterval_;  // update policy: minimum spacing between pushes (0 = none)
  uint32_t lastSent_;
  volatile uint8_t dirty_;  // firmware changed the value; not yet sent to the app
  uint8_t inFrame_;         // scratch flag used while a STATE frame is assembled
  uint8_t cbKind_;
  void* cbCtx_;

  // Callback of the control's kind. Plain functions or functions with a context.
  union {
    void (*b)(bool);
    void (*bc)(bool, void*);
    void (*i)(int);
    void (*ic)(int, void*);
    void (*m)(uint8_t);
    void (*mc)(uint8_t, void*);
    void (*xy)(int, int);
    void (*xyc)(int, int, void*);
  } fn_;

  // Current value
  union {
    uint8_t u8;
    int16_t i16;
    struct { int16_t x, y; } xy;
    int32_t i32;
    float f32;
  } v_;

  // Type-specific parameters
  union {
    struct { int16_t min, max, rest; uint16_t step; uint8_t decimals; } sl;
    struct { int16_t range; uint8_t axes; } js;
    struct { uint8_t dirs; } dp;
    struct { uint8_t vtype, decimals; const char* unit; int32_t min, max; } ro;
    struct { void (*press)(); void (*release)(); } bt;
  } p_;
};

// Generic fluent configuration. `D` is the derived class so calls can be chained.
template <class D>
class LevControlT : public LevControl {
 public:
  D& group(const char* name) { setGroup(name); return self(); }
  D& loggable() { flags_ |= LEV_CF_LOGGABLE; return self(); }
  D& interrupt() { flags_ |= LEV_CF_INTERRUPT; return self(); }
  D& hidden() { flags_ |= LEV_CF_HIDDEN; return self(); }
  D& period(uint16_t ms) { period_ = ms; return self(); }
  D& minInterval(uint16_t ms) { minInterval_ = ms; return self(); }

 protected:
  LevControlT(LevRegistry& r, uint16_t id, uint8_t type, uint8_t flags, const char* label)
      : LevControl(r, id, type, flags, label) {}
  D& self() { return *static_cast<D*>(this); }
};

// ---- buttons ----------------------------------------------------------------
template <class D>
class LevPressT : public LevControlT<D> {
 public:
  bool isDown() const { return this->v_.u8 != 0; }
  D& onChange(void (*fn)(bool)) { this->fn_.b = fn; this->cbKind_ = LEV_CB_PLAIN; return this->self(); }
  D& onChange(void (*fn)(bool, void*), void* ctx) {
    this->fn_.bc = fn; this->cbCtx_ = ctx; this->cbKind_ = LEV_CB_CTX; return this->self();
  }
  D& onPress(void (*fn)()) { this->p_.bt.press = fn; return this->self(); }
  D& onRelease(void (*fn)()) { this->p_.bt.release = fn; return this->self(); }

 protected:
  LevPressT(LevRegistry& r, uint16_t id, uint8_t type, uint8_t flags, const char* label)
      : LevControlT<D>(r, id, type, flags, label) {}
};

class LevButton : public LevPressT<LevButton> {
 public:
  LevButton(LevRegistry& r, uint16_t id, const char* label)
      : LevPressT<LevButton>(r, id, LEV_C_BUTTON, LEV_CF_EVENT_ONLY, label) {}
  LevButton(LevRegistry& r, const char* label) : LevButton(r, LEV_ID_AUTO, label) {}
};

class LevHoldButton : public LevPressT<LevHoldButton> {
 public:
  LevHoldButton(LevRegistry& r, uint16_t id, const char* label)
      : LevPressT<LevHoldButton>(r, id, LEV_C_HOLD_BUTTON, LEV_CF_DEADMAN | LEV_CF_EVENT_ONLY, label) {}
  LevHoldButton(LevRegistry& r, const char* label) : LevHoldButton(r, LEV_ID_AUTO, label) {}
};

// ---- toggle -----------------------------------------------------------------
class LevToggle : public LevControlT<LevToggle> {
 public:
  LevToggle(LevRegistry& r, uint16_t id, const char* label)
      : LevControlT<LevToggle>(r, id, LEV_C_TOGGLE, 0, label) {}
  LevToggle(LevRegistry& r, const char* label) : LevToggle(r, LEV_ID_AUTO, label) {}
  bool isOn() const { return v_.u8 != 0; }
  void set(bool on) {
    const uint8_t n = on ? 1 : 0;
    if (v_.u8 != n) { v_.u8 = n; dirty_ = 1; }
  }
  void setFromISR(bool on) { set(on); }
  LevToggle& onChange(void (*fn)(bool)) { fn_.b = fn; cbKind_ = LEV_CB_PLAIN; return *this; }
  LevToggle& onChange(void (*fn)(bool, void*), void* ctx) {
    fn_.bc = fn; cbCtx_ = ctx; cbKind_ = LEV_CB_CTX; return *this;
  }
};

// ---- slider -----------------------------------------------------------------
class LevSlider : public LevControlT<LevSlider> {
 public:
  LevSlider(LevRegistry& r, uint16_t id, const char* label, int minV, int maxV, int initial)
      : LevControlT<LevSlider>(r, id, LEV_C_SLIDER, 0, label) {
    p_.sl.min = (int16_t)minV;
    p_.sl.max = (int16_t)maxV;
    p_.sl.rest = (int16_t)initial;
    p_.sl.step = 1;
    p_.sl.decimals = 0;
    v_.i16 = (int16_t)initial;
  }
  LevSlider(LevRegistry& r, const char* label, int minV, int maxV, int initial)
      : LevSlider(r, LEV_ID_AUTO, label, minV, maxV, initial) {}
  int value() const { return v_.i16; }
  void set(int v) {  // firmware changes the value; the app is told
    if (v < p_.sl.min) v = p_.sl.min;
    if (v > p_.sl.max) v = p_.sl.max;
    if (v_.i16 != v) { v_.i16 = (int16_t)v; dirty_ = 1; }
  }
  LevSlider& step(uint16_t s) { p_.sl.step = s; return *this; }
  LevSlider& decimals(uint8_t d) { p_.sl.decimals = d; return *this; }
  // Spring-return slider: snaps back to `rest` when released (PROTOCOL.md 7.4).
  LevSlider& spring(int rest) {
    p_.sl.rest = (int16_t)rest;
    flags_ |= LEV_CF_SPRING | LEV_CF_DEADMAN;
    return *this;
  }
  LevSlider& onChange(void (*fn)(int)) { fn_.i = fn; cbKind_ = LEV_CB_PLAIN; return *this; }
  LevSlider& onChange(void (*fn)(int, void*), void* ctx) {
    fn_.ic = fn; cbCtx_ = ctx; cbKind_ = LEV_CB_CTX; return *this;
  }
};

// ---- d-pad ------------------------------------------------------------------
class LevDPad : public LevControlT<LevDPad> {
 public:
  LevDPad(LevRegistry& r, uint16_t id, const char* label)
      : LevControlT<LevDPad>(r, id, LEV_C_DPAD, LEV_CF_DEADMAN, label) {
    p_.dp.dirs = 4;
  }
  LevDPad(LevRegistry& r, const char* label) : LevDPad(r, LEV_ID_AUTO, label) {}
  uint8_t mask() const { return v_.u8; }
  bool up() const { return v_.u8 & 1; }
  bool down() const { return v_.u8 & 2; }
  bool left() const { return v_.u8 & 4; }
  bool right() const { return v_.u8 & 8; }
  LevDPad& eightWay() { p_.dp.dirs = 8; return *this; }  // diagonals shown as two bits
  LevDPad& onChange(void (*fn)(uint8_t)) { fn_.m = fn; cbKind_ = LEV_CB_PLAIN; return *this; }
  LevDPad& onChange(void (*fn)(uint8_t, void*), void* ctx) {
    fn_.mc = fn; cbCtx_ = ctx; cbKind_ = LEV_CB_CTX; return *this;
  }
};

// ---- joystick ---------------------------------------------------------------
class LevJoystick : public LevControlT<LevJoystick> {
 public:
  LevJoystick(LevRegistry& r, uint16_t id, const char* label, int range)
      : LevControlT<LevJoystick>(r, id, LEV_C_JOYSTICK, LEV_CF_DEADMAN | LEV_CF_SPRING, label) {
    p_.js.range = (int16_t)range;
    p_.js.axes = 2;
  }
  LevJoystick(LevRegistry& r, const char* label, int range)
      : LevJoystick(r, LEV_ID_AUTO, label, range) {}
  int x() const { return v_.xy.x; }
  int y() const { return v_.xy.y; }
  LevJoystick& axes(uint8_t n) { p_.js.axes = n == 1 ? 1 : 2; return *this; }
  LevJoystick& onChange(void (*fn)(int, int)) { fn_.xy = fn; cbKind_ = LEV_CB_PLAIN; return *this; }
  LevJoystick& onChange(void (*fn)(int, int, void*), void* ctx) {
    fn_.xyc = fn; cbCtx_ = ctx; cbKind_ = LEV_CB_CTX; return *this;
  }
};

// ---- read-only displays -----------------------------------------------------
class LevReadout : public LevControlT<LevReadout> {
 public:
  LevReadout(LevRegistry& r, uint16_t id, const char* label, LevValueType vtype, const char* unit = "")
      : LevControlT<LevReadout>(r, id, LEV_C_READOUT, LEV_CF_READ_ONLY, label) {
    p_.ro.vtype = (uint8_t)vtype;
    p_.ro.decimals = 0;
    p_.ro.unit = unit ? unit : "";
    p_.ro.min = 0;  // 0..0 means "auto-range" for gauges (PROTOCOL.md 7.4)
    p_.ro.max = 0;
  }
  LevReadout(LevRegistry& r, const char* label, LevValueType vtype, const char* unit = "")
      : LevReadout(r, LEV_ID_AUTO, label, vtype, unit) {}

  LevReadout& decimals(uint8_t d) { p_.ro.decimals = d; return *this; }
  LevReadout& range(int32_t minV, int32_t maxV) { p_.ro.min = minV; p_.ro.max = maxV; return *this; }

  // Raw integer value (for U8/I16/I32/BOOL), or a float for F32.
  void set(int32_t v) { setRaw(v); }
  // A real number: scaled by 10^decimals for integer types (3.72 with 2
  // decimals is sent as 372), sent as-is for F32.
  void set(float v) {
    if (p_.ro.vtype == LEV_F32) {
      if (v_.f32 != v) { v_.f32 = v; dirty_ = 1; }
      return;
    }
    float scale = 1.0f;
    for (uint8_t i = 0; i < p_.ro.decimals; i++) scale *= 10.0f;
    const float s = v * scale;
    setRaw((int32_t)(s >= 0 ? s + 0.5f : s - 0.5f));
  }
  void set(double v) { set((float)v); }
  // Safe to call from an interrupt: only writes the value and a flag.
  void setFromISR(int32_t v) { setRaw(v); }

 private:
  void setRaw(int32_t v) {
    switch (p_.ro.vtype) {
      case LEV_F32: { const float f = (float)v; if (v_.f32 != f) { v_.f32 = f; dirty_ = 1; } return; }
      case LEV_U8: v = v < 0 ? 0 : (v > 255 ? 255 : v); break;
      case LEV_I16: v = v < -32768 ? -32768 : (v > 32767 ? 32767 : v); break;
      case LEV_BOOL: v = v != 0 ? 1 : 0; break;
      default: break;
    }
    if (v_.i32 != v) { v_.i32 = v; dirty_ = 1; }
  }
};

class LevLed : public LevControlT<LevLed> {
 public:
  LevLed(LevRegistry& r, uint16_t id, const char* label)
      : LevControlT<LevLed>(r, id, LEV_C_LED, LEV_CF_READ_ONLY, label) {}
  LevLed(LevRegistry& r, const char* label) : LevLed(r, LEV_ID_AUTO, label) {}
  uint8_t state() const { return v_.u8; }
  void set(uint8_t s) { if (v_.u8 != s) { v_.u8 = s; dirty_ = 1; } }  // 0 off, 1 on, 2..255 user-defined
  void setFromISR(uint8_t s) { set(s); }
};

#endif  // LEV_CONTROL_H
