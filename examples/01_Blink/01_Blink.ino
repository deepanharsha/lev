// lev example 1: switch the built-in LED from your phone over USB Serial.
// Open the lev app, choose USB, and use the PIN below.
#include <LEV.h>

Lev lev;
LevStreamTransport<HardwareSerial> usb(Serial);

LevToggle led(lev, "LED");

void setup() {
  Serial.begin(115200);               // do not print debug text on this port
  levBindPin(led, LED_BUILTIN, true); // true: the LED on most ESP boards lights when the pin is LOW

  lev.deviceName("Blink").token("1234").use(usb);
  if (!lev.begin()) {
    // lev.error() says what is wrong (duplicate id, no transport, ...)
    while (true) delay(1000);
  }
}

void loop() {
  lev.update();
}
