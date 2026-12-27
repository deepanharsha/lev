// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.protocol

/** Thrown for malformed protocol data. */
class ProtocolException(message: String) : Exception(message)

/** Consistent Overhead Byte Stuffing (PROTOCOL.md 4.1). Byte-for-byte the same as tools/levp_ref.py. */
object Cobs {
    fun encode(data: ByteArray): ByteArray {
        val out = ArrayList<Byte>(data.size + data.size / 254 + 2)
        val n = data.size
        var i = 0
        while (true) {
            var j = i
            while (j < n && j - i < 254 && data[j].toInt() != 0) j++
            out.add((j - i + 1).toByte())
            for (k in i until j) out.add(data[k])
            if (j - i == 254) { // full block: no implicit zero follows
                i = j
                if (i >= n) break
                continue
            }
            if (j >= n) break
            i = j + 1 // skip the zero this block stood for
        }
        return out.toByteArray()
    }

    /** Decodes one frame (without its 0x00 delimiter). Accepts both encodings of 254-multiples. */
    fun decode(enc: ByteArray): ByteArray {
        val out = ArrayList<Byte>(enc.size)
        var i = 0
        while (i < enc.size) {
            val code = enc[i].toInt() and 0xFF
            if (code == 0) throw ProtocolException("zero byte inside COBS block")
            i++
            if (i + code - 1 > enc.size) throw ProtocolException("truncated COBS block")
            for (k in 0 until code - 1) out.add(enc[i + k])
            i += code - 1
            if (code != 0xFF && i < enc.size) out.add(0)
        }
        return out.toByteArray()
    }
}

/**
 * Streaming frame splitter: feed it bytes as they arrive from any transport, and it returns each
 * complete payload (COBS-decoded). Bad or oversized frames are dropped and counted; the decoder
 * resynchronises on the next 0x00.
 */
class FrameSplitter(private val maxEncoded: Int = 1024) {
    private var buf = ByteArray(256)
    private var len = 0
    private var overflow = false

    var errors = 0
        private set

    /** Returns a decoded payload when [b] completes a frame, otherwise null. */
    fun feed(b: Byte): ByteArray? {
        if (b.toInt() != 0) {
            if (overflow) return null
            if (len >= maxEncoded) { overflow = true; return null }
            if (len == buf.size) buf = buf.copyOf(buf.size * 2)
            buf[len++] = b
            return null
        }
        val wasOverflow = overflow
        val encoded = buf.copyOf(len)
        len = 0
        overflow = false
        if (wasOverflow) { errors++; return null }
        if (encoded.isEmpty()) return null // empty frames are ignored
        return try {
            Cobs.decode(encoded)
        } catch (e: ProtocolException) {
            errors++
            null
        }
    }
}
