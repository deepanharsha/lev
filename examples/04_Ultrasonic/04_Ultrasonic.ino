// lev example 4: an HC-SR04 ultrasonic distance sensor, shown live on the phone or PC.
//
// Wiring (ESP32 dev board):
//   HC-SR04 VCC  -> 5V (VIN)
//   HC-SR04 GND  -> GND
//   HC-SR04 TRIG -> GPIO5  (labelled D5)
//   HC-SR04 ECHO -> GPIO18 (labelled D18) THROUGH A VOLTAGE DIVIDER: the sensor's ECHO
//                   is 5 V but the ESP32 pins are 3.3 V only. For example 1 kOhm in
//                   series from ECHO to the pin, and 2 kOhm from the pin to GND.
//
// Talks over USB Serial, so do not print debug text on Serial. Try it without a phone:
//   python3 tools/lev_client.py --serial COM5 --pin 1234      (then: list, state, set 3 60 to move the "Near below" slider)
#include <LEV.h>

static const int TRIG_PIN = 5;
static const int ECHO_PIN = 18;

Lev lev;
LevStreamTransport<HardwareSerial> usb(Serial);

LevReadout distance(lev, "Distance", LEV_I16, "cm");   // sent as tenths of a cm (1 decimal)
LevLed     nearLed(lev, "Near");                        // lights when closer than the slider value
LevSlider  nearBelow(lev, "Near below", 5, 200, 30);    // centimetres
LevToggle  paused(lev, "Pause");                        // stop measuring

// Returns the distance in cm, or a negative number if nothing was heard back.
static float readCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  const unsigned long us = pulseIn(ECHO_PIN, HIGH, 30000UL);  // gives up after 30 ms (about 5 m)
  if (us == 0) return -1.0f;
  return (float)us * 0.0343f / 2.0f;                          // speed of sound, there and back
}

void setup() {
  Serial.begin(115200);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  distance.decimals(1).range(0, 400).minInterval(100);  // at most 10 updates per second
  nearLed.interrupt();                                  // lamp changes are sent at once
  nearBelow.step(5);

  lev.deviceName("Ultrasonic").token("1234").use(usb);
  if (!lev.begin()) {
    // lev.error() says what is wrong
    while (true) delay(1000);
  }
}

void loop() {
  lev.update();

  static unsigned long last = 0;
  const unsigned long now = millis();
  if (paused.isOn() || now - last < 100) return;  // measure 10 times a second
  last = now;

  const float cm = readCm();
  if (cm < 0) return;                             // nothing heard: keep the last value
  distance.set(cm);
  nearLed.set(cm < (float)nearBelow.value());
}
