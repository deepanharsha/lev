// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: the protocol session engine (PROTOCOL.md 5-13).
//
// One LevSession serves one transport. It owns the handshake, authentication
// and lockout, ACK/duplicate handling, heartbeat watchdog, update modes and the
// schema/state exchange. It knows nothing about Arduino, Wi-Fi or the control
// widgets: everything it needs from the outside arrives through LevHooks, and
// bytes come in through onByte(). That keeps it testable on a PC with a fake
// clock. Portable C++11, no heap.
#ifndef LEV_SESSION_H
#define LEV_SESSION_H

#include <stdint.h>

#include "LevCodec.h"
#include "LevFrame.h"

#define LEV_PROTO_MAJOR 1
#define LEV_PROTO_MINOR 0

// Message types (PROTOCOL.md section 5)
enum {
  LEV_T_HELLO = 0x01, LEV_T_WELCOME = 0x02, LEV_T_SCHEMA = 0x03,
  LEV_T_SCHEMA_RESP = 0x04, LEV_T_SCHEMA_REQ = 0x05, LEV_T_ACK = 0x0F,
  LEV_T_EVENT = 0x10, LEV_T_STATE = 0x20, LEV_T_POLL = 0x21,
  LEV_T_SET_MODE = 0x30, LEV_T_HEARTBEAT = 0x40, LEV_T_LOG_REQ = 0x50,
  LEV_T_LOG_PERM = 0x51, LEV_T_TIME_REQ = 0x60, LEV_T_TIME_RESP = 0x61,
  LEV_T_BYE = 0xE0, LEV_T_ERROR = 0xF0
};

// ACK.status / ERROR.code (PROTOCOL.md section 5)
enum {
  LEV_S_OK = 0, LEV_S_BAD_FRAME = 1, LEV_S_UNKNOWN_CONTROL = 2,
  LEV_S_OUT_OF_RANGE = 3, LEV_S_NOT_AUTHENTICATED = 4, LEV_S_BUSY = 5,
  LEV_S_UNSUPPORTED = 6, LEV_S_LIMIT = 7, LEV_S_INTERNAL = 8,
  LEV_S_DENIED = 9, LEV_S_HEARTBEAT_TIMEOUT = 10
};

// WELCOME.status (PROTOCOL.md 6.2)
enum {
  LEV_W_OK = 0, LEV_W_BAD_TOKEN = 1, LEV_W_VERSION_UNSUPPORTED = 2,
  LEV_W_BUSY = 3, LEV_W_LOCKED_OUT = 4
};

// BYE reasons (PROTOCOL.md 13)
enum { LEV_BYE_NORMAL = 0, LEV_BYE_AUTH = 1, LEV_BYE_INTERNAL = 2,
       LEV_BYE_SCHEMA_REJECTED = 3, LEV_BYE_TIMEOUT = 4 };

// WELCOME.caps bits
#define LEV_CAP_LOGGING 0x0001
#define LEV_CAP_POLL 0x0002
#define LEV_CAP_TIMESTAMPS 0x0004
#define LEV_CAP_SCHEMA_PUSH 0x0008

// Update modes (SET_MODE)
#define LEV_MODE_BROADCAST 0
#define LEV_MODE_POLL 1

// Value length marker for variable-length controls
#define LEV_VLEN_VARIABLE 255

struct LevSessionConfig {
  uint16_t maxFrame;            // largest payload we accept (64..LEV_MAX_FRAME)
  uint8_t chkMode;              // LEV_CHK_* used after the handshake
  uint16_t hbIntervalMs;        // heartbeat period the app must keep (200)
  uint8_t hbMisses;             // missed beats before auto-release (3)
  uint16_t pollMinMs;           // shortest accepted poll interval (20)
  uint8_t maxAuthFailures;      // consecutive bad tokens before lockout (3); 0 = no lockout
  uint16_t lockoutSeconds;      // lockout length (30)
  uint16_t helloTimeoutMs;      // close a link with no HELLO after this long; 0 = never (serial)
  uint16_t schemaRespTimeoutMs; // end the session if SCHEMA_RESP is missing (5000)
  uint16_t schemaReqMinMs;      // ignore SCHEMA_REQ repeats closer than this (1000); 0 = no limit
  uint16_t caps;                // LEV_CAP_* bits announced in WELCOME
  const uint8_t* token;         // PIN / token; NULL or tokenLen 0 = open mode
  uint8_t tokenLen;             // 0..32
  const uint8_t* uid;           // stable device ID (e.g. MAC), up to 16 bytes
  uint8_t uidLen;
  const char* fwVersion;        // up to 16 chars
  const char* deviceName;       // up to 32 chars
};

// Fills the documented defaults (caps = poll + schema push, XOR-8, no token).
void levSessionConfigDefaults(LevSessionConfig* c);

// State shared by every transport's session: lockout counter and the "one
// session at a time" owner flag (PROTOCOL.md 6.4, 6.5).
struct LevShared {
  uint8_t failures;
  bool locked;
  uint32_t lockUntil;
  bool ownerActive;
};
void levSharedInit(LevShared* s);

// Everything the session needs from the rest of the firmware. `ctx` is passed
// to every function. Entries marked optional may be NULL.
struct LevHooks {
  void* ctx;
  uint32_t (*millis)(void* ctx);
  // Send one complete wire frame (COBS bytes + delimiter). false = not sent.
  bool (*write)(void* ctx, const uint8_t* wire, uint16_t n);

  // Schema (read-only view, streamed in chunks). Offsets are into the blob of
  // PROTOCOL.md 7.2.
  uint16_t (*schemaRev)(void* ctx);
  uint16_t (*schemaSize)(void* ctx);
  uint16_t (*schemaRead)(void* ctx, uint16_t offset, uint8_t* out, uint16_t max);

  // Controls. valueLen: -1 unknown id, LEV_VLEN_VARIABLE, or the byte length.
  int16_t (*controlValueLen)(void* ctx, uint16_t id);
  // Returns a LEV_S_* status. `val` excludes any variable-length prefix.
  uint8_t (*applyEvent)(void* ctx, uint16_t id, const uint8_t* val, uint8_t len);
  // Writes (id, value) entries for a full snapshot, resuming at *cursor.
  // Returns the number of bytes written (<= cap); sets *more if entries remain.
  uint16_t (*stateFill)(void* ctx, uint16_t* cursor, uint8_t* body, uint16_t cap, bool* more);

  // Deadman controls (PROTOCOL.md 10)
  bool (*deadmanActive)(void* ctx);
  void (*releaseDeadman)(void* ctx);

  // Optional
  bool (*logPermission)(void* ctx);                      // NULL = deny
  void (*onConnect)(void* ctx);                          // session became READY
  void (*onDisconnect)(void* ctx);                       // failsafe hook
  uint8_t (*customFrame)(void* ctx, uint8_t type, const uint8_t* body, uint16_t len);
  void (*closeLink)(void* ctx);                          // ask the transport to disconnect
};

enum LevSessionState {
  LEV_ST_IDLE = 0,           // no authenticated session
  LEV_ST_AWAIT_SCHEMA = 1,   // WELCOME and schema sent, waiting for SCHEMA_RESP
  LEV_ST_READY = 2           // normal operation
};

class LevSession {
 public:
  // rxBuf: LEV_MAX_FRAME bytes. txBuf: LEV_COBS_BUF(LEV_MAX_FRAME) bytes.
  void init(const LevSessionConfig* cfg, const LevHooks* hooks, LevShared* shared,
            uint8_t* rxBuf, uint8_t* txBuf);

  // Transport events
  void linkUp();                 // a client connected (starts the HELLO timeout)
  void linkDown();               // the client went away
  void onByte(uint8_t b);        // feed received bytes, in order
  void tick();                   // call often: timeouts and the heartbeat watchdog

  // Queries for the layers above
  LevSessionState state() const { return state_; }
  bool ready() const { return state_ == LEV_ST_READY && !pushPending_; }
  bool pollMode() const { return pollMode_; }
  uint16_t pollIntervalMs() const { return pollInterval_; }
  uint32_t droppedFrames() const { return dropped_; }
  uint32_t txFailures() const { return txFail_; }

  // Actions for the layers above
  uint16_t maxStateBody() const;                          // largest STATE body that fits
  bool sendState(const uint8_t* entries, uint16_t len);   // push changed values
  bool pushSchema();                                      // schema changed at runtime
  bool sendLogPerm(bool granted);                         // spontaneous LOG_PERM
  bool sendCustom(uint8_t type, const uint8_t* body, uint16_t len);
  void close(uint8_t byeReason);                          // MCU ends the session

 private:
  // frame building
  uint16_t beginTx(uint8_t type, bool ackReq, bool ts);
  bool endTx(uint16_t bodyEnd, bool more);
  uint16_t bodyCap(bool ts) const;
  bool sendFrame(uint8_t type, const uint8_t* body, uint16_t n, bool ackReq = false, bool ts = false);
  void sendAck(uint8_t refSeq, uint8_t status, const uint8_t* detail, uint8_t dlen);
  void finishAck(const LevFrame& f, uint8_t status, const uint8_t* detail = 0, uint8_t dlen = 0);
  void sendError(uint8_t code, uint8_t refSeq);
  bool sendSchema();
  bool sendSnapshot();

  // receiving
  void handlePayload(const uint8_t* p, uint16_t n);
  void handleHello(const LevFrame& f);
  void welcomeFail(uint8_t status, uint16_t retryAfterS);
  void handleEvent(const LevFrame& f);
  void handleSetMode(const LevFrame& f);
  void handleSchemaResp(const LevFrame& f);

  // session control
  void endSession(bool sendBye, uint8_t reason);
  void failsafe();
  uint32_t now() const { return hooks_.millis(hooks_.ctx); }

  LevSessionConfig cfg_;
  LevHooks hooks_;
  LevShared* shared_;
  LevCobsDecoder dec_;
  uint8_t* rxBuf_;
  uint8_t* txBuf_;
  uint16_t txCap_;
  uint16_t rxCap_;

  LevSessionState state_;
  bool pushPending_;       // a pushed schema awaits SCHEMA_RESP
  bool linkIsUp_;
  uint32_t linkUpAt_;
  uint32_t schemaSentAt_;
  bool haveSchemaReq_;
  uint32_t lastSchemaReqAt_;
  uint32_t lastRx_;
  uint8_t seq_;
  uint8_t chkNow_;         // checksum mode currently in force
  uint16_t txMax_;         // largest payload we may send (peer's max_frame)
  bool pollMode_;
  uint16_t pollInterval_;

  // duplicate detection for ACK_REQ frames (PROTOCOL.md 4.5)
  bool haveAck_;
  uint8_t ackSeq_;
  uint8_t ackStatus_;
  uint8_t ackDetail_[2];
  uint8_t ackDetailLen_;

  uint32_t dropped_;
  uint32_t txFail_;
};

#endif  // LEV_SESSION_H
