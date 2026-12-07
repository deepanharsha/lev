// SPDX-License-Identifier: LGPL-2.1-or-later
// lev - Universal MultiControl: compile-time configuration of the portable core.
#ifndef LEV_CONFIG_H
#define LEV_CONFIG_H

// Largest payload (after COBS decoding, including header and checksum) this
// build accepts and sends. PROTOCOL.md 4.4: allowed range 64..1024.
#ifndef LEV_MAX_FRAME
  #if defined(ESP8266)
    #define LEV_MAX_FRAME 128
  #else
    #define LEV_MAX_FRAME 256
  #endif
#endif

#define LEV_FRAME_MIN 64
#define LEV_FRAME_ABSOLUTE_MAX 1024

#if LEV_MAX_FRAME < LEV_FRAME_MIN || LEV_MAX_FRAME > LEV_FRAME_ABSOLUTE_MAX
  #error "LEV_MAX_FRAME must be between 64 and 1024"
#endif

// Define LEV_NO_CRC8 to drop CRC-8 support (frames using it are then rejected).
// Define LEV_NO_TIMESTAMPS etc. are handled by later layers.

#endif  // LEV_CONFIG_H
