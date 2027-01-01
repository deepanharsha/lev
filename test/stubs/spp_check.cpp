#include "../../src/LevMain.h"
#include "../../src/LevSpp.h"
Lev lev;
LevSpp spp("Rover");
LevButton b(lev, "B");
int main() { lev.token("1234").use(spp); return lev.begin() ? 0 : 1; }
