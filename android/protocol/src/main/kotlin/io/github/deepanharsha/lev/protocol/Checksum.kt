// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.protocol

object Checksum {
    const val NONE = 0
    const val XOR8 = 1
    const val CRC8 = 2

    fun xor8(data: ByteArray, end: Int = data.size): Int {
        var r = 0
        for (i in 0 until end) r = r xor (data[i].toInt() and 0xFF)
        return r
    }

    /** CRC-8/SMBUS: polynomial 0x07, init 0, no reflection. */
    fun crc8(data: ByteArray, end: Int = data.size): Int {
        var crc = 0
        for (i in 0 until end) {
            crc = crc xor (data[i].toInt() and 0xFF)
            repeat(8) { crc = if (crc and 0x80 != 0) ((crc shl 1) xor 0x07) and 0xFF else (crc shl 1) and 0xFF }
        }
        return crc
    }
}
