// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: Wi-Fi transport. The board hosts its own access
// point and listens for one TCP client on port 7600 (PROTOCOL.md 3.2).
//
//   LevWifiAP wifi("Rover", "password123");   // passphrase: 8..63 characters, or "" for open
//   lev.token("1234").use(wifi);              // an open AP requires a token
//
// Works on ESP32 and ESP8266 (Arduino cores). Not compiled on other targets.
#ifndef LEV_WIFI_H
#define LEV_WIFI_H

#if defined(ESP32) || defined(ESP8266)

#if defined(ESP32)
#include <WiFi.h>
#else
#include <ESP8266WiFi.h>
#endif

#include <string.h>

#include "LevTransport.h"

#ifndef LEV_TCP_PORT
#define LEV_TCP_PORT 7600
#endif

class LevWifiAP : public LevTransport {
 public:
  LevWifiAP(const char* ssid, const char* passphrase = "", uint16_t port = LEV_TCP_PORT)
      : ssid_(ssid), pass_(passphrase ? passphrase : ""), server_(port) {}

  bool begin() {
    const size_t pl = strlen(pass_);
    if (pl != 0 && (pl < 8 || pl > 63)) return false;  // WPA2 limits
    WiFi.mode(WIFI_AP);
    if (!WiFi.softAP(ssid_, pl ? pass_ : NULL)) return false;
    server_.begin();
    return true;
  }

  bool connected() {
    if (client_ && client_.connected()) {
      // One client at a time: turn away anyone else who connects meanwhile.
      WiFiClient extra = server_.available();
      if (extra) extra.stop();
      return true;
    }
    client_.stop();
    WiFiClient c = server_.available();
    if (c) {
      client_ = c;
      client_.setNoDelay(true);  // small frames, low latency
      return true;
    }
    return false;
  }

  int read() { return client_.available() > 0 ? client_.read() : -1; }

  bool write(const uint8_t* d, uint16_t n) { return client_.write(d, n) == n; }

  void disconnect() { client_.stop(); }

  bool isOpenLink() const { return pass_[0] == 0; }

 private:
  const char* ssid_;
  const char* pass_;
  WiFiServer server_;
  WiFiClient client_;
};

#endif  // ESP32 || ESP8266
#endif  // LEV_WIFI_H
