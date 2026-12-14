// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: the control registry.
//
// Holds the declared controls and gives the session engine what it asks for
// through LevHooks: the schema (streamed, never stored as a blob), event
// dispatch with range checks, state snapshots, and held-control release. It
// also decides when changed values are pushed to the app (update policy,
// interrupt bypass, poll mode, batching). Portable C++11, no heap.
#ifndef LEV_REGISTRY_H
#define LEV_REGISTRY_H

#include <stdint.h>

#include "LevControl.h"

#ifndef LEV_MAX_GROUPS
#define LEV_MAX_GROUPS 8
#endif

class LevSession;

class LevRegistry {
 public:
  LevRegistry();

  // Called by control constructors. Order of declaration is schema order.
  void add(LevControl* c);
  void remove(LevControl* c);
  // Returns the id (1-based) of a named group, creating it on first use; 0 if full.
  uint8_t group(const char* name);

  // Assigns automatic ids, checks for mistakes and computes schema_rev. Call it
  // once before connecting, and again after adding or removing controls at
  // runtime (ids assigned earlier stay stable). Returns false and sets error().
  bool begin();
  const char* error() const { return error_; }
  void setError(const char* msg) { error_ = msg; }  // for layers above (Lev)
  uint16_t errorId() const { return errorId_; }

  // Schema (PROTOCOL.md 7.2), serialised on the fly.
  uint16_t schemaRev() const { return rev_; }
  void forceRev(uint16_t rev) { forcedRev_ = true; rev_ = rev; }  // tests / manual versioning
  uint16_t schemaSize() const { return size_; }
  uint16_t schemaRead(uint16_t offset, uint8_t* out, uint16_t max) const;

  // From the app
  int16_t valueLen(uint16_t id) const;                              // -1 if unknown
  uint8_t apply(uint16_t id, const uint8_t* val, uint8_t len);      // LEV_S_* status

  // To the app
  uint16_t fill(uint16_t* cursor, uint8_t* body, uint16_t cap, bool* more);  // snapshot, resumable
  // Pushes changed and periodic values. Call it often (every update()).
  void flush(LevSession& session, uint32_t now);
  void setBatchWindow(uint16_t ms) { batchWindow_ = ms; }

  // Held controls (PROTOCOL.md 10)
  bool deadmanActive() const;
  void releaseDeadman();

  LevControl* find(uint16_t id) const;
  uint16_t count() const;

 private:
  struct Emit;
  void serialize(Emit& e, uint16_t rev) const;
  void computeRev();
  static uint8_t valueLenOf(const LevControl* c);
  static uint8_t paramLenOf(const LevControl* c);
  static uint8_t encodeEntry(const LevControl* c, uint8_t* out);
  static bool isActive(const LevControl* c);
  bool isDue(const LevControl* c, uint32_t now, bool poll, bool windowOpen) const;

  LevControl* head_;
  LevControl* tail_;
  const char* groups_[LEV_MAX_GROUPS];
  uint8_t nGroups_;
  bool groupOverflow_;
  uint16_t rev_;
  bool forcedRev_;
  uint16_t size_;
  const char* error_;
  uint16_t errorId_;
  uint16_t batchWindow_;
  bool anyDirty_;
  uint32_t firstDirtyAt_;
  uint32_t now_;
};

#endif  // LEV_REGISTRY_H
