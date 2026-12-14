// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: BLE transport for ESP32.
//
//   LevBle ble("Rover");
//   lev.token("1234").use(ble);
//
// Two stacks are supported (FIRMWARE_API.md 7.1). NimBLE-Arduino is chosen if it
// is installed; otherwise the built-in Bluedroid library. Force one with
//   #define LEV_BLE_BACKEND LEV_BLE_NIMBLE   (or LEV_BLE_BLUEDROID)
// before including this file. ESP8266 has no BLE.
//
// NOT YET TESTED ON HARDWARE. The calls follow NimBLE-Arduino 1.4/2.x and
// arduino-esp32 2.x/3.x; see docs/TODO.md.
#ifndef LEV_BLE_H
#define LEV_BLE_H

#if defined(ESP32)

#define LEV_BLE_NIMBLE 1
#define LEV_BLE_BLUEDROID 2

#ifndef LEV_BLE_BACKEND
  #if defined(__has_include)
    #if __has_include(<NimBLEDevice.h>)
      #define LEV_BLE_BACKEND LEV_BLE_NIMBLE
    #endif
  #endif
  #ifndef LEV_BLE_BACKEND
    #define LEV_BLE_BACKEND LEV_BLE_BLUEDROID
  #endif
#endif

#include "LevBleLink.h"

#if LEV_BLE_BACKEND == LEV_BLE_NIMBLE
// ---------------------------------------------------------------------------
#include <NimBLEDevice.h>

class LevBle : public LevBleLink {
 public:
  explicit LevBle(const char* name) : name_(name), cb_(this), tx_(NULL) {}

  bool begin() {
    NimBLEDevice::init(name_);
    NimBLEDevice::setMTU(247);
    NimBLEServer* srv = NimBLEDevice::createServer();
    srv->setCallbacks(&cb_);
    NimBLEService* svc = srv->createService(LEV_BLE_SERVICE_UUID);
    NimBLECharacteristic* rx = svc->createCharacteristic(LEV_BLE_RX_UUID, NIMBLE_PROPERTY::WRITE_NR);
    tx_ = svc->createCharacteristic(LEV_BLE_TX_UUID, NIMBLE_PROPERTY::NOTIFY);
    rx->setCallbacks(&cb_);
    svc->start();
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->addServiceUUID(LEV_BLE_SERVICE_UUID);
    adv->setScanResponse(true);
    return adv->start();
  }
  void disconnect() {
    NimBLEServer* s = NimBLEDevice::getServer();
    if (s) {
      std::vector<uint16_t> ids = s->getPeerDevices();
      for (size_t i = 0; i < ids.size(); i++) s->disconnect(ids[i]);
    }
  }

 protected:
  bool notify(const uint8_t* d, uint16_t n) {
    if (!tx_) return false;
    tx_->setValue(d, n);
    return tx_->notify();
  }

 private:
  // Both the 1.x and the 2.x callback signatures are provided; the base class
  // calls whichever one it declares.
  struct Callbacks : public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks {
    explicit Callbacks(LevBle* o) : o_(o) {}
    void onConnect(NimBLEServer*) { o_->onConnection(true); }
    void onConnect(NimBLEServer*, ble_gap_conn_desc*) { o_->onConnection(true); }
    void onDisconnect(NimBLEServer*) { o_->onConnection(false); NimBLEDevice::startAdvertising(); }
    void onDisconnect(NimBLEServer*, ble_gap_conn_desc*) { o_->onConnection(false); NimBLEDevice::startAdvertising(); }
    void onMTUChange(uint16_t mtu, ble_gap_conn_desc*) { o_->onMtu(mtu); }
    void onWrite(NimBLECharacteristic* c) {
      const std::string v = c->getValue();
      o_->onRx((const uint8_t*)v.data(), (uint16_t)v.size());
    }
    void onWrite(NimBLECharacteristic* c, ble_gap_conn_desc*) { onWrite(c); }
    LevBle* o_;
  };
  const char* name_;
  Callbacks cb_;
  NimBLECharacteristic* tx_;
};

#else
// ---------------------------------------------------------------------------
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

class LevBle : public LevBleLink {
 public:
  explicit LevBle(const char* name) : name_(name), cb_(this), tx_(NULL), srv_(NULL) {}

  bool begin() {
    BLEDevice::init(name_);
    BLEDevice::setMTU(247);
    srv_ = BLEDevice::createServer();
    srv_->setCallbacks(&cb_);
    BLEService* svc = srv_->createService(LEV_BLE_SERVICE_UUID);
    BLECharacteristic* rx = svc->createCharacteristic(LEV_BLE_RX_UUID, BLECharacteristic::PROPERTY_WRITE_NR);
    tx_ = svc->createCharacteristic(LEV_BLE_TX_UUID, BLECharacteristic::PROPERTY_NOTIFY);
    tx_->addDescriptor(new BLE2902());
    rx->setCallbacks(&rxCb_);
    rxCb_.o_ = this;
    svc->start();
    BLEAdvertising* adv = BLEDevice::getAdvertising();
    adv->addServiceUUID(LEV_BLE_SERVICE_UUID);
    adv->setScanResponse(true);
    BLEDevice::startAdvertising();
    return true;
  }
  void disconnect() {
    if (srv_) srv_->disconnect(srv_->getConnId());
  }

 protected:
  bool notify(const uint8_t* d, uint16_t n) {
    if (!tx_) return false;
    tx_->setValue((uint8_t*)d, n);
    tx_->notify();
    return true;
  }

 private:
  struct ServerCb : public BLEServerCallbacks {
    explicit ServerCb(LevBle* o) : o_(o) {}
    void onConnect(BLEServer*) { o_->onConnection(true); }
    void onDisconnect(BLEServer*) { o_->onConnection(false); BLEDevice::startAdvertising(); }
    void onMtuChanged(BLEServer*, esp_ble_gatts_cb_param_t* p) { o_->onMtu(p->mtu.mtu); }
    LevBle* o_;
  };
  struct RxCb : public BLECharacteristicCallbacks {
    RxCb() : o_(NULL) {}
    void onWrite(BLECharacteristic* c) { o_->onRx(c->getData(), (uint16_t)c->getLength()); }
    LevBle* o_;
  };
  const char* name_;
  ServerCb cb_;
  RxCb rxCb_;
  BLECharacteristic* tx_;
  BLEServer* srv_;
};

#endif  // backend
#endif  // ESP32
#endif  // LEV_BLE_H
