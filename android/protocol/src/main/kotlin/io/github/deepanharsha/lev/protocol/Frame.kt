// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.protocol

import java.nio.ByteBuffer
import java.nio.ByteOrder

object MsgType {
    const val HELLO = 0x01
    const val WELCOME = 0x02
    const val SCHEMA = 0x03
    const val SCHEMA_RESP = 0x04
    const val SCHEMA_REQ = 0x05
    const val ACK = 0x0F
    const val EVENT = 0x10
    const val STATE = 0x20
    const val POLL = 0x21
    const val SET_MODE = 0x30
    const val HEARTBEAT = 0x40
    const val LOG_REQ = 0x50
    const val LOG_PERM = 0x51
    const val TIME_REQ = 0x60
    const val TIME_RESP = 0x61
    const val BYE = 0xE0
    const val ERROR = 0xF0
}

/** Status codes of ACK / ERROR / WELCOME (PROTOCOL.md 5). */
object Status {
    const val OK = 0
    const val BAD_TOKEN = 1
    const val VERSION_UNSUPPORTED = 2
    const val BUSY = 3
    const val LOCKED_OUT = 4
}

/** One LEVP frame, decoded. [body] excludes header, timestamp and checksum. */
class Frame(
    val type: Int,
    val seq: Int,
    val body: ByteArray = ByteArray(0),
    val ackReq: Boolean = false,
    val more: Boolean = false,
    val ts: Long? = null,
    val chk: Int = Checksum.XOR8,
) {
    override fun toString() = "Frame(type=0x%02X seq=%d body=%s)".format(type, seq, body.toHex())
}

object FrameCodec {
    private const val F_ACK_REQ = 0x04
    private const val F_MORE = 0x08
    private const val F_TS = 0x10

    /** The payload before COBS (TYPE FLAGS SEQ [TS] BODY [CHK]). */
    fun buildPayload(f: Frame): ByteArray {
        var flags = f.chk
        if (f.ackReq) flags = flags or F_ACK_REQ
        if (f.more) flags = flags or F_MORE
        if (f.ts != null) flags = flags or F_TS
        val bb = ByteBuffer.allocate(3 + 4 + f.body.size + 1).order(ByteOrder.LITTLE_ENDIAN)
        bb.put(f.type.toByte()).put(flags.toByte()).put(f.seq.toByte())
        if (f.ts != null) bb.putInt(f.ts.toInt())
        bb.put(f.body)
        val withoutChk = bb.array().copyOf(bb.position())
        return when (f.chk) {
            Checksum.XOR8 -> withoutChk + Checksum.xor8(withoutChk).toByte()
            Checksum.CRC8 -> withoutChk + Checksum.crc8(withoutChk).toByte()
            else -> withoutChk
        }
    }

    /** What goes on the wire: COBS-encoded payload followed by the 0x00 delimiter. */
    fun toWire(f: Frame): ByteArray = Cobs.encode(buildPayload(f)) + byteArrayOf(0)

    fun parsePayload(p: ByteArray): Frame {
        if (p.size < 3) throw ProtocolException("frame too short")
        val flags = p[1].toInt() and 0xFF
        if (flags and 0xE0 != 0 || flags and 0x03 == 3) throw ProtocolException("reserved flag bits set")
        val chk = flags and 0x03
        val hasTs = flags and F_TS != 0
        val need = 3 + (if (hasTs) 4 else 0) + (if (chk != 0) 1 else 0)
        if (p.size < need) throw ProtocolException("frame too short for its flags")
        var end = p.size
        if (chk != Checksum.NONE) {
            end -= 1
            val want = if (chk == Checksum.XOR8) Checksum.xor8(p, end) else Checksum.crc8(p, end)
            if (want != (p[end].toInt() and 0xFF)) throw ProtocolException("checksum mismatch")
        }
        var i = 3
        var ts: Long? = null
        if (hasTs) {
            ts = ByteBuffer.wrap(p, i, 4).order(ByteOrder.LITTLE_ENDIAN).int.toLong() and 0xFFFFFFFFL
            i += 4
        }
        return Frame(
            type = p[0].toInt() and 0xFF,
            seq = p[2].toInt() and 0xFF,
            body = p.copyOfRange(i, end),
            ackReq = flags and F_ACK_REQ != 0,
            more = flags and F_MORE != 0,
            ts = ts,
            chk = chk,
        )
    }
}

fun ByteArray.toHex(): String = joinToString("") { "%02x".format(it) }

fun String.hexToBytes(): ByteArray {
    require(length % 2 == 0)
    return ByteArray(length / 2) { substring(it * 2, it * 2 + 2).toInt(16).toByte() }
}
