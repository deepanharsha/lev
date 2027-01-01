// SPDX-License-Identifier: LGPL-2.1-or-later
#include "LevMain.h"

#include <string.h>

#ifdef ARDUINO
#include <Arduino.h>
static uint32_t arduinoMillis() { return (uint32_t)millis(); }
#endif

Lev::Lev()
    : name_("lev"), fw_("0"), tokenLen_(0), uidLen_(0), allowLogging_(false), hbMs_(200),
      hbMisses_(3), onConnect_(NULL), onDisconnect_(NULL), clock_(NULL), nSlots_(0), started_(false) {
#ifdef ARDUINO
  clock_ = arduinoMillis;
#endif
  memset(token_, 0, sizeof(token_));
  memset(uid_, 0, sizeof(uid_));
  levSharedInit(&shared_);
}

Lev& Lev::token(const char* t) {
  size_t n = t ? strlen(t) : 0;
  if (n > sizeof(token_)) n = sizeof(token_);
  if (n) memcpy(token_, t, n);
  tokenLen_ = (uint8_t)n;
  return *this;
}

Lev& Lev::uid(const uint8_t* id, uint8_t len) {
  if (len > sizeof(uid_)) len = sizeof(uid_);
  if (id && len) memcpy(uid_, id, len);
  else len = 0;
  uidLen_ = len;
  return *this;
}

Lev& Lev::heartbeat(uint16_t intervalMs, uint8_t misses) {
  hbMs_ = intervalMs;
  hbMisses_ = misses;
  return *this;
}

Lev& Lev::use(LevTransport& t) {
  if (nSlots_ < LEV_MAX_TRANSPORTS && !started_) slots_[nSlots_++].t = &t;
  return *this;
}

uint32_t Lev::hMillis(void* c) {
  Lev* l = ((Slot*)c)->lev;
  return l->clock_ ? l->clock_() : 0;
}
bool Lev::hWrite(void* c, const uint8_t* w, uint16_t n) { return ((Slot*)c)->t->write(w, n); }
uint16_t Lev::hRev(void* c) { return ((Slot*)c)->lev->schemaRev(); }
uint16_t Lev::hSize(void* c) { return ((Slot*)c)->lev->schemaSize(); }
uint16_t Lev::hRead(void* c, uint16_t o, uint8_t* b, uint16_t m) { return ((Slot*)c)->lev->schemaRead(o, b, m); }
int16_t Lev::hVLen(void* c, uint16_t id) { return ((Slot*)c)->lev->valueLen(id); }
uint8_t Lev::hApply(void* c, uint16_t id, const uint8_t* v, uint8_t n) { return ((Slot*)c)->lev->apply(id, v, n); }
uint16_t Lev::hFill(void* c, uint16_t* cur, uint8_t* b, uint16_t cap, bool* more) {
  return ((Slot*)c)->lev->fill(cur, b, cap, more);
}
bool Lev::hDead(void* c) { return ((Slot*)c)->lev->deadmanActive(); }
void Lev::hRel(void* c) { ((Slot*)c)->lev->releaseDeadman(); }
bool Lev::hLog(void* c) { return ((Slot*)c)->lev->allowLogging_; }
void Lev::hConnect(void* c) { Lev* l = ((Slot*)c)->lev; if (l->onConnect_) l->onConnect_(); }
void Lev::hDisconnect(void* c) { Lev* l = ((Slot*)c)->lev; if (l->onDisconnect_) l->onDisconnect_(); }
void Lev::hClose(void* c) { ((Slot*)c)->t->disconnect(); }

bool Lev::begin() {
  if (started_) return true;
  if (!clock_) { setError("no clock: call clock(fn) (automatic on Arduino)"); return false; }
  if (!LevRegistry::begin()) return false;
  if (nSlots_ == 0) { setError("no transport: call use(...) before begin()"); return false; }
  levSharedInit(&shared_);
  for (uint8_t i = 0; i < nSlots_; i++) {
    if (slots_[i].t->isOpenLink() && !tokenLen_) {
      setError("open Wi-Fi access point needs a token: call token(\"...\")");
      return false;
    }
  }
  for (uint8_t i = 0; i < nSlots_; i++) {
    Slot& s = slots_[i];
    s.lev = this;
    s.up = false;
    levSessionConfigDefaults(&s.cfg);
    s.cfg.maxFrame = LEV_MAX_FRAME;
    s.cfg.hbIntervalMs = hbMs_;
    s.cfg.hbMisses = hbMisses_;
    s.cfg.caps = LEV_CAP_LOGGING | LEV_CAP_POLL | LEV_CAP_SCHEMA_PUSH;
    s.cfg.token = tokenLen_ ? token_ : NULL;
    s.cfg.tokenLen = tokenLen_;
    s.cfg.uid = uidLen_ ? uid_ : NULL;
    s.cfg.uidLen = uidLen_;
    s.cfg.fwVersion = fw_;
    s.cfg.deviceName = name_;
    if (s.t->isWire()) s.cfg.helloTimeoutMs = 0;
    memset(&s.hooks, 0, sizeof(s.hooks));
    s.hooks.ctx = &s;
    s.hooks.millis = hMillis;
    s.hooks.write = hWrite;
    s.hooks.schemaRev = hRev;
    s.hooks.schemaSize = hSize;
    s.hooks.schemaRead = hRead;
    s.hooks.controlValueLen = hVLen;
    s.hooks.applyEvent = hApply;
    s.hooks.stateFill = hFill;
    s.hooks.deadmanActive = hDead;
    s.hooks.releaseDeadman = hRel;
    s.hooks.logPermission = hLog;
    s.hooks.onConnect = hConnect;
    s.hooks.onDisconnect = hDisconnect;
    s.hooks.closeLink = hClose;
    s.s.init(&s.cfg, &s.hooks, &shared_, s.rx, s.tx);
  }
  bool ok = true;
  for (uint8_t i = 0; i < nSlots_; i++) ok = slots_[i].t->begin() && ok;
  started_ = true;
  return ok;
}

void Lev::update() {
  if (!started_) return;
  for (uint8_t i = 0; i < nSlots_; i++) {
    Slot& s = slots_[i];
    const bool c = s.t->connected();
    if (c && !s.up) { s.up = true; s.s.linkUp(); }
    else if (!c && s.up) { s.up = false; s.s.linkDown(); }
    if (!s.up) continue;
    int b, budget = 256;  // bound the work done per call so loop() stays responsive
    while (budget-- > 0 && (b = s.t->read()) >= 0) s.s.onByte((uint8_t)b);
    s.s.tick();
    LevRegistry::flush(s.s, hMillis(&s));
  }
}

bool Lev::schemaChanged() {
  if (!started_) return false;
  if (!LevRegistry::begin()) return false;
  bool any = false;
  for (uint8_t i = 0; i < nSlots_; i++)
    if (slots_[i].up && slots_[i].s.pushSchema()) any = true;
  return any;
}

bool Lev::connected() const {
  for (uint8_t i = 0; i < nSlots_; i++)
    if (slots_[i].up && slots_[i].s.ready()) return true;
  return false;
}
