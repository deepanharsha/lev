// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: the one include for sketches.
//   #include <LEV.h>
// BLE is opt-in because it pulls in the Bluetooth stack:  #include <LevBle.h>
#ifndef LEV_ALL_H
#define LEV_ALL_H

#include "LevMain.h"
#include "LevTransport.h"
#include "LevWifi.h"   // compiles to nothing off ESP32/ESP8266
#include "LevBind.h"   // pin helpers (Arduino only)

#endif
