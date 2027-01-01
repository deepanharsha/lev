// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.core

import io.github.deepanharsha.lev.protocol.*
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * A simulated board for "demo mode": it speaks real LEVP, so the app's whole stack (framing,
 * handshake, schema prompt, controls, pushes, failsafe) runs with no hardware. The Play Store
 * reviewer and a first-time user can try the app without an ESP32.
 *
 * It serves the same rover schema as the firmware simulator ([ROVER_SCHEMA_HEX]); a test runs the
 * real simulator and compares the bytes, so the two cannot drift apart silently.
 *
 * Not a full firmware: the logging, timestamp and TIME_REQ features are not simulated.
 */
class DemoBoard(
    /** Empty accepts any PIN (demo mode needs no typing); otherwise must match. */
    private val token: String = "",
    private val deviceName: String = "Demo Rover",
    private val clock: () -> Long = System::currentTimeMillis,
) : Transport {
    companion object {
        /** The firmware simulator's rover schema (tools/lev_sim.cpp), captured from the real firmware. A test compares. */
        const val ROVER_SCHEMA_HEX =
            "0162de020544726976650954656c656d65747279070102500107466f7277617264010400000000020400010350616e020d0000b4000100005a000000000003070302074261747465727902100102015600000000f4010000e803000004030000054c6967687401040000000005051000044d6f7665010504000000000606180005537469636b04076400020000000007041800055374656572020da6ff5a00010000000000000000"
        const val HB_MS = 200
        const val HB_MISSES = 3
        const val MAX_FRAME = 255
    }

    override val name = "Demo"

    private var listener: TransportListener? = null
    private var opened = false
    private var notifiedOpen = false
    private var closed = false

    // Bytes waiting to be handed to the phone, delivered by tick().
    private val outbox = ArrayDeque<ByteArray>()
    private val splitter = FrameSplitter()

    private var blob = ROVER_SCHEMA_HEX.hexToBytes()
    private var schema = SchemaParser.parse(blob)
    private val values = HashMap<Int, Value>()

    private enum class Phase { WAIT_HELLO, WAIT_RESP, LIVE }
    private var phase = Phase.WAIT_HELLO
    private var txSeq = 0
    private var chk = Checksum.XOR8
    private var peerMaxFrame = 128
    private var lastRx = 0L
    private var pollMode = false

    // Re-ACK duplicates without running them again (PROTOCOL.md 4.5).
    private var lastAckSeq = -1
    private var lastAckStatus = 0

    private var lastBattery = 0L
    private var lastPush = 0L
    private var closeAfterFlush = false

    /** Test hook: swallow the next N frames the board would send (simulates a lossy link). */
    var dropNextOutgoing = 0

    /** Frames the board executed: used by tests to prove retransmits are not run twice. */
    var eventsApplied = 0
        private set

    init { resetValues() }

    /** The board's current value of a control (for tests and the demo UI), or null. */
    fun current(id: Int): Value? = values[id]

    private fun resetValues() {
        values.clear()
        for (c in schema.controls) {
            if (c.has(ControlFlags.EVENT_ONLY)) continue
            values[c.id] = when (val p = c.params) {
                is ControlParams.Slider -> Value.Int(p.rest)
                is ControlParams.Joystick -> Value.XY(0, 0)
                is ControlParams.Readout -> Value.Int(if (p.max > p.min) 400.coerceIn(p.min, p.max) else 0)
                else -> Value.Int(0)
            }
        }
    }

    // ------------------------------------------------------------------ Transport
    override fun open(listener: TransportListener) {
        check(!opened) { "already opened" }
        this.listener = listener
        opened = true
        lastRx = clock()
    }

    override fun send(data: ByteArray) {
        if (!opened || closed) return
        for (b in data) {
            val payload = splitter.feed(b) ?: continue
            val f = try { FrameCodec.parsePayload(payload) } catch (e: ProtocolException) { continue }
            lastRx = clock()
            handle(f)
        }
    }

    override fun close() {
        if (!opened || closed) return
        closed = true
        listener?.onClosed(null)
    }

    override fun tick(now: Long) {
        val l = listener ?: return
        if (closed) return
        if (!notifiedOpen) { notifiedOpen = true; l.onOpen() }
        if (phase == Phase.LIVE) {
            runBoardLogic(now)
        }
        while (outbox.isNotEmpty() && !closed) l.onBytes(outbox.removeFirst())
        if (closeAfterFlush && outbox.isEmpty() && !closed) { closed = true; l.onClosed(null) }
    }

    // ------------------------------------------------------------------ the fake firmware
    private fun runBoardLogic(now: Long) {
        // Heartbeat watchdog: only while a deadman control is held (PROTOCOL.md 10).
        val held = schema.controls.filter { it.isDeadman && values[it.id]?.let { v -> !it.isAtRest(v) } == true }
        if (held.isNotEmpty() && now - lastRx > HB_MS * HB_MISSES) {
            val released = LinkedHashMap<Int, Value>()
            for (c in held) released[c.id] = restValue(c).also { values[c.id] = it }
            pushState(released)
        }
        // The battery slowly drains.
        val bat = schema.controls.firstOrNull { it.type == ControlType.READOUT }
        if (bat != null) {
            if (lastBattery == 0L) { lastBattery = now; lastPush = now }
            if (now - lastBattery >= 1500) {
                lastBattery = now
                val v = (values[bat.id] as? Value.Int)?.v ?: 0
                values[bat.id] = Value.Int(if (v > 300) v - 1 else 400)
            }
            if (!pollMode && now - lastPush >= 1000) {
                lastPush = now
                pushState(mapOf(bat.id to values.getValue(bat.id)))
            }
        }
    }

    /** Make the board announce a changed schema (new revision), as a sketch that rebuilds it would. */
    fun pushSchema() {
        if (phase != Phase.LIVE) return
        val b = blob.copyOf()
        val rev = ((b[1].toInt() and 0xFF) or ((b[2].toInt() and 0xFF) shl 8)) + 1
        b[1] = rev.toByte(); b[2] = (rev shr 8).toByte()
        blob = b
        schema = SchemaParser.parse(blob)
        phase = Phase.WAIT_RESP
        sendSchema()
    }

    private fun restValue(c: ControlSpec): Value = when (val p = c.params) {
        is ControlParams.Slider -> Value.Int(p.rest)
        is ControlParams.Joystick -> Value.XY(0, 0)
        else -> Value.Int(0)
    }

    private fun handle(f: Frame) {
        if (phase != Phase.WAIT_HELLO && f.type != MsgType.HELLO && f.chk != chk) return // wrong checksum mode: drop
        if (f.ackReq && f.seq == lastAckSeq) { // duplicate of the frame we already ran
            emit(MsgType.ACK, byteArrayOf(f.seq.toByte(), lastAckStatus.toByte()))
            return
        }
        var status = Status.OK
        when (f.type) {
            MsgType.HELLO -> { onHello(f); return }
            MsgType.SCHEMA_RESP -> status = onSchemaResp(f)
            MsgType.EVENT -> status = if (phase == Phase.LIVE) onEvent(f.body) else 4
            MsgType.SET_MODE -> status = if (phase == Phase.LIVE) onSetMode(f.body) else 4
            MsgType.POLL -> if (phase == Phase.LIVE) pushState(values, all = true)
            MsgType.SCHEMA_REQ -> if (phase == Phase.LIVE) sendSchema()
            MsgType.BYE -> { closeAfterFlush = true; return }
            else -> Unit // HEARTBEAT (only refreshes lastRx), ACK, unknown
        }
        if (f.ackReq) {
            lastAckSeq = f.seq
            lastAckStatus = status
            emit(MsgType.ACK, byteArrayOf(f.seq.toByte(), status.toByte()))
        }
    }

    private fun onHello(f: Frame) {
        val b = f.body
        val ok = b.size >= 9 && b[0] == 'L'.code.toByte() && b[1] == 'E'.code.toByte() && b[2] == 'V'.code.toByte()
        if (!ok || phase != Phase.WAIT_HELLO) return
        val major = b[3].toInt() and 0xFF
        val maxFrame = ByteBuffer.wrap(b, 5, 2).order(ByteOrder.LITTLE_ENDIAN).short.toInt() and 0xFFFF
        val pinLen = b[8].toInt() and 0xFF
        val pin = if (b.size >= 9 + pinLen) String(b, 9, pinLen, Charsets.UTF_8) else ""
        val status = when {
            major != 1 -> Status.VERSION_UNSUPPORTED
            token.isNotEmpty() && pin != token -> Status.BAD_TOKEN
            else -> Status.OK
        }
        if (status != Status.OK) {
            emit(MsgType.WELCOME, byteArrayOf(status.toByte(), 1, 0, 0, 0), chkMode = Checksum.XOR8)
            closeAfterFlush = true
            return
        }
        peerMaxFrame = maxFrame.coerceIn(64, 1024)
        val out = ByteBuffer.allocate(64 + deviceName.length).order(ByteOrder.LITTLE_ENDIAN)
        out.put(0).put(1).put(0).putShort(MAX_FRAME.toShort()).put(Checksum.XOR8.toByte())
            .putShort(HB_MS.toShort()).put(HB_MISSES.toByte())
            .putShort(0x0B) // caps: logging, poll mode, schema push
            .putInt(clock().toInt())
            .put(6).put(byteArrayOf(0xDE.toByte(), 0x0D, 0x00, 0x00, 0x00, 0x01))
        val fw = "demo".toByteArray(); out.put(fw.size.toByte()).put(fw)
        val nm = deviceName.toByteArray(); out.put(nm.size.toByte()).put(nm)
        out.putShort(((blob[1].toInt() and 0xFF) or ((blob[2].toInt() and 0xFF) shl 8)).toShort())
        emit(MsgType.WELCOME, out.array().copyOf(out.position()), chkMode = Checksum.XOR8)
        chk = Checksum.XOR8
        phase = Phase.WAIT_RESP
        sendSchema()
    }

    private fun sendSchema() {
        val per = (peerMaxFrame.coerceAtMost(MAX_FRAME) - 5).coerceAtLeast(16)
        var off = 0
        var idx = 0
        while (off < blob.size) {
            val n = minOf(per, blob.size - off)
            val more = off + n < blob.size
            emit(MsgType.SCHEMA, byteArrayOf(idx.toByte()) + blob.copyOfRange(off, off + n), more = more)
            off += n
            idx++
        }
    }

    private fun onSchemaResp(f: Frame): Int {
        if (phase != Phase.WAIT_RESP || f.body.size < 3) return 4
        if (f.body[2].toInt() == 1) {
            phase = Phase.LIVE
            lastPush = 0
            pushState(values, all = true) // current values, not initial ones
        } else {
            closeAfterFlush = true
        }
        return Status.OK
    }

    private fun onEvent(body: ByteArray): Int {
        var worst = Status.OK
        val bb = ByteBuffer.wrap(body).order(ByteOrder.LITTLE_ENDIAN)
        try {
            while (bb.hasRemaining()) {
                val a = bb.get().toInt() and 0xFF
                val id = if (a < 0x80) a else (a and 0x7F) or ((bb.get().toInt() and 0xFF) shl 7)
                val spec = schema.find(id) ?: return 2 // size unknown: cannot continue
                val raw = ByteArray(spec.valueLen)
                bb.get(raw)
                if (spec.isReadOnly) { if (worst == Status.OK) worst = 6; continue }
                val v = ValueCodec.decode(spec, raw)
                if (!inRange(spec, v)) { if (worst == Status.OK) worst = 3; continue }
                values[id] = v
                eventsApplied++
            }
        } catch (e: java.nio.BufferUnderflowException) {
            return 1
        }
        return worst
    }

    private fun inRange(c: ControlSpec, v: Value): Boolean = when (val p = c.params) {
        is ControlParams.Slider -> v is Value.Int && v.v in p.min..p.max
        is ControlParams.Joystick -> v is Value.XY && Math.abs(v.x) <= p.range && Math.abs(v.y) <= p.range
        else -> v is Value.Int && (c.type != ControlType.TOGGLE && c.type != ControlType.HOLD_BUTTON &&
            c.type != ControlType.BUTTON || v.v in 0..1)
    }

    private fun onSetMode(b: ByteArray): Int {
        if (b.size < 3) return 1
        val interval = (b[1].toInt() and 0xFF) or ((b[2].toInt() and 0xFF) shl 8)
        return if (b[0].toInt() == 1) {
            if (interval < 20) 7 else { pollMode = true; Status.OK }
        } else { pollMode = false; Status.OK }
    }

    // ------------------------------------------------------------------ sending
    private fun pushState(entries: Map<Int, Value>, all: Boolean = false) {
        val budget = peerMaxFrame.coerceAtMost(MAX_FRAME) - 5
        var cur = java.io.ByteArrayOutputStream()
        for ((id, v) in entries) {
            val spec = schema.find(id) ?: continue
            if (all && spec.has(ControlFlags.EVENT_ONLY)) continue
            val e = java.io.ByteArrayOutputStream()
            if (id < 0x80) e.write(id) else { e.write((id and 0x7F) or 0x80); e.write(id shr 7) }
            e.write(encodeValue(spec, v))
            if (cur.size() + e.size() > budget && cur.size() > 0) { emit(MsgType.STATE, cur.toByteArray()); cur = java.io.ByteArrayOutputStream() }
            cur.write(e.toByteArray())
        }
        if (cur.size() > 0) emit(MsgType.STATE, cur.toByteArray())
    }

    private fun encodeValue(c: ControlSpec, v: Value): ByteArray {
        val bb = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
        val p = c.params
        when {
            v is Value.XY -> bb.putShort(v.x.toShort()).putShort(v.y.toShort())
            v is Value.Real -> bb.putFloat(v.f)
            v is Value.Int && p is ControlParams.Slider -> bb.putShort(v.v.toShort())
            v is Value.Int && p is ControlParams.Readout ->
                when (p.vtype) { ValueType.I16 -> bb.putShort(v.v.toShort()); ValueType.I32 -> bb.putInt(v.v); else -> bb.put(v.v.toByte()) }
            v is Value.Int -> bb.put(v.v.toByte())
        }
        return bb.array().copyOf(bb.position())
    }

    private fun emit(type: Int, body: ByteArray, more: Boolean = false, chkMode: Int = chk) {
        val f = Frame(type, txSeq, body, more = more, chk = chkMode)
        txSeq = (txSeq + 1) and 0xFF
        if (dropNextOutgoing > 0) { dropNextOutgoing--; return }
        outbox.addLast(FrameCodec.toWire(f))
    }
}
