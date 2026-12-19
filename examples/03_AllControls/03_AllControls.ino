// lev example 3: one of every control, over USB Serial. Copy the parts you need.
// Every call used here is explained in docs/CONTROLS.md.
#include <LEV.h>

Lev lev;
LevStreamTransport<HardwareSerial> usb(Serial);

LevButton     beep(lev, "Beep");                          // one tap = one event
LevHoldButton horn(lev, "Horn");                          // active only while held
LevToggle     light(lev, "Light");                        // on / off
LevSlider     brightness(lev, "Brightness", 0, 255, 128); // 0..255, starts at 128
LevSlider     steer(lev, "Steer", -90, 90, 0);            // springs back to 0 when released
LevDPad       dpad(lev, "Move");                          // up / down / left / right
LevJoystick   stick(lev, "Stick", 100);                   // x and y from -100 to 100
LevReadout    temp(lev, "Temperature", LEV_I16, "C");     // shown on the phone
LevLed        alarm(lev, "Alarm");                        // a lamp on the phone

void onBeep(bool pressed)   { if (pressed) { /* make a sound */ } }
void onHorn(bool held)      { digitalWrite(4, held ? HIGH : LOW); }
void onLight(bool on)       { digitalWrite(LED_BUILTIN, on ? LOW : HIGH); }
void onBrightness(int v)    { analogWrite(5, v); }
void onSteer(int degrees)   { Serial1.println(90 + degrees); /* move a servo here instead */ }
void onDpad(uint8_t mask)   { digitalWrite(4, (mask & 1) ? HIGH : LOW); /* bit0 up, bit1 down, bit2 left, bit3 right */ }
void onStick(int x, int y)  { analogWrite(5, abs(y)); (void)x; /* drive two motors from x and y */ }

void setup() {
  Serial.begin(115200);
  pinMode(4, OUTPUT);
  pinMode(LED_BUILTIN, OUTPUT);

  beep.onChange(onBeep);
  horn.group("Drive").onChange(onHorn);
  light.onChange(onLight);
  brightness.step(5).onChange(onBrightness);
  steer.spring(0).onChange(onSteer);          // spring-return slider
  dpad.group("Drive").onChange(onDpad);
  stick.onChange(onStick);
  temp.decimals(1).range(0, 100).period(1000);   // pushed every second
  alarm.interrupt();                              // pushed at once when it changes

  lev.deviceName("AllControls").token("1234").use(usb);
  if (!lev.begin()) while (true) delay(1000);     // lev.error() says why
}

void loop() {
  lev.update();
  float celsius = 23.4f;           // read your sensor here
  temp.set(celsius);               // with 1 decimal this is sent as 234
  alarm.set(celsius > 80);
}
