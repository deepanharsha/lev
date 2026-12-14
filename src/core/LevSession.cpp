// SPDX-License-Identifier: LGPL-2.1-or-later
#include "LevSession.h"

#include <string.h>

namespace {

inline void put16(uint8_t*& p, uint16_t v) {
  *p++ = (uint8_t)v;
  *p++ = (uint8_t)(v >> 8);
}
inline void put32(uint8_t*& p, uint32_t v) {
  *p++ = (uint8_t)v;
  *p++ = (uint8_t)(v >> 8);
  *p++ = (uint8_t)(v >> 16);
  *p++ = (uint8_t)(v >> 24);
}
inline void putStr(uint8_t*& p, const char* s, uint8_t maxLen) {
  uint8_t n = 0;
  if (s) while (s[n] && n < maxLen) n++;
  *p++ = n;
  if (n) memcpy(p, s, n);
  p += n;
}
// Wrap-safe "has `span` ms passed since `since`".
inline bool elapsed(uint32_t now, uint32_t since, uint32_t span) {
  return (uint32_t)(now - since) >= span;
}
inline uint8_t firstError(uint8_t cur, uint8_t next) { return cur == LEV_S_OK ? next : cur; }

const uint16_t kUidMax = 16, kFwMax = 16, kNameMax = 32, kTokenMax = 32;

}  // namespace

void levSessionConfigDefaults(LevSessionConfig* c) {
  memset(c, 0, sizeof(*c));
  c->maxFrame = LEV_MAX_FRAME;
  c->chkMode = LEV_CHK_XOR8;
  c->hbIntervalMs = 200;
  c->hbMisses = 3;
  c->pollMinMs = 20;
  c->maxAuthFailures = 3;
  c->lockoutSeconds = 30;
  c->helloTimeoutMs = 5000;
  c->schemaRespTimeoutMs = 5000;
  c->schemaReqMinMs = 1000;
  c->caps = LEV_CAP_POLL | LEV_CAP_SCHEMA_PUSH;
}

void levSharedInit(LevShared* s) {
  s->failures = 0;
  s->locked = false;
  s->lockUntil = 0;
  s->ownerActive = false;
}

// ---------------------------------------------------------------------------
void LevSession::init(const LevSessionConfig* cfg, const LevHooks* hooks, LevShared* shared,
                      uint8_t* rxBuf, uint8_t* txBuf) {
  cfg_ = *cfg;
  hooks_ = *hooks;
  shared_ = shared;
  rxBuf_ = rxBuf;
  txBuf_ = txBuf;
  if (cfg_.maxFrame > LEV_MAX_FRAME) cfg_.maxFrame = LEV_MAX_FRAME;
  if (cfg_.maxFrame < LEV_FRAME_MIN) cfg_.maxFrame = LEV_FRAME_MIN;
  if (cfg_.tokenLen > kTokenMax) cfg_.tokenLen = kTokenMax;
  if (!cfg_.token) cfg_.tokenLen = 0;
  if (cfg_.uidLen > kUidMax) cfg_.uidLen = kUidMax;
  if (!cfg_.uid) cfg_.uidLen = 0;
#ifdef LEV_NO_CRC8
  if (cfg_.chkMode == LEV_CHK_CRC8) cfg_.chkMode = LEV_CHK_XOR8;
#endif
  if (cfg_.chkMode > LEV_CHK_CRC8) cfg_.chkMode = LEV_CHK_XOR8;
  rxCap_ = cfg_.maxFrame;
  txCap_ = LEV_COBS_BUF(LEV_MAX_FRAME);
  dec_.init(rxBuf_, rxCap_);

  state_ = LEV_ST_IDLE;
  pushPending_ = false;
  linkIsUp_ = false;
  linkUpAt_ = 0;
  schemaSentAt_ = 0;
  haveSchemaReq_ = false;
  lastSchemaReqAt_ = 0;
  lastRx_ = 0;
  seq_ = 0;
  chkNow_ = LEV_CHK_XOR8;
  txMax_ = LEV_MAX_FRAME;
  pollMode_ = false;
  haveSchemaReq_ = false;
  pollInterval_ = 0;
  haveAck_ = false;
  ackSeq_ = 0;
  ackStatus_ = 0;
  ackDetailLen_ = 0;
  dropped_ = 0;
  txFail_ = 0;
}

void LevSession::linkUp() {
  linkIsUp_ = true;
  linkUpAt_ = now();
  dec_.init(rxBuf_, rxCap_);
}

void LevSession::linkDown() {
  endSession(false, LEV_BYE_NORMAL);
  linkIsUp_ = false;
  dec_.init(rxBuf_, rxCap_);
}

void LevSession::onByte(uint8_t b) {
  LevRxResult r = dec_.feed(b);
  if (r == LEV_RX_NONE) return;
  if (r == LEV_RX_ERROR) {
    dropped_++;
    return;
  }
  handlePayload(dec_.data(), dec_.length());
}

// ---------------------------------------------------------------------------
// Frame building. The frame is assembled in place in txBuf_.

uint16_t LevSession::bodyCap(bool ts) const {
  const uint16_t overhead = (uint16_t)((ts ? 7 : 3) + (chkNow_ ? 1 : 0));
  return txMax_ > overhead ? (uint16_t)(txMax_ - overhead) : 0;
}

uint16_t LevSession::maxStateBody() const {
  return bodyCap((cfg_.caps & LEV_CAP_TIMESTAMPS) != 0);
}

uint16_t LevSession::beginTx(uint8_t type, bool ackReq, bool ts) {
  LevFrameSpec s;
  s.type = type;
  s.seq = seq_;
  s.chk = chkNow_;
  s.ackReq = ackReq;
  s.more = false;
  s.hasTs = ts;
  s.ts = ts ? now() : 0;
  return levFrameBegin(txBuf_, s);
}

bool LevSession::endTx(uint16_t bodyEnd, bool more) {
  if (more) txBuf_[2] |= LEV_FF_MORE;
  const uint16_t payload = (uint16_t)(bodyEnd - 1 + (chkNow_ ? 1 : 0));
  if (payload > txMax_) return false;  // would exceed the peer's max_frame
  const uint16_t w = levFrameEnd(txBuf_, txCap_, bodyEnd);
  if (!w) return false;
  seq_++;
  if (!hooks_.write(hooks_.ctx, txBuf_, w)) {
    txFail_++;
    return false;
  }
  return true;
}

bool LevSession::sendFrame(uint8_t type, const uint8_t* body, uint16_t n, bool ackReq, bool ts) {
  const uint16_t idx = beginTx(type, ackReq, ts);
  if (n > bodyCap(ts)) return false;
  if (n) memcpy(txBuf_ + idx, body, n);
  return endTx((uint16_t)(idx + n), false);
}

void LevSession::sendAck(uint8_t refSeq, uint8_t status, const uint8_t* detail, uint8_t dlen) {
  uint8_t b[2 + 2];
  b[0] = refSeq;
  b[1] = status;
  if (dlen > 2) dlen = 2;
  for (uint8_t i = 0; i < dlen; i++) b[2 + i] = detail[i];
  sendFrame(LEV_T_ACK, b, (uint16_t)(2 + dlen));
}

void LevSession::finishAck(const LevFrame& f, uint8_t status, const uint8_t* detail, uint8_t dlen) {
  if (!f.ackReq) return;
  if (dlen > 2) dlen = 2;
  haveAck_ = true;
  ackSeq_ = f.seq;
  ackStatus_ = status;
  ackDetailLen_ = dlen;
  for (uint8_t i = 0; i < dlen; i++) ackDetail_[i] = detail[i];
  sendAck(f.seq, status, detail, dlen);
}

void LevSession::sendError(uint8_t code, uint8_t refSeq) {
  const uint8_t b[2] = {code, refSeq};
  sendFrame(LEV_T_ERROR, b, 2);
}

bool LevSession::sendSchema() {
  const uint16_t total = hooks_.schemaSize(hooks_.ctx);
  const uint16_t dataMax = (uint16_t)(bodyCap(false) - 1);  // minus chunk_idx
  uint16_t offset = 0;
  uint8_t chunk = 0;
  do {
    const uint16_t idx = beginTx(LEV_T_SCHEMA, false, false);
    const uint16_t left = (uint16_t)(total - offset);
    const uint16_t n = left < dataMax ? left : dataMax;
    txBuf_[idx] = chunk;
    if (n && hooks_.schemaRead(hooks_.ctx, offset, txBuf_ + idx + 1, n) != n) {
      sendError(LEV_S_INTERNAL, 0);
      return false;
    }
    offset = (uint16_t)(offset + n);
    if (!endTx((uint16_t)(idx + 1 + n), offset < total)) return false;
    chunk++;
  } while (offset < total);
  return true;
}

bool LevSession::sendSnapshot() {
  const bool ts = (cfg_.caps & LEV_CAP_TIMESTAMPS) != 0;
  uint16_t cursor = 0;
  bool more = true;
  bool first = true;
  bool ok = true;
  while (more) {
    const uint16_t idx = beginTx(LEV_T_STATE, false, ts);
    more = false;
    const uint16_t w = hooks_.stateFill(hooks_.ctx, &cursor, txBuf_ + idx, bodyCap(ts), &more);
    if (w == 0 && !first) break;  // the hook finished exactly on a frame boundary
    first = false;
    ok = endTx((uint16_t)(idx + w), more) && ok;
  }
  return ok;
}

bool LevSession::sendState(const uint8_t* entries, uint16_t len) {
  if (!ready()) return false;
  const bool ts = (cfg_.caps & LEV_CAP_TIMESTAMPS) != 0;
  return sendFrame(LEV_T_STATE, entries, len, false, ts);
}

bool LevSession::sendLogPerm(bool granted) {
  if (!ready()) return false;
  const uint8_t b = granted ? 1 : 0;
  return sendFrame(LEV_T_LOG_PERM, &b, 1);
}

bool LevSession::sendCustom(uint8_t type, const uint8_t* body, uint16_t len) {
  if (!ready() || type < 0x80 || type > 0x9F) return false;
  return sendFrame(type, body, len);
}

// ---------------------------------------------------------------------------
// Session control

void LevSession::failsafe() {
  // PROTOCOL.md 10.3: release held controls, then the sketch's own hook.
  if (hooks_.deadmanActive(hooks_.ctx)) hooks_.releaseDeadman(hooks_.ctx);
  if (hooks_.onDisconnect) hooks_.onDisconnect(hooks_.ctx);
}

void LevSession::endSession(bool sendBye, uint8_t reason) {
  if (state_ == LEV_ST_IDLE) return;
  if (sendBye) sendFrame(LEV_T_BYE, &reason, 1);
  failsafe();
  state_ = LEV_ST_IDLE;
  pushPending_ = false;
  shared_->ownerActive = false;
  pollMode_ = false;
  haveSchemaReq_ = false;
  haveAck_ = false;
  chkNow_ = LEV_CHK_XOR8;
  txMax_ = LEV_MAX_FRAME;
  if (sendBye && hooks_.closeLink) hooks_.closeLink(hooks_.ctx);
}

void LevSession::close(uint8_t byeReason) { endSession(true, byeReason); }

bool LevSession::pushSchema() {
  if (state_ != LEV_ST_READY || pushPending_ || !(cfg_.caps & LEV_CAP_SCHEMA_PUSH)) return false;
  // PROTOCOL.md 11.1 and 10.3: held controls are released when the schema
  // changes (and the sketch's disconnect hook runs), before the app answers.
  failsafe();
  pushPending_ = true;
  schemaSentAt_ = now();
  return sendSchema();
}

void LevSession::tick() {
  const uint32_t t = now();
  if (state_ == LEV_ST_IDLE) {
    if (linkIsUp_ && cfg_.helloTimeoutMs && elapsed(t, linkUpAt_, cfg_.helloTimeoutMs)) {
      linkIsUp_ = false;  // PROTOCOL.md 6.5: no HELLO in time, drop the link
      if (hooks_.closeLink) hooks_.closeLink(hooks_.ctx);
    }
    return;
  }
  if ((state_ == LEV_ST_AWAIT_SCHEMA || pushPending_) && cfg_.schemaRespTimeoutMs &&
      elapsed(t, schemaSentAt_, cfg_.schemaRespTimeoutMs)) {
    endSession(true, LEV_BYE_TIMEOUT);
    return;
  }
  // Heartbeat watchdog (PROTOCOL.md 10.2): only while a deadman control is held.
  if (hooks_.deadmanActive(hooks_.ctx) &&
      elapsed(t, lastRx_, (uint32_t)cfg_.hbMisses * cfg_.hbIntervalMs)) {
    hooks_.releaseDeadman(hooks_.ctx);
    sendError(LEV_S_HEARTBEAT_TIMEOUT, 0);
  }
}

// ---------------------------------------------------------------------------
// Receiving

void LevSession::handlePayload(const uint8_t* p, uint16_t n) {
  LevFrame f;
  if (levFrameParse(p, n, &f) != LEV_PARSE_OK) {
    dropped_++;
    return;
  }
  // HELLO always uses XOR-8; everything else must use the negotiated mode
  // (PROTOCOL.md 4.3).
  if (f.type == LEV_T_HELLO ? f.chk != LEV_CHK_XOR8 : f.chk != chkNow_) {
    dropped_++;
    return;
  }
  if (f.type == LEV_T_HELLO) {
    handleHello(f);
    return;
  }
  if (state_ == LEV_ST_IDLE) {
    // PROTOCOL.md 6.4: only HELLO is accepted before authentication. ACK, ERROR
    // and BYE are never answered, so two devices cannot start an error loop.
    if (f.type != LEV_T_ACK && f.type != LEV_T_ERROR && f.type != LEV_T_BYE)
      sendError(LEV_S_NOT_AUTHENTICATED, f.seq);
    return;
  }

  lastRx_ = now();

  // A retransmitted ACK_REQ frame is acknowledged again, never executed twice.
  if (f.ackReq && haveAck_ && f.seq == ackSeq_) {
    sendAck(f.seq, ackStatus_, ackDetail_, ackDetailLen_);
    return;
  }

  switch (f.type) {
    case LEV_T_HEARTBEAT:
      sendFrame(LEV_T_HEARTBEAT, 0, 0);
      return;
    case LEV_T_TIME_REQ:
      if (f.bodyLen >= 4) {
        uint8_t b[8];
        uint8_t* q = b;
        memcpy(q, f.body, 4);
        q += 4;
        put32(q, now());
        sendFrame(LEV_T_TIME_RESP, b, 8);
      }
      return;
    case LEV_T_BYE:
      endSession(false, LEV_BYE_NORMAL);
      return;
    case LEV_T_SCHEMA_RESP:
      handleSchemaResp(f);
      return;
    case LEV_T_SCHEMA_REQ: {
      // A schema is the largest thing we send: do not let a client make us
      // stream it in a loop. Repeats inside the limit are dropped silently.
      const uint32_t t = now();
      if (haveSchemaReq_ && cfg_.schemaReqMinMs && !elapsed(t, lastSchemaReqAt_, cfg_.schemaReqMinMs)) return;
      haveSchemaReq_ = true;
      lastSchemaReqAt_ = t;
      if (state_ == LEV_ST_READY && !pushPending_) {
        pushPending_ = true;  // the app will answer the resent schema
        schemaSentAt_ = t;
      }
      sendSchema();
      return;
    }
    case LEV_T_ACK:
    case LEV_T_ERROR:
      return;  // nothing to do: the MCU originates no ACK_REQ frames yet
    default:
      break;
  }

  // Everything below needs a completed handshake (initial SCHEMA_RESP).
  if (state_ == LEV_ST_AWAIT_SCHEMA) {
    switch (f.type) {
      case LEV_T_EVENT: case LEV_T_POLL: case LEV_T_SET_MODE: case LEV_T_LOG_REQ:
        finishAck(f, LEV_S_NOT_AUTHENTICATED);
        return;
      default:
        break;
    }
  }

  switch (f.type) {
    case LEV_T_EVENT:
      handleEvent(f);
      break;
    case LEV_T_POLL:
      sendSnapshot();
      break;
    case LEV_T_SET_MODE:
      handleSetMode(f);
      break;
    case LEV_T_LOG_REQ: {
      const bool granted = (cfg_.caps & LEV_CAP_LOGGING) && hooks_.logPermission &&
                           hooks_.logPermission(hooks_.ctx);
      finishAck(f, LEV_S_OK);
      const uint8_t b = granted ? 1 : 0;
      sendFrame(LEV_T_LOG_PERM, &b, 1);
      break;
    }
    default:
      if (f.type >= 0x80 && f.type <= 0x9F) {  // custom frames (PROTOCOL.md 17)
        const uint8_t s = hooks_.customFrame
                              ? hooks_.customFrame(hooks_.ctx, f.type, f.body, f.bodyLen)
                              : (uint8_t)LEV_S_UNSUPPORTED;
        finishAck(f, s);
      }
      // Unknown types in the reserved ranges are ignored (PROTOCOL.md 5).
      break;
  }
}

void LevSession::welcomeFail(uint8_t status, uint16_t retryAfterS) {
  uint8_t b[5];
  uint8_t* q = b;
  *q++ = status;
  *q++ = LEV_PROTO_MAJOR;
  *q++ = LEV_PROTO_MINOR;
  put16(q, retryAfterS);
  sendFrame(LEV_T_WELCOME, b, (uint16_t)(q - b));
  if (hooks_.closeLink) hooks_.closeLink(hooks_.ctx);
}

void LevSession::handleHello(const LevFrame& f) {
  const uint8_t* b = f.body;
  const uint16_t n = f.bodyLen;
  if (n < 9 || b[0] != 'L' || b[1] != 'E' || b[2] != 'V') {
    dropped_++;  // not a HELLO we can interpret: ignore it like line noise
    return;
  }
  const uint8_t major = b[3];
  const uint16_t peerMax = (uint16_t)(b[5] | (b[6] << 8));
  const uint8_t tokLen = b[8];  // b[7] (the app's checksum preference) is advisory only
  if (tokLen > kTokenMax || n < 9u + tokLen || peerMax < LEV_FRAME_MIN ||
      peerMax > LEV_FRAME_ABSOLUTE_MAX) {
    dropped_++;
    return;
  }
  const uint8_t* tok = b + 9;
  const uint32_t t = now();

  endSession(false, LEV_BYE_NORMAL);  // a new HELLO always resets this transport's session
  seq_ = 0;
  chkNow_ = LEV_CHK_XOR8;
  txMax_ = peerMax < LEV_MAX_FRAME ? peerMax : LEV_MAX_FRAME;

  if (major != LEV_PROTO_MAJOR) {
    welcomeFail(LEV_W_VERSION_UNSUPPORTED, 0);
    return;
  }
  if (shared_->ownerActive) {  // another transport owns the session
    welcomeFail(LEV_W_BUSY, 0);
    return;
  }
  if (shared_->locked && (int32_t)(t - shared_->lockUntil) >= 0) {
    shared_->locked = false;  // lockout expired
    shared_->failures = 0;
  }
  if (shared_->locked) {
    uint32_t left = (uint32_t)(shared_->lockUntil - t);
    uint32_t secs = (left + 999) / 1000;
    welcomeFail(LEV_W_LOCKED_OUT, secs > 0xFFFF ? 0xFFFF : (uint16_t)secs);
    return;
  }
  // Constant-time token comparison; open mode (no token configured) accepts anyone.
  if (cfg_.tokenLen != 0) {
    uint8_t diff = (uint8_t)(tokLen ^ cfg_.tokenLen);
    for (uint8_t i = 0; i < kTokenMax; i++) {
      const uint8_t a = i < tokLen ? tok[i] : 0;
      const uint8_t c = i < cfg_.tokenLen ? cfg_.token[i] : 0;
      diff |= (uint8_t)(a ^ c);
    }
    if (diff != 0) {
      if (cfg_.maxAuthFailures && ++shared_->failures >= cfg_.maxAuthFailures) {
        shared_->locked = true;
        shared_->lockUntil = t + (uint32_t)cfg_.lockoutSeconds * 1000u;
      }
      welcomeFail(LEV_W_BAD_TOKEN, 0);
      return;
    }
  }
  shared_->failures = 0;
  shared_->ownerActive = true;

  // WELCOME (OK), still with XOR-8; the negotiated mode applies from the next frame.
  const uint16_t idx = beginTx(LEV_T_WELCOME, false, false);
  uint8_t* q = txBuf_ + idx;
  *q++ = LEV_W_OK;
  *q++ = LEV_PROTO_MAJOR;
  *q++ = LEV_PROTO_MINOR;
  put16(q, cfg_.maxFrame);
  *q++ = cfg_.chkMode;
  put16(q, cfg_.hbIntervalMs);
  *q++ = cfg_.hbMisses;
  put16(q, cfg_.caps);
  put32(q, t);
  *q++ = cfg_.uidLen;
  if (cfg_.uidLen && cfg_.uid) memcpy(q, cfg_.uid, cfg_.uidLen);
  else if (cfg_.uidLen) memset(q, 0, cfg_.uidLen);
  q += cfg_.uidLen;
  putStr(q, cfg_.fwVersion, kFwMax);
  putStr(q, cfg_.deviceName, kNameMax);
  put16(q, hooks_.schemaRev(hooks_.ctx));
  endTx((uint16_t)(q - txBuf_), false);

  chkNow_ = cfg_.chkMode;
  state_ = LEV_ST_AWAIT_SCHEMA;
  pushPending_ = false;
  pollMode_ = false;
  haveSchemaReq_ = false;
  haveAck_ = false;
  lastRx_ = t;
  schemaSentAt_ = t;
  sendSchema();
}

void LevSession::handleSchemaResp(const LevFrame& f) {
  if (f.bodyLen < 3 || (state_ != LEV_ST_AWAIT_SCHEMA && !pushPending_)) {
    finishAck(f, LEV_S_BAD_FRAME);
    return;
  }
  const uint16_t rev = (uint16_t)(f.body[0] | (f.body[1] << 8));
  const bool accept = f.body[2] != 0;
  if (!accept) {
    finishAck(f, LEV_S_OK);
    endSession(true, LEV_BYE_SCHEMA_REJECTED);  // PROTOCOL.md 11.4
    return;
  }
  if (rev != hooks_.schemaRev(hooks_.ctx)) {
    finishAck(f, LEV_S_BAD_FRAME);  // answer to a schema that is no longer current
    return;
  }
  finishAck(f, LEV_S_OK);
  const bool initial = (state_ == LEV_ST_AWAIT_SCHEMA);
  state_ = LEV_ST_READY;
  pushPending_ = false;
  if (initial && hooks_.onConnect) hooks_.onConnect(hooks_.ctx);
  sendSnapshot();
}

void LevSession::handleEvent(const LevFrame& f) {
  const uint8_t* p = f.body;
  uint16_t n = f.bodyLen;
  uint8_t status = LEV_S_OK;
  while (n) {
    uint16_t id;
    const uint8_t used = levGetVarint(p, n, &id);
    if (!used) {
      status = firstError(status, LEV_S_BAD_FRAME);
      break;
    }
    p += used;
    n = (uint16_t)(n - used);
    const int16_t vl = hooks_.controlValueLen(hooks_.ctx, id);
    if (vl < 0) {  // size unknown, so the rest of the frame cannot be parsed
      status = firstError(status, LEV_S_UNKNOWN_CONTROL);
      break;
    }
    uint16_t len = (uint16_t)vl;
    if (vl == LEV_VLEN_VARIABLE) {
      if (n < 1) {
        status = firstError(status, LEV_S_BAD_FRAME);
        break;
      }
      len = p[0];
      p++;
      n--;
    }
    if (n < len) {
      status = firstError(status, LEV_S_BAD_FRAME);
      break;
    }
    const uint8_t s = hooks_.applyEvent(hooks_.ctx, id, p, (uint8_t)len);
    if (s != LEV_S_OK) status = firstError(status, s);
    p += len;
    n = (uint16_t)(n - len);
  }
  finishAck(f, status);
}

void LevSession::handleSetMode(const LevFrame& f) {
  if (f.bodyLen < 3) {
    finishAck(f, LEV_S_BAD_FRAME);
    return;
  }
  const uint8_t mode = f.body[0];
  uint16_t interval = (uint16_t)(f.body[1] | (f.body[2] << 8));
  if (mode == LEV_MODE_BROADCAST) {
    pollMode_ = false;
  haveSchemaReq_ = false;
    finishAck(f, LEV_S_OK);
  } else if (mode == LEV_MODE_POLL && (cfg_.caps & LEV_CAP_POLL)) {
    uint8_t status = LEV_S_OK;
    uint8_t detail[2];
    uint8_t dlen = 0;
    if (interval < cfg_.pollMinMs) {  // clamp, and tell the app what was applied
      interval = cfg_.pollMinMs;
      status = LEV_S_LIMIT;
      detail[0] = (uint8_t)interval;
      detail[1] = (uint8_t)(interval >> 8);
      dlen = 2;
    }
    pollMode_ = true;
    pollInterval_ = interval;
    finishAck(f, status, detail, dlen);
  } else {
    finishAck(f, LEV_S_UNSUPPORTED);
  }
}
