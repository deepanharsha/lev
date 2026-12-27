// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.protocol

import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Why a session ended. */
enum class CloseReason { USER, REFUSED, LINK_LOST, BOARD_ENDED, TIMEOUT, PROTOCOL_ERROR }

class WelcomeInfo(
    val protoMajor: Int,
    val protoMinor: Int,
    val maxFrame: Int,
    val chkMode: Int,
    val heartbeatMs: Int,
    val heartbeatMisses: Int,
    val caps: Int,
    val mcuMillis: Long,
    val uid: ByteArray,
    val firmware: String,
    val deviceName: String,
    val schemaRev: Int,
) {
    val canLog get() = caps and 1 != 0
    val supportsPoll get() = caps and 2 != 0
}

interface LevListener {
    /** The board said hello and passed the PIN. Show who it is; [LevClient.acceptSchema] comes next. */
    fun onWelcome(info: WelcomeInfo) {}

    /** A schema arrived (the first one, or a push). The user must accept or reject it. */
    fun onSchema(schema: Schema, initial: Boolean) {}

    /** Values changed; [values] holds only the entries of this frame. */
    fun onState(values: Map<Int, Value>) {}
    fun onAck(refSeq: Int, status: Int) {}
    fun onBoardError(code: Int) {}
    fun onRefused(status: Int, retryAfterSeconds: Int) {}
    fun onClosed(reason: CloseReason) {}
}

/**
 * The phone side of a LEVP session. Pure logic: bytes in, bytes out, time passed in by the caller,
 * so it runs unchanged on a JVM test and on Android. NOT thread-safe: call every method from one
 * thread (the Android layer uses a single-threaded dispatcher).
 */
class LevClient(
    private val pin: ByteArray,
    private val listener: LevListener,
    private val write: (ByteArray) -> Unit,
    private val maxFrame: Int = 255,
) {
    private enum class St { IDLE, AWAIT_WELCOME, AWAIT_SCHEMA, AWAIT_ACCEPT, READY, CLOSED }

    private var st = St.IDLE
    private val splitter = FrameSplitter()
    private var chk = Checksum.XOR8
    private var seq = 0
    private var lastTx = 0L
    private var startedAt = 0L
    private var hbMs = 200

    var welcome: WelcomeInfo? = null
        private set
    var schema: Schema? = null
        private set
    private var pending: Schema? = null
    private var initialSchema = true
    private val schemaBlob = java.io.ByteArrayOutputStream()
    private var schemaSeen = false

    /** Latest known value of every control (from STATE frames and our own events). */
    val values = HashMap<Int, Value>()
    private val held = HashSet<Int>()

    // At most one ACK_REQ frame outstanding (PROTOCOL.md 4.5); others wait their turn.
    private class Out(val frame: Frame) { var sentAt = 0L; var tries = 0 }
    private var outstanding: Out? = null
    private val queue = ArrayDeque<Frame>()

    val isReady get() = st == St.READY
    val isOpen get() = st != St.IDLE && st != St.CLOSED

    companion object {
        const val ACK_TIMEOUT_MS = 200L
        const val MAX_RETRIES = 3
        const val WELCOME_TIMEOUT_MS = 5000L
    }

    // ------------------------------------------------------------------ control
    fun start(now: Long) {
        check(st == St.IDLE) { "already started" }
        st = St.AWAIT_WELCOME
        startedAt = now
        val hello = ByteBuffer.allocate(9 + pin.size).order(ByteOrder.LITTLE_ENDIAN)
            .put('L'.code.toByte()).put('E'.code.toByte()).put('V'.code.toByte())
            .put(1).put(0).putShort(maxFrame.toShort()).put(Checksum.XOR8.toByte()).put(pin.size.toByte())
            .put(pin).array()
        sendNow(Frame(MsgType.HELLO, nextSeq(), hello, chk = Checksum.XOR8), now)
    }

    fun acceptSchema(now: Long) = answerSchema(true, now)
    fun rejectSchema(now: Long) = answerSchema(false, now)

    private fun answerSchema(accept: Boolean, now: Long) {
        val s = pending ?: return
        pending = null
        val body = byteArrayOf(s.rev.toByte(), (s.rev shr 8).toByte(), if (accept) 1 else 0)
        sendAcked(MsgType.SCHEMA_RESP, body, now)
        if (accept) {
            schema = s
            values.clear()
            held.clear()
            st = St.READY
        } else {
            // Rejecting a schema ends the session; the user may reconnect (PROTOCOL.md 7.6)
            close(CloseReason.USER)
        }
    }

    /**
     * Operate a control. [final] is true for discrete changes and the last value of a drag, which
     * are acknowledged and retransmitted; false for intermediate drag values (latest wins).
     */
    fun sendEvent(id: Int, value: Value, now: Long, final: Boolean = true) {
        val spec = schema?.find(id) ?: throw ProtocolException("unknown control $id")
        if (st != St.READY) return
        val body = ByteArrayBuilder().varint(id).bytes(ValueCodec.encode(spec, value)).build()
        if (spec.isDeadman) {
            if (spec.isAtRest(value)) held.remove(id) else held.add(id)
        }
        values[id] = value
        val mustAck = final || spec.type == ControlType.BUTTON || spec.type == ControlType.HOLD_BUTTON ||
            spec.type == ControlType.TOGGLE || spec.type == ControlType.DPAD
        if (mustAck) sendAcked(MsgType.EVENT, body, now) else sendNow(Frame(MsgType.EVENT, nextSeq(), body, chk = chk), now)
    }

    /** Broadcast mode (interval 0) or poll mode (>= 20 ms). */
    fun setPollInterval(ms: Int, now: Long) {
        val body = byteArrayOf(if (ms > 0) 1 else 0, ms.toByte(), (ms shr 8).toByte())
        sendAcked(MsgType.SET_MODE, body, now)
    }

    /** Ask for a full snapshot (used in poll mode). */
    fun poll(now: Long) = sendNow(Frame(MsgType.POLL, nextSeq(), chk = chk), now)

    fun requestSchema(now: Long) = sendNow(Frame(MsgType.SCHEMA_REQ, nextSeq(), chk = chk), now)

    fun bye(now: Long) {
        if (!isOpen) return
        sendNow(Frame(MsgType.BYE, nextSeq(), byteArrayOf(0), chk = chk), now)
        close(CloseReason.USER)
    }

    /** The transport dropped. */
    fun linkLost() {
        if (isOpen) close(CloseReason.LINK_LOST)
    }

    // ------------------------------------------------------------------ time
    fun tick(now: Long) {
        if (!isOpen) return
        if (st == St.AWAIT_WELCOME && now - startedAt > WELCOME_TIMEOUT_MS) {
            close(CloseReason.TIMEOUT)
            return
        }
        val o = outstanding
        if (o != null && now - o.sentAt >= ACK_TIMEOUT_MS) {
            if (o.tries >= MAX_RETRIES) { // the first send and 3 retries all went unanswered
                close(CloseReason.LINK_LOST)
                return
            }
            o.tries++
            o.sentAt = now
            raw(o.frame, now) // same SEQ: the board re-ACKs a duplicate without re-running it
        }
        if (st == St.READY && held.isNotEmpty() && now - lastTx >= hbMs * 4 / 5) {
            sendNow(Frame(MsgType.HEARTBEAT, nextSeq(), chk = chk), now)
        }
    }

    // ------------------------------------------------------------------ receive
    fun onBytes(data: ByteArray, now: Long) {
        for (b in data) {
            val payload = splitter.feed(b) ?: continue
            val f = try { FrameCodec.parsePayload(payload) } catch (e: ProtocolException) { continue }
            if (!isOpen) return
            handle(f, now)
        }
    }

    private fun handle(f: Frame, now: Long) {
        when (f.type) {
            MsgType.WELCOME -> onWelcome(f, now)
            MsgType.SCHEMA -> onSchemaChunk(f)
            MsgType.STATE -> onState(f)
            MsgType.ACK -> onAck(f, now)
            MsgType.ERROR -> listener.onBoardError(if (f.body.isNotEmpty()) f.body[0].toInt() and 0xFF else -1)
            MsgType.BYE -> close(CloseReason.BOARD_ENDED)
            MsgType.HEARTBEAT, MsgType.LOG_PERM, MsgType.TIME_RESP -> Unit
            else -> Unit // unknown types are ignored (forward compatibility)
        }
        if (f.ackReq && isOpen && f.type != MsgType.ACK) {
            sendNow(Frame(MsgType.ACK, nextSeq(), byteArrayOf(f.seq.toByte(), 0), chk = chk), now)
        }
    }

    private fun onWelcome(f: Frame, now: Long) {
        if (st != St.AWAIT_WELCOME) return
        val b = f.body
        if (b.isEmpty()) { close(CloseReason.PROTOCOL_ERROR); return }
        val status = b[0].toInt() and 0xFF
        if (status != Status.OK) {
            val retry = if (b.size >= 5) ByteBuffer.wrap(b, 3, 2).order(ByteOrder.LITTLE_ENDIAN).short.toInt() and 0xFFFF else 0
            listener.onRefused(status, retry)
            close(CloseReason.REFUSED)
            return
        }
        try {
            val bb = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN)
            bb.get()
            val maj = bb.get().toInt() and 0xFF
            val min = bb.get().toInt() and 0xFF
            val mf = bb.short.toInt() and 0xFFFF
            val cm = bb.get().toInt() and 0xFF
            val hb = bb.short.toInt() and 0xFFFF
            val misses = bb.get().toInt() and 0xFF
            val caps = bb.short.toInt() and 0xFFFF
            val ms = bb.int.toLong() and 0xFFFFFFFFL
            val uid = ByteArray(bb.get().toInt() and 0xFF).also { bb.get(it) }
            val fw = String(ByteArray(bb.get().toInt() and 0xFF).also { bb.get(it) }, Charsets.UTF_8)
            val name = String(ByteArray(bb.get().toInt() and 0xFF).also { bb.get(it) }, Charsets.UTF_8)
            val rev = bb.short.toInt() and 0xFFFF
            chk = cm
            hbMs = if (hb > 0) hb else 200
            val info = WelcomeInfo(maj, min, mf, cm, hbMs, misses, caps, ms, uid, fw, name, rev)
            welcome = info
            st = St.AWAIT_SCHEMA
            schemaBlob.reset()
            schemaSeen = false
            listener.onWelcome(info)
        } catch (e: java.nio.BufferUnderflowException) {
            close(CloseReason.PROTOCOL_ERROR)
        }
    }

    private fun onSchemaChunk(f: Frame) {
        if (st != St.AWAIT_SCHEMA && st != St.READY) return
        if (f.body.isEmpty()) return
        val idx = f.body[0].toInt() and 0xFF
        if (idx == 0) schemaBlob.reset()
        schemaBlob.write(f.body, 1, f.body.size - 1)
        if (f.more) return
        val s = try { SchemaParser.parse(schemaBlob.toByteArray()) } catch (e: ProtocolException) {
            close(CloseReason.PROTOCOL_ERROR)
            return
        }
        initialSchema = st == St.AWAIT_SCHEMA
        pending = s
        st = if (initialSchema) St.AWAIT_ACCEPT else St.READY
        listener.onSchema(s, initialSchema)
    }

    private fun onState(f: Frame) {
        val s = schema ?: pending ?: return
        val changes = LinkedHashMap<Int, Value>()
        val bb = ByteBuffer.wrap(f.body).order(ByteOrder.LITTLE_ENDIAN)
        try {
            while (bb.hasRemaining()) {
                val a = bb.get().toInt() and 0xFF
                val id = if (a < 0x80) a else (a and 0x7F) or ((bb.get().toInt() and 0xFF) shl 7)
                val spec = s.find(id) ?: break // size unknown: cannot skip
                if (spec.valueLen == 255) break
                val raw = ByteArray(spec.valueLen)
                bb.get(raw)
                changes[id] = ValueCodec.decode(spec, raw)
            }
        } catch (e: java.nio.BufferUnderflowException) {
            // truncated entry: keep what was decoded
        }
        if (schema != null) values.putAll(changes)
        if (changes.isNotEmpty()) listener.onState(changes)
    }

    private fun onAck(f: Frame, now: Long) {
        if (f.body.size < 2) return
        val ref = f.body[0].toInt() and 0xFF
        val status = f.body[1].toInt() and 0xFF
        val o = outstanding
        if (o != null && o.frame.seq == ref) {
            outstanding = null
            listener.onAck(ref, status)
            val next = queue.removeFirstOrNull()
            if (next != null) transmitAcked(next, now)
        }
    }

    // ------------------------------------------------------------------ send helpers
    private fun nextSeq(): Int { val s = seq; seq = (seq + 1) and 0xFF; return s }

    private fun raw(f: Frame, now: Long) {
        write(FrameCodec.toWire(f))
        lastTx = now
    }

    private fun sendNow(f: Frame, now: Long) = raw(f, now)

    private fun sendAcked(type: Int, body: ByteArray, now: Long) {
        val f = Frame(type, nextSeq(), body, ackReq = true, chk = chk)
        if (outstanding != null) queue.addLast(f) else transmitAcked(f, now)
    }

    private fun transmitAcked(f: Frame, now: Long) {
        val o = Out(f)
        o.sentAt = now
        outstanding = o
        raw(f, now)
    }

    private fun close(reason: CloseReason) {
        if (st == St.CLOSED) return
        st = St.CLOSED
        outstanding = null
        queue.clear()
        held.clear()
        listener.onClosed(reason)
    }
}

internal class ByteArrayBuilder {
    private val o = java.io.ByteArrayOutputStream()
    fun varint(n: Int): ByteArrayBuilder {
        if (n < 0x80) o.write(n) else { o.write((n and 0x7F) or 0x80); o.write(n shr 7) }
        return this
    }
    fun bytes(b: ByteArray): ByteArrayBuilder { o.write(b); return this }
    fun build(): ByteArray = o.toByteArray()
}
