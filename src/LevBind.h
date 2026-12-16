// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: one-line hardware bindings for beginners.
//
//   levBindPin(led, LED_BUILTIN, true);   // toggle/hold button drives a pin
//   levBindPwm(speed, 5);                 // slider drives PWM (0..255 expected)
//
// For anything else (servos, motor drivers) use the control's onChange callback.
#ifndef LEV_BIND_H
#define LEV_BIND_H

#ifdef ARDUINO

#include <Arduino.h>
#include <stdint.h>

#include "core/LevControl.h"

namespace levdetail {
// pin in bits 0..7, bit 8 = active low
inline void* packPin(uint8_t pin, bool activeLow) { return (void*)(uintptr_t)(pin | (activeLow ? 0x100u : 0u)); }
inline void writePin(bool on, void* ctx) {
  const uintptr_t v = (uintptr_t)ctx;
  const bool low = (v & 0x100u) != 0;
  digitalWrite((uint8_t)(v & 0xFFu), (on != low) ? HIGH : LOW);
}
inline void pinCb(bool on, void* ctx) { writePin(on, ctx); }
inline void pwmCb(int value, void* ctx) { analogWrite((uint8_t)((uintptr_t)ctx & 0xFFu), value); }
}  // namespace levdetail

// The pin follows the control: ON while the toggle is on / the button is held.
// `activeLow` is for boards whose LED lights when the pin is LOW (ESP8266 built-in LED).
inline void levBindPin(LevToggle& c, uint8_t pin, bool activeLow = false) {
  pinMode(pin, OUTPUT);
  levdetail::writePin(false, levdetail::packPin(pin, activeLow));
  c.onChange(levdetail::pinCb, levdetail::packPin(pin, activeLow));
}
inline void levBindPin(LevHoldButton& c, uint8_t pin, bool activeLow = false) {
  pinMode(pin, OUTPUT);
  levdetail::writePin(false, levdetail::packPin(pin, activeLow));
  c.onChange(levdetail::pinCb, levdetail::packPin(pin, activeLow));
}

// analogWrite() exists on ESP8266 and on arduino-esp32 3.x. On arduino-esp32 2.x
// write your own callback with ledcSetup()/ledcWrite().
#if defined(ESP8266) || (defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3) || defined(LEV_HAVE_ANALOGWRITE)
inline void levBindPwm(LevSlider& c, uint8_t pin) {
  pinMode(pin, OUTPUT);
  analogWrite(pin, c.value());
  c.onChange(levdetail::pwmCb, (void*)(uintptr_t)pin);
}
#endif

#endif  // ARDUINO
#endif  // LEV_BIND_H
