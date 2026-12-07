// SPDX-License-Identifier: LGPL-2.1-or-later
#include "LevFrame.h"

#include <string.h>

LevParse levFrameParse(const uint8_t* p, uint16_t n, LevFrame* out) {
  if (n < 3) return LEV_PARSE_SHORT;
  const uint8_t flags = p[1];
  const uint8_t chk = flags & LEV_FF_CHK_MASK;
  if ((flags & LEV_FF_RESERVED) || chk == 3) return LEV_PARSE_RESERVED;
  const bool hasTs = (flags & LEV_FF_TS) != 0;
  const uint16_t need = (uint16_t)(3 + (hasTs ? 4 : 0) + (chk ? 1 : 0));
  if (n < need) return LEV_PARSE_SHORT;

  uint16_t end = n;
  if (chk != LEV_CHK_NONE) {
    end = (uint16_t)(n - 1);
    uint8_t want;
    if (chk == LEV_CHK_XOR8) {
      want = levXor8(p, end);
    } else {
#ifndef LEV_NO_CRC8
      want = levCrc8(p, end);
#else
      return LEV_PARSE_UNSUPPORTED;
#endif
    }
    if (want != p[end]) return LEV_PARSE_CHECKSUM;
  }

  uint16_t i = 3;
  out->ts = 0;
  if (hasTs) {
    out->ts = (uint32_t)p[3] | ((uint32_t)p[4] << 8) | ((uint32_t)p[5] << 16) |
              ((uint32_t)p[6] << 24);
    i = 7;
  }
  out->type = p[0];
  out->chk = chk;
  out->seq = p[2];
  out->ackReq = (flags & LEV_FF_ACK_REQ) != 0;
  out->more = (flags & LEV_FF_MORE) != 0;
  out->hasTs = hasTs;
  out->body = p + i;
  out->bodyLen = (uint16_t)(end - i);
  return LEV_PARSE_OK;
}

uint16_t levFrameBegin(uint8_t* buf, const LevFrameSpec& s) {
  uint8_t flags = (uint8_t)(s.chk & LEV_FF_CHK_MASK);
  if (s.ackReq) flags |= LEV_FF_ACK_REQ;
  if (s.more) flags |= LEV_FF_MORE;
  if (s.hasTs) flags |= LEV_FF_TS;
  buf[1] = s.type;
  buf[2] = flags;
  buf[3] = s.seq;
  uint16_t i = 4;
  if (s.hasTs) {
    buf[i++] = (uint8_t)(s.ts);
    buf[i++] = (uint8_t)(s.ts >> 8);
    buf[i++] = (uint8_t)(s.ts >> 16);
    buf[i++] = (uint8_t)(s.ts >> 24);
  }
  return i;
}

uint16_t levFrameEnd(uint8_t* buf, uint16_t cap, uint16_t bodyEnd) {
  uint16_t payloadEnd = bodyEnd;  // one past the last payload byte
  const uint8_t chk = buf[2] & LEV_FF_CHK_MASK;
  if (chk != LEV_CHK_NONE) {
    if (payloadEnd >= cap) return 0;
    const uint16_t n = (uint16_t)(payloadEnd - 1);
    uint8_t c;
    if (chk == LEV_CHK_XOR8) {
      c = levXor8(buf + 1, n);
    } else {
#ifndef LEV_NO_CRC8
      c = levCrc8(buf + 1, n);
#else
      return 0;
#endif
    }
    buf[payloadEnd++] = c;
  }
  return levCobsEncodeInPlace(buf, (uint16_t)(payloadEnd - 1), cap);
}

uint16_t levFrameBuild(uint8_t* buf, uint16_t cap, const LevFrameSpec& s,
                       const uint8_t* body, uint16_t bodyLen) {
  const uint32_t hdr = s.hasTs ? 7u : 3u;
  const uint32_t payload = hdr + bodyLen + (s.chk ? 1u : 0u);
  if (1u + payload > cap) return 0;  // would overrun before the COBS size check
  uint16_t i = levFrameBegin(buf, s);
  if (bodyLen) memcpy(buf + i, body, bodyLen);
  return levFrameEnd(buf, cap, (uint16_t)(i + bodyLen));
}
