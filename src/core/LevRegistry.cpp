// SPDX-License-Identifier: LGPL-2.1-or-later
#include "LevRegistry.h"

#include <string.h>

#include "LevCodec.h"
#include "LevSession.h"

// ---------------------------------------------------------------------------
// LevControl (base)

LevControl::LevControl(LevRegistry& reg, uint16_t id, uint8_t type, uint8_t flags, const char* label)
    : next_(NULL),
      reg_(&reg),
      label_(label ? label : ""),
      id_(id),
      type_(type),
      flags_(flags),
      group_(0),
      period_(0),
      minInterval_(0),
      lastSent_(0),
      dirty_(0),
      inFrame_(0),
      cbKind_(LEV_CB_NONE),
      cbCtx_(NULL) {
  memset(&fn_, 0, sizeof(fn_));
  memset(&v_, 0, sizeof(v_));
  memset(&p_, 0, sizeof(p_));
  reg.add(this);
}

void LevControl::setGroup(const char* name) { group_ = reg_->group(name); }

// ---------------------------------------------------------------------------
// Schema serialiser: writes only the bytes inside [skip, skip+max) but always
// counts the whole blob and hashes it (so size and revision cost one pass).

struct LevRegistry::Emit {
  uint16_t skip;
  uint8_t* out;
  uint16_t max;
  uint16_t outPos;
  uint32_t n;
  uint32_t h;

  Emit(uint16_t skip_, uint8_t* out_, uint16_t max_)
      : skip(skip_), out(out_), max(max_), outPos(0), n(0), h(2166136261u) {}

  void put(uint8_t b) {
    h = (h ^ b) * 16777619u;
    if (n >= skip && outPos < max) out[outPos++] = b;
    n++;
  }
  void put16(uint16_t v) { put((uint8_t)v); put((uint8_t)(v >> 8)); }
  void put32(uint32_t v) { put16((uint16_t)v); put16((uint16_t)(v >> 16)); }
  void varint(uint16_t v) {
    uint8_t tmp[2];
    const uint8_t len = (uint8_t)(levPutVarint(tmp, v) - tmp);
    for (uint8_t i = 0; i < len; i++) put(tmp[i]);
  }
  void lstr(const char* s) {
    size_t len = strlen(s);
    if (len > 255) len = 255;
    put((uint8_t)len);
    for (size_t i = 0; i < len; i++) put((uint8_t)s[i]);
  }
};

LevRegistry::LevRegistry()
    : head_(NULL),
      tail_(NULL),
      nGroups_(0),
      groupOverflow_(false),
      rev_(0),
      forcedRev_(false),
      size_(0),
      error_(NULL),
      errorId_(0),
      batchWindow_(0),
      anyDirty_(false),
      firstDirtyAt_(0),
      now_(0) {
  for (uint8_t i = 0; i < LEV_MAX_GROUPS; i++) groups_[i] = NULL;
}

void LevRegistry::add(LevControl* c) {
  c->next_ = NULL;
  if (tail_) tail_->next_ = c; else head_ = c;
  tail_ = c;
}

void LevRegistry::remove(LevControl* c) {
  LevControl* prev = NULL;
  for (LevControl* p = head_; p; prev = p, p = p->next_) {
    if (p != c) continue;
    if (prev) prev->next_ = p->next_; else head_ = p->next_;
    if (tail_ == p) tail_ = prev;
    p->next_ = NULL;
    return;
  }
}

uint8_t LevRegistry::group(const char* name) {
  if (!name) return 0;
  for (uint8_t i = 0; i < nGroups_; i++)
    if (strcmp(groups_[i], name) == 0) return (uint8_t)(i + 1);
  if (nGroups_ >= LEV_MAX_GROUPS) { groupOverflow_ = true; return 0; }
  groups_[nGroups_++] = name;
  return nGroups_;
}

LevControl* LevRegistry::find(uint16_t id) const {
  for (LevControl* c = head_; c; c = c->next_)
    if (c->id_ == id) return c;
  return NULL;
}

uint16_t LevRegistry::count() const {
  uint16_t n = 0;
  for (LevControl* c = head_; c; c = c->next_) n++;
  return n;
}

// ---------------------------------------------------------------------------
// Sizes

uint8_t LevRegistry::valueLenOf(const LevControl* c) {
  switch (c->type_) {
    case LEV_C_SLIDER: return 2;
    case LEV_C_JOYSTICK: return 4;
    case LEV_C_READOUT:
      switch (c->p_.ro.vtype) {
        case LEV_I16: return 2;
        case LEV_I32: case LEV_F32: return 4;
        default: return 1;
      }
    default: return 1;  // button, hold button, toggle, d-pad, led
  }
}

uint8_t LevRegistry::paramLenOf(const LevControl* c) {
  switch (c->type_) {
    case LEV_C_SLIDER: return 13;
    case LEV_C_DPAD: return 5;
    case LEV_C_JOYSTICK: return 7;
    case LEV_C_READOUT: {
      size_t u = strlen(c->p_.ro.unit);
      if (u > 255) u = 255;
      return (uint8_t)(1 + 1 + 1 + u + 8 + 4);
    }
    default: return 4;
  }
}

int16_t LevRegistry::valueLen(uint16_t id) const {
  const LevControl* c = find(id);
  return c ? (int16_t)valueLenOf(c) : (int16_t)-1;
}

// ---------------------------------------------------------------------------
// Schema

void LevRegistry::serialize(Emit& e, uint16_t rev) const {
  e.put(1);  // schema format
  e.put16(rev);
  e.put(nGroups_);
  for (uint8_t i = 0; i < nGroups_; i++) e.lstr(groups_[i]);
  e.varint(count());
  for (const LevControl* c = head_; c; c = c->next_) {
    e.varint(c->id_);
    e.put(c->type_);
    e.put((uint8_t)(c->flags_ & 0x7F));
    e.put(c->group_);
    e.lstr(c->label_);
    e.put(valueLenOf(c));
    e.put(paramLenOf(c));
    switch (c->type_) {
      case LEV_C_SLIDER:
        e.put16((uint16_t)c->p_.sl.min);
        e.put16((uint16_t)c->p_.sl.max);
        e.put16(c->p_.sl.step);
        e.put(c->p_.sl.decimals);
        e.put16((uint16_t)c->p_.sl.rest);
        break;
      case LEV_C_DPAD:
        e.put(c->p_.dp.dirs);
        break;
      case LEV_C_JOYSTICK:
        e.put16((uint16_t)c->p_.js.range);
        e.put(c->p_.js.axes);
        break;
      case LEV_C_READOUT:
        e.put(c->p_.ro.vtype);
        e.put(c->p_.ro.decimals);
        e.lstr(c->p_.ro.unit);
        e.put32((uint32_t)c->p_.ro.min);
        e.put32((uint32_t)c->p_.ro.max);
        break;
      default:
        break;
    }
    e.put16(c->period_);
    e.put16(c->minInterval_);
  }
}

void LevRegistry::computeRev() {
  Emit e(0, NULL, 0);
  serialize(e, 0);
  size_ = e.n > 0xFFFF ? (uint16_t)0xFFFF : (uint16_t)e.n;
  if (forcedRev_) return;
  uint16_t r = (uint16_t)((e.h >> 16) ^ (e.h & 0xFFFF));
  if (r == 0) r = 1;
  rev_ = r;
}

uint16_t LevRegistry::schemaRead(uint16_t offset, uint8_t* out, uint16_t max) const {
  Emit e(offset, out, max);
  serialize(e, rev_);
  return e.outPos;
}

bool LevRegistry::begin() {
  error_ = NULL;
  errorId_ = 0;

  // Range and duplicate checks on ids that were given explicitly or assigned before.
  for (LevControl* c = head_; c; c = c->next_) {
    if (c->id_ == LEV_ID_AUTO) continue;
    if (c->id_ == 0 || c->id_ > LEV_ID_MAX) {
      error_ = "control id out of range (1..16383)";
      errorId_ = c->id_;
      return false;
    }
    for (LevControl* d = head_; d != c; d = d->next_) {
      if (d->id_ == c->id_) {
        error_ = "duplicate control id";
        errorId_ = c->id_;
        return false;
      }
    }
  }
  // Assign automatic ids: the lowest unused number, in declaration order.
  uint16_t next = 1;
  for (LevControl* c = head_; c; c = c->next_) {
    if (c->id_ != LEV_ID_AUTO) continue;
    while (next <= LEV_ID_MAX && find(next)) next++;
    if (next > LEV_ID_MAX) {
      error_ = "out of control ids";
      return false;
    }
    c->id_ = next++;
  }
  if (groupOverflow_) {
    error_ = "too many groups (LEV_MAX_GROUPS)";
    return false;
  }
  computeRev();
  if (size_ == 0xFFFF) {
    error_ = "schema too large";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Events from the app

static void fireBool(LevControl* c, void (*b)(bool), void (*bc)(bool, void*), uint8_t kind, void* ctx, bool v) {
  (void)c;
  if (kind == LEV_CB_PLAIN && b) b(v);
  else if (kind == LEV_CB_CTX && bc) bc(v, ctx);
}

uint8_t LevRegistry::apply(uint16_t id, const uint8_t* val, uint8_t len) {
  LevControl* c = find(id);
  if (!c) return LEV_S_UNKNOWN_CONTROL;
  if (c->flags_ & LEV_CF_READ_ONLY) return LEV_S_UNSUPPORTED;
  if (len != valueLenOf(c)) return LEV_S_BAD_FRAME;

  switch (c->type_) {
    case LEV_C_BUTTON:
    case LEV_C_HOLD_BUTTON:
    case LEV_C_TOGGLE: {
      if (val[0] > 1) return LEV_S_OUT_OF_RANGE;
      const bool on = val[0] != 0;
      c->v_.u8 = val[0];
      if (c->type_ != LEV_C_TOGGLE) {
        if (on && c->p_.bt.press) c->p_.bt.press();
        if (!on && c->p_.bt.release) c->p_.bt.release();
      }
      fireBool(c, c->fn_.b, c->fn_.bc, c->cbKind_, c->cbCtx_, on);
      return LEV_S_OK;
    }
    case LEV_C_SLIDER: {
      const int16_t v = (int16_t)((uint16_t)val[0] | ((uint16_t)val[1] << 8));
      if (v < c->p_.sl.min || v > c->p_.sl.max) return LEV_S_OUT_OF_RANGE;
      c->v_.i16 = v;
      if (c->cbKind_ == LEV_CB_PLAIN && c->fn_.i) c->fn_.i(v);
      else if (c->cbKind_ == LEV_CB_CTX && c->fn_.ic) c->fn_.ic(v, c->cbCtx_);
      return LEV_S_OK;
    }
    case LEV_C_DPAD: {
      if (val[0] & 0xF0) return LEV_S_OUT_OF_RANGE;
      c->v_.u8 = val[0];
      if (c->cbKind_ == LEV_CB_PLAIN && c->fn_.m) c->fn_.m(val[0]);
      else if (c->cbKind_ == LEV_CB_CTX && c->fn_.mc) c->fn_.mc(val[0], c->cbCtx_);
      return LEV_S_OK;
    }
    case LEV_C_JOYSTICK: {
      const int x = (int16_t)((uint16_t)val[0] | ((uint16_t)val[1] << 8));
      const int y = (int16_t)((uint16_t)val[2] | ((uint16_t)val[3] << 8));
      const int r = c->p_.js.range;
      if (x < -r || x > r || y < -r || y > r) return LEV_S_OUT_OF_RANGE;
      c->v_.xy.x = (int16_t)x;
      c->v_.xy.y = (int16_t)y;
      if (c->cbKind_ == LEV_CB_PLAIN && c->fn_.xy) c->fn_.xy(x, y);
      else if (c->cbKind_ == LEV_CB_CTX && c->fn_.xyc) c->fn_.xyc(x, y, c->cbCtx_);
      return LEV_S_OK;
    }
    default:
      return LEV_S_UNSUPPORTED;
  }
}

// ---------------------------------------------------------------------------
// Values to the app

static uint8_t* putLE16(uint8_t* p, uint16_t v) {
  *p++ = (uint8_t)v;
  *p++ = (uint8_t)(v >> 8);
  return p;
}
static uint8_t* putLE32(uint8_t* p, uint32_t v) {
  p = putLE16(p, (uint16_t)v);
  return putLE16(p, (uint16_t)(v >> 16));
}

// Writes varint id + current value; returns the entry length (at most 6).
uint8_t LevRegistry::encodeEntry(const LevControl* c, uint8_t* out) {
  uint8_t* p = levPutVarint(out, c->id_);
  switch (c->type_) {
    case LEV_C_SLIDER:
      p = putLE16(p, (uint16_t)c->v_.i16);
      break;
    case LEV_C_JOYSTICK:
      p = putLE16(p, (uint16_t)c->v_.xy.x);
      p = putLE16(p, (uint16_t)c->v_.xy.y);
      break;
    case LEV_C_READOUT:
      switch (c->p_.ro.vtype) {
        case LEV_I16: p = putLE16(p, (uint16_t)(int16_t)c->v_.i32); break;
        case LEV_I32: p = putLE32(p, (uint32_t)c->v_.i32); break;
        case LEV_F32: {
          uint32_t bits;
          memcpy(&bits, &c->v_.f32, 4);
          p = putLE32(p, bits);
          break;
        }
        default: *p++ = (uint8_t)c->v_.i32; break;  // U8, BOOL
      }
      break;
    default:
      *p++ = c->v_.u8;
      break;
  }
  return (uint8_t)(p - out);
}

uint16_t LevRegistry::fill(uint16_t* cursor, uint8_t* body, uint16_t cap, bool* more) {
  uint16_t written = 0, idx = 0;
  *more = false;
  for (LevControl* c = head_; c; c = c->next_, idx++) {
    if (idx < *cursor) continue;
    if (c->flags_ & LEV_CF_EVENT_ONLY) { *cursor = (uint16_t)(idx + 1); continue; }
    uint8_t tmp[8];
    const uint8_t n = encodeEntry(c, tmp);
    if (written + n > cap) { *more = true; return written; }
    c->dirty_ = 0;
    memcpy(body + written, tmp, n);
    written = (uint16_t)(written + n);
    c->lastSent_ = now_;
    c->inFrame_ |= 4;  // snapshot time is refined by the next flush()
    *cursor = (uint16_t)(idx + 1);
  }
  return written;
}

// ---------------------------------------------------------------------------
// Held controls

bool LevRegistry::isActive(const LevControl* c) {
  if (!(c->flags_ & LEV_CF_DEADMAN)) return false;
  switch (c->type_) {
    case LEV_C_JOYSTICK: return c->v_.xy.x != 0 || c->v_.xy.y != 0;
    case LEV_C_SLIDER: return c->v_.i16 != c->p_.sl.rest;
    default: return c->v_.u8 != 0;
  }
}

bool LevRegistry::deadmanActive() const {
  for (const LevControl* c = head_; c; c = c->next_)
    if (isActive(c)) return true;
  return false;
}

void LevRegistry::releaseDeadman() {
  for (LevControl* c = head_; c; c = c->next_) {
    if (!isActive(c)) continue;
    switch (c->type_) {
      case LEV_C_JOYSTICK:
        c->v_.xy.x = 0;
        c->v_.xy.y = 0;
        if (c->cbKind_ == LEV_CB_PLAIN && c->fn_.xy) c->fn_.xy(0, 0);
        else if (c->cbKind_ == LEV_CB_CTX && c->fn_.xyc) c->fn_.xyc(0, 0, c->cbCtx_);
        break;
      case LEV_C_SLIDER:
        c->v_.i16 = c->p_.sl.rest;
        if (c->cbKind_ == LEV_CB_PLAIN && c->fn_.i) c->fn_.i(c->v_.i16);
        else if (c->cbKind_ == LEV_CB_CTX && c->fn_.ic) c->fn_.ic(c->v_.i16, c->cbCtx_);
        break;
      case LEV_C_DPAD:
        c->v_.u8 = 0;
        if (c->cbKind_ == LEV_CB_PLAIN && c->fn_.m) c->fn_.m(0);
        else if (c->cbKind_ == LEV_CB_CTX && c->fn_.mc) c->fn_.mc(0, c->cbCtx_);
        break;
      default:  // hold button
        c->v_.u8 = 0;
        if (c->p_.bt.release) c->p_.bt.release();
        fireBool(c, c->fn_.b, c->fn_.bc, c->cbKind_, c->cbCtx_, false);
        break;
    }
    if (!(c->flags_ & LEV_CF_EVENT_ONLY)) c->dirty_ = 1;
  }
}

// ---------------------------------------------------------------------------
// Push engine

bool LevRegistry::isDue(const LevControl* c, uint32_t now, bool poll, bool windowOpen) const {
  if (c->flags_ & LEV_CF_EVENT_ONLY) return false;
  const bool dirty = c->dirty_ != 0;
  if (dirty && (c->flags_ & LEV_CF_INTERRUPT)) return true;  // bypasses window, interval and poll mode
  if (poll) return false;                                    // the app asks for values itself
  if (c->minInterval_ && (uint32_t)(now - c->lastSent_) < c->minInterval_) return false;
  if (dirty && windowOpen) return true;
  if (c->period_ && (uint32_t)(now - c->lastSent_) >= c->period_) return true;
  return false;
}

void LevRegistry::flush(LevSession& session, uint32_t now) {
  now_ = now;
  for (LevControl* c = head_; c; c = c->next_) {
    if (c->inFrame_ & 4) { c->lastSent_ = now; c->inFrame_ = (uint8_t)(c->inFrame_ & ~4); }
  }
  if (!session.ready()) return;

  // Batch window: starts when a change is first noticed.
  bool anyDirty = false;
  for (const LevControl* c = head_; c; c = c->next_) {
    if (c->dirty_ && !(c->flags_ & LEV_CF_EVENT_ONLY)) { anyDirty = true; break; }
  }
  if (anyDirty && !anyDirty_) firstDirtyAt_ = now;
  anyDirty_ = anyDirty;
  const bool windowOpen = batchWindow_ == 0 || (uint32_t)(now - firstDirtyAt_) >= batchWindow_;
  const bool poll = session.pollMode();

  uint16_t cap = session.maxStateBody();
  uint8_t buf[LEV_MAX_FRAME];
  if (cap > sizeof(buf)) cap = (uint16_t)sizeof(buf);
  if (cap < 8) return;

  uint16_t len = 0;
  LevControl* c = head_;
  bool done = false;
  while (!done) {
    // Gather as many due entries as fit into one frame.
    bool overflow = false;
    for (; c; c = c->next_) {
      if (!isDue(c, now, poll, windowOpen)) continue;
      uint8_t tmp[8];
      // Clear the flag before reading the value so a change made by an interrupt
      // in between is not lost.
      const uint8_t wasDirty = c->dirty_;
      c->dirty_ = 0;
      const uint8_t n = encodeEntry(c, tmp);
      if (len + n > cap) {
        c->dirty_ = wasDirty;
        overflow = true;
        break;
      }
      memcpy(buf + len, tmp, n);
      len = (uint16_t)(len + n);
      c->inFrame_ = (uint8_t)(1 | (wasDirty ? 2 : 0));
    }
    if (!overflow) done = true;
    if (len == 0) break;

    const bool ok = session.sendState(buf, len);
    for (LevControl* p = head_; p; p = p->next_) {
      if (!(p->inFrame_ & 3)) continue;
      if (ok) p->lastSent_ = now;
      else if (p->inFrame_ & 2) p->dirty_ = 1;
      p->inFrame_ = 0;
    }
    len = 0;
    if (!ok) break;  // try again on the next call
  }

  // Anything still pending (held back by an interval) keeps its window start;
  // otherwise the next change starts a new window.
  anyDirty_ = false;
  for (const LevControl* p = head_; p; p = p->next_) {
    if (p->dirty_ && !(p->flags_ & LEV_CF_EVENT_ONLY)) { anyDirty_ = true; break; }
  }
}
