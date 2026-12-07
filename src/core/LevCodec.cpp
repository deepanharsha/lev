// SPDX-License-Identifier: LGPL-2.1-or-later
#include "LevCodec.h"

#include <string.h>

uint8_t levXor8(const uint8_t* p, uint16_t n) {
  uint8_t r = 0;
  while (n--) r ^= *p++;
  return r;
}

#ifndef LEV_NO_CRC8
uint8_t levCrc8(const uint8_t* p, uint16_t n) {
  uint8_t crc = 0;
  while (n--) {
    crc ^= *p++;
    for (uint8_t i = 0; i < 8; i++) {
      crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
  }
  return crc;
}
#endif

uint8_t* levPutVarint(uint8_t* p, uint16_t v) {
  if (v < 0x80) {
    *p++ = (uint8_t)v;
  } else {
    *p++ = (uint8_t)((v & 0x7F) | 0x80);
    *p++ = (uint8_t)(v >> 7);
  }
  return p;
}

uint8_t levGetVarint(const uint8_t* p, uint16_t avail, uint16_t* out) {
  if (avail < 1) return 0;
  if (p[0] < 0x80) {
    *out = p[0];
    return 1;
  }
  if (avail < 2 || p[1] >= 0x80) return 0;  // truncated, or more than 14 bits
  *out = (uint16_t)((p[0] & 0x7F) | (p[1] << 7));
  return 2;
}

uint16_t levCobsEncodeInPlace(uint8_t* buf, uint16_t len, uint16_t cap) {
  if ((uint32_t)cap < (uint32_t)LEV_COBS_BUF((uint32_t)len)) return 0;
  uint16_t end = (uint16_t)(1 + len);  // one past the last payload byte
  uint16_t codePos = 0;
  uint8_t code = 1;
  uint16_t r = 1;
  while (r < end) {
    if (buf[r] == 0) {
      buf[codePos] = code;
      codePos = r;
      code = 1;
      r++;
    } else {
      code++;
      r++;
      if (code == 0xFF) {  // a full block of 254 data bytes
        buf[codePos] = 0xFF;
        if (r >= end) {  // data ended exactly here: no trailing code byte
          buf[end] = 0;
          return (uint16_t)(end + 1);
        }
        // More data follows: open a new block by inserting a code byte at r.
        memmove(buf + r + 1, buf + r, (size_t)(end - r));
        end++;
        codePos = r;
        code = 1;
        r++;
      }
    }
  }
  buf[codePos] = code;
  buf[end] = 0;
  return (uint16_t)(end + 1);
}

void LevCobsDecoder::init(uint8_t* buf, uint16_t cap) {
  buf_ = buf;
  cap_ = cap;
  reset();
}

void LevCobsDecoder::reset() {
  len_ = 0;
  left_ = 0;
  lastCode_ = 0;
  first_ = true;
  seen_ = false;
  bad_ = false;
}

LevRxResult LevCobsDecoder::feed(uint8_t b) {
  if (b == 0) {  // delimiter
    // Empty frames (two delimiters in a row) are ignored (PROTOCOL.md 4.1).
    LevRxResult r = LEV_RX_NONE;
    if (seen_) r = (bad_ || left_ != 0) ? LEV_RX_ERROR : LEV_RX_FRAME;
    const uint16_t keep = len_;
    reset();
    if (r == LEV_RX_FRAME) len_ = keep;  // payload stays readable until the next feed()
    return r;
  }
  if (!seen_) len_ = 0;  // first byte of a new frame: drop the previous payload
  seen_ = true;
  if (bad_) return LEV_RX_NONE;
  if (left_ == 0) {  // this byte is a block code
    if (!first_ && lastCode_ != 0xFF) {
      if (len_ >= cap_) {
        bad_ = true;
        return LEV_RX_NONE;
      }
      buf_[len_++] = 0;
    }
    first_ = false;
    lastCode_ = b;
    left_ = (uint8_t)(b - 1);
  } else {  // data byte
    if (len_ >= cap_) {
      bad_ = true;
      return LEV_RX_NONE;
    }
    buf_[len_++] = b;
    left_--;
  }
  return LEV_RX_NONE;
}
