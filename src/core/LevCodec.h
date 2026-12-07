// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: byte-level codec primitives (PROTOCOL.md 2, 4.1, 4.3).
// Portable C++11. No heap, no Arduino or ESP includes.
#ifndef LEV_CODEC_H
#define LEV_CODEC_H

#include <stddef.h>
#include <stdint.h>

#include "LevConfig.h"

// Worst-case size of a COBS-encoded frame including the 0x00 delimiter and the
// reserved leading byte, for a payload of n bytes. Size TX buffers with this.
#define LEV_COBS_BUF(n) ((n) + (n) / 254 + 2)

// ---- checksums (PROTOCOL.md 4.3) ------------------------------------------
uint8_t levXor8(const uint8_t* p, uint16_t n);
#ifndef LEV_NO_CRC8
uint8_t levCrc8(const uint8_t* p, uint16_t n);  // CRC-8/SMBUS: poly 0x07, init 0
#endif

// ---- varint: unsigned LEB128, at most 14 bits (PROTOCOL.md 2) --------------
// Writes v (0..16383) at p and returns the pointer after it.
uint8_t* levPutVarint(uint8_t* p, uint16_t v);
// Reads a varint. Returns the number of bytes used (1 or 2), or 0 if the input
// is truncated or longer than 14 bits.
uint8_t levGetVarint(const uint8_t* p, uint16_t avail, uint16_t* out);

// ---- COBS encoder ----------------------------------------------------------
// Encodes in place. The payload must already sit at buf[1 .. len]; buf[0] is
// reserved. On success the wire frame (COBS bytes followed by the 0x00
// delimiter) occupies buf[0 .. returned-1] and the function returns its length.
// Returns 0 if cap < LEV_COBS_BUF(len). Produces exactly the bytes of the
// reference encoder in tools/levp_ref.py.
uint16_t levCobsEncodeInPlace(uint8_t* buf, uint16_t len, uint16_t cap);

// ---- COBS decoder (streaming) ----------------------------------------------
enum LevRxResult {
  LEV_RX_NONE = 0,   // need more bytes (or an empty frame was ignored)
  LEV_RX_FRAME = 1,  // a complete payload is available (data(), length())
  LEV_RX_ERROR = 2   // a frame was discarded: overflow or malformed COBS
};

// Decodes one byte at a time directly into the caller's buffer, so the RX
// buffer only needs LEV_MAX_FRAME bytes. The 0x00 delimiter resynchronises it
// after any damage. The decoded payload stays valid until the next feed().
class LevCobsDecoder {
 public:
  void init(uint8_t* buf, uint16_t cap);
  LevRxResult feed(uint8_t b);
  const uint8_t* data() const { return buf_; }
  uint16_t length() const { return len_; }

 private:
  void reset();
  uint8_t* buf_;
  uint16_t cap_;
  uint16_t len_;
  uint8_t left_;      // data bytes still expected in the current block
  uint8_t lastCode_;  // code byte of the current block
  bool first_;        // no block seen yet in this frame
  bool seen_;         // any byte seen since the last delimiter
  bool bad_;          // frame is damaged; ignore the rest of it
};

#endif  // LEV_CODEC_H
