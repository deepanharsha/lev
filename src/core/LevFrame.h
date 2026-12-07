// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: frame header, checksum and (de)serialisation
// (PROTOCOL.md 4.2-4.3). Portable C++11, no heap.
#ifndef LEV_FRAME_H
#define LEV_FRAME_H

#include <stdint.h>

#include "LevCodec.h"

// Frame FLAGS bits (PROTOCOL.md 4.2)
#define LEV_FF_CHK_MASK 0x03
#define LEV_FF_ACK_REQ 0x04
#define LEV_FF_MORE 0x08
#define LEV_FF_TS 0x10
#define LEV_FF_RESERVED 0xE0

// Checksum modes
#define LEV_CHK_NONE 0
#define LEV_CHK_XOR8 1
#define LEV_CHK_CRC8 2

// Largest header: TYPE, FLAGS, SEQ + 4-byte timestamp
#define LEV_HEADER_MAX 7

// ---- parsing ---------------------------------------------------------------
struct LevFrame {
  uint8_t type;
  uint8_t chk;  // LEV_CHK_* used by this frame
  uint8_t seq;
  bool ackReq;
  bool more;
  bool hasTs;
  uint32_t ts;           // valid if hasTs
  const uint8_t* body;   // points into the buffer given to levFrameParse
  uint16_t bodyLen;
};

enum LevParse {
  LEV_PARSE_OK = 0,
  LEV_PARSE_SHORT,        // too short for its own flags
  LEV_PARSE_RESERVED,     // reserved flag bits set, or checksum mode 3
  LEV_PARSE_CHECKSUM,     // checksum mismatch
  LEV_PARSE_UNSUPPORTED   // checksum mode compiled out (LEV_NO_CRC8)
};

// Validates and splits a decoded payload (the bytes the COBS decoder produced).
// It accepts any valid checksum mode; the session layer is responsible for
// rejecting a mode that differs from the negotiated one.
LevParse levFrameParse(const uint8_t* payload, uint16_t n, LevFrame* out);

// ---- building --------------------------------------------------------------
struct LevFrameSpec {
  uint8_t type;
  uint8_t seq;
  uint8_t chk;  // LEV_CHK_*
  bool ackReq;
  bool more;
  bool hasTs;
  uint32_t ts;
};

// In-place building, no copies (use this from firmware):
//   uint16_t i = levFrameBegin(buf, spec);   // header written at buf[1..]
//   ... append body bytes at buf[i++] ...
//   uint16_t n = levFrameEnd(buf, cap, i);   // checksum + COBS + delimiter
//   transport.write(buf, n);
// buf[0] is reserved for the COBS code byte. Size buf with
// LEV_COBS_BUF(LEV_MAX_FRAME).
uint16_t levFrameBegin(uint8_t* buf, const LevFrameSpec& spec);
// bodyEnd is the index one past the last body byte. Returns the wire length, or
// 0 if the frame does not fit in cap.
uint16_t levFrameEnd(uint8_t* buf, uint16_t cap, uint16_t bodyEnd);

// Convenience: copies body in. Returns the wire length, or 0 if it does not fit.
uint16_t levFrameBuild(uint8_t* buf, uint16_t cap, const LevFrameSpec& spec,
                       const uint8_t* body, uint16_t bodyLen);

#endif  // LEV_FRAME_H
