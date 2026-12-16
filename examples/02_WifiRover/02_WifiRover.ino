// lev example 2: a Wi-Fi rover with a held "Forward" button, a speed slider and
// a battery readout. The board creates the Wi-Fi network "Rover"; join it with
// your phone, then open the lev app.
#include <LEV.h>

Lev lev;
LevWifiAP wifi("Rover", "rover-1234");   // passphrase: 8 to 63 characters

LevHoldButton forward(lev, "Forward");
LevSlider     speed(lev, "Speed", 0, 255, 128);
LevReadout    battery(lev, "Battery", LEV_I16, "V");

const int MOTOR_PIN = 5;

void onForward(bool held) {
  analogWrite(MOTOR_PIN, held ? speed.value() : 0);   // stops by itself if the phone goes away
}

void setup() {
  pinMode(MOTOR_PIN, OUTPUT);
  forward.group("Drive").onChange(onForward);
  speed.group("Drive").step(5);
  battery.group("Telemetry").decimals(2).range(300, 420).period(1000);

  lev.deviceName("Rover").token("1234").use(wifi);
  if (!lev.begin()) while (true) delay(1000);
}

void loop() {
  lev.update();
  battery.set(analogRead(A0) * 0.004f);   // volts; adjust for your divider
}
