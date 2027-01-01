#include "../../src/LevMain.h"
#include "../../src/LevWifi.h"
Lev lev;
LevWifiAP wifi("Rover", "password123");
LevButton b(lev, "B");
int main() { lev.token("1234").use(wifi); return lev.begin() ? 0 : 1; }
