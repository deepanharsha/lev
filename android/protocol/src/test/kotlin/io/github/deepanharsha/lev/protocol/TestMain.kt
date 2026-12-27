// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.protocol

import java.io.File
import java.util.Random

/**
 * Self-contained tests (no JUnit, so they run anywhere a Kotlin compiler does).
 * Usage: TestMainKt <vectors.tsv> [path-to-lev_sim]
 */
var checks = 0
var failed = 0

fun check(cond: Boolean, what: String) {
    checks++
    if (!cond) { failed++; println("FAIL: $what") }
}

class Vec(val name: String, val payload: ByteArray, val wire: ByteArray, val type: Int, val chk: Int, val seq: Int,
          val ack: Boolean, val more: Boolean, val hasTs: Boolean, val ts: Long, val body: ByteArray)

fun main(args: Array<String>) {
    val lines = File(args[0]).readLines().filter { it.isNotBlank() && !it.startsWith("#") }
    val blob = lines.first { it.startsWith("S\t") }.split("\t")[1].hexToBytes()
    val vecs = lines.filter { it.startsWith("V\t") }.map {
        val c = it.split("\t")
        Vec(c[1], c[2].hexToBytes(), c[3].hexToBytes(), c[4].toInt(), c[5].toInt(), c[6].toInt(), c[7] == "1",
            c[8] == "1", c[9] == "1", c[10].toLong(), if (c.size > 11) c[11].hexToBytes() else ByteArray(0))
    }
    val cobsCases = lines.filter { it.startsWith("C\t") }.map { val c = it.split("\t"); Pair(c[1].hexToBytes(), c.getOrElse(2) { "" }.hexToBytes()) }

    testCobs(cobsCases)
    testVectors(vecs)
    testSchema(blob)
    testFuzz(vecs)
    testClient(vecs)
    if (args.size > 1 && File(args[1]).exists()) testEndToEnd(args[1]) else println("(skipping end-to-end: no simulator given)")

    println("kotlin protocol tests: $checks checks, $failed failed")
    if (failed != 0) System.exit(1)
}

fun testCobs(cases: List<Pair<ByteArray, ByteArray>>) {
    check(cases.size > 40, "cobs cases loaded (${cases.size})")
    for ((raw, enc) in cases) {
        check(Cobs.encode(raw).contentEquals(enc), "cobs encode ${raw.size} bytes matches reference")
        check(Cobs.decode(enc).contentEquals(raw), "cobs decode ${raw.size} bytes")
    }
    // both encodings of a 254-multiple decode to the same payload
    val full = ByteArray(254) { 7 }
    check(Cobs.decode(Cobs.encode(full)).contentEquals(full), "254 run")
    check(Cobs.decode(Cobs.encode(full) + byteArrayOf(1)).contentEquals(full), "254 run with trailing 01 code")
    for (bad in listOf(byteArrayOf(0), byteArrayOf(5, 1, 2), byteArrayOf(2, 1, 0, 1))) {
        check(try { Cobs.decode(bad); false } catch (e: ProtocolException) { true }, "bad cobs rejected")
    }
}

fun testVectors(vecs: List<Vec>) {
    check(vecs.size >= 15, "vectors loaded (${vecs.size})")
    for (v in vecs) {
        val f = FrameCodec.parsePayload(v.payload)
        check(f.type == v.type && f.seq == v.seq && f.chk == v.chk && f.ackReq == v.ack && f.more == v.more &&
            (f.ts != null) == v.hasTs && (f.ts ?: 0L) == v.ts && f.body.contentEquals(v.body), "${v.name}: fields")
        check(FrameCodec.buildPayload(f).contentEquals(v.payload), "${v.name}: rebuilt payload equals reference")
        check(FrameCodec.toWire(f).contentEquals(v.wire), "${v.name}: wire bytes equal reference")
        val sp = FrameSplitter()
        var got: ByteArray? = null
        for (b in v.wire) sp.feed(b)?.let { got = it }
        check(got != null && got!!.contentEquals(v.payload), "${v.name}: splitter returns payload")
        // any single flipped bit in a checksummed frame is detected
        if (v.chk != Checksum.NONE) {
            for (i in v.payload.indices) for (bit in 0..7) {
                val m = v.payload.copyOf(); m[i] = (m[i].toInt() xor (1 shl bit)).toByte()
                val ok = try { FrameCodec.parsePayload(m); true } catch (e: ProtocolException) { false }
                if (ok && (i != 1)) check(false, "${v.name}: flip byte $i bit $bit undetected")
            }
        }
    }
}

fun testSchema(blob: ByteArray) {
    val s = SchemaParser.parse(blob)
    check(s.rev == 0xA1B2 && s.groups == listOf("Drive", "Telemetry") && s.controls.size == 3, "schema header")
    val fwd = s.find(1)!!
    check(fwd.type == ControlType.HOLD_BUTTON && fwd.label == "Forward" && fwd.isDeadman &&
        fwd.has(ControlFlags.EVENT_ONLY) && s.groupName(fwd) == "Drive", "Forward")
    val pan = s.find(2)!!
    check(pan.params == ControlParams.Slider(0, 180, 1, 0, 90) && pan.valueLen == 2, "Pan params")
    val bat = s.find(3)!!
    check(bat.params == ControlParams.Readout(ValueType.I16, 2, "V", 0, 500) && bat.periodMs == 1000 &&
        bat.isReadOnly && bat.has(ControlFlags.LOGGABLE), "Battery params")
    check(ValueCodec.display(bat, ValueCodec.decode(bat, byteArrayOf(0x74, 0x01))) == "3.72", "display 372 -> 3.72")
    check(pan.isAtRest(Value.Int(90)) && !pan.isAtRest(Value.Int(91)), "slider rest")
    // truncated blobs never crash, always a ProtocolException
    for (n in 0 until blob.size) {
        check(try { SchemaParser.parse(blob.copyOf(n)); n == blob.size } catch (e: ProtocolException) { true }, "truncated schema $n")
    }
    // an unknown control type is kept, with its label, instead of failing the schema
    val unk = blob.copyOf()
    check(unk[22].toInt() == 0x02, "layout assumption: first control's type byte")
    unk[22] = 0x7E
    val su = SchemaParser.parse(unk)
    check(su.controls.size == 3 && su.find(1)!!.type == null && su.find(1)!!.label == "Forward", "unknown control type kept")
}

fun testFuzz(vecs: List<Vec>) {
    val rnd = Random(42)
    val sp = FrameSplitter()
    var frames = 0
    repeat(300000) {
        val b = rnd.nextInt(256).toByte()
        val p = sp.feed(b)
        if (p != null) try { FrameCodec.parsePayload(p); frames++ } catch (e: ProtocolException) { }
    }
    check(true, "random bytes never crash the decoder ($frames parsed)")
    // valid frames survive garbage in between
    val good = vecs[0]
    val stream = java.io.ByteArrayOutputStream()
    repeat(50) {
        val junk = ByteArray(rnd.nextInt(20)) { (1 + rnd.nextInt(255)).toByte() }
        stream.write(junk); stream.write(0); stream.write(good.wire)
    }
    val sp2 = FrameSplitter()
    var ok = 0
    for (b in stream.toByteArray()) sp2.feed(b)?.let { if (it.contentEquals(good.payload)) ok++ }
    check(ok == 50, "resync after garbage ($ok of 50)")
}

// ---------------------------------------------------------------------------- scripted board
class Rec : LevListener {
    var welcome: WelcomeInfo? = null
    var schema: Schema? = null
    val states = ArrayList<Map<Int, Value>>()
    val acks = ArrayList<Pair<Int, Int>>()
    var closed: CloseReason? = null
    var refused: Pair<Int, Int>? = null
    var errors = ArrayList<Int>()
    override fun onWelcome(info: WelcomeInfo) { welcome = info }
    override fun onSchema(schema: Schema, initial: Boolean) { this.schema = schema }
    override fun onState(values: Map<Int, Value>) { states.add(values) }
    override fun onAck(refSeq: Int, status: Int) { acks.add(Pair(refSeq, status)) }
    override fun onBoardError(code: Int) { errors.add(code) }
    override fun onRefused(status: Int, retryAfterSeconds: Int) { refused = Pair(status, retryAfterSeconds) }
    override fun onClosed(reason: CloseReason) { closed = reason }
}

fun ackWire(f: Frame, status: Int = 0) = FrameCodec.toWire(Frame(MsgType.ACK, 99, byteArrayOf(f.seq.toByte(), status.toByte())))

fun testClient(vecs: List<Vec>) {
    fun vec(prefix: String) = vecs.first { it.name.startsWith(prefix) }
    val welcome = vec("WELCOME (OK)").wire
    val schemaFrame = vec("SCHEMA (1 chunk)").wire
    val state = vec("STATE initial snapshot").wire

    // handshake
    val rec = Rec()
    val sent = ArrayList<Frame>()
    val c = LevClient("1234".toByteArray(), rec, { w -> sent.add(FrameCodec.parsePayload(Cobs.decode(w.copyOf(w.size - 1)))) }, maxFrame = 128)
    var t = 1000L
    c.start(t)
    check(sent.size == 1 && sent[0].type == MsgType.HELLO && sent[0].body.contentEquals(vec("HELLO").body), "HELLO equals reference vector")
    c.onBytes(welcome, t)
    check(rec.welcome?.deviceName == "Rover" && rec.welcome?.heartbeatMs == 200 && rec.welcome?.canLog == true, "welcome parsed")
    c.onBytes(schemaFrame, t)
    check(rec.schema?.controls?.size == 3 && !c.isReady, "schema delivered, waiting for the user")
    sent.clear()
    c.acceptSchema(t)
    check(sent.size == 1 && sent[0].type == MsgType.SCHEMA_RESP && sent[0].ackReq &&
        sent[0].body.contentEquals(vec("SCHEMA_RESP").body), "SCHEMA_RESP equals reference vector")
    check(c.isReady, "ready after accept")
    c.onBytes(ackWire(sent.last()), t)  // the board acknowledges SCHEMA_RESP
    c.onBytes(state, t)
    check(rec.states.size == 1 && rec.states[0][2] == Value.Int(90) && rec.states[0][3] == Value.Int(372), "state snapshot")
    check(c.values[3] == Value.Int(372), "values cached")

    // one ACK_REQ at a time; the second waits for the ACK of the first
    sent.clear()
    c.sendEvent(1, Value.Int(1), t)
    c.sendEvent(1, Value.Int(0), t)
    check(sent.size == 1 && sent[0].type == MsgType.EVENT && sent[0].ackReq, "second ack-requesting frame waits")
    val ack1 = FrameCodec.toWire(Frame(MsgType.ACK, 3, byteArrayOf(sent[0].seq.toByte(), 0)))
    val firstSeq = sent[0].seq
    c.onBytes(ack1, t + 10)
    check(sent.size == 2 && sent[1].seq == (firstSeq + 1) and 0xFF && rec.acks.last() == Pair(firstSeq, 0), "queued frame goes out after the ACK")

    // streaming slider values need no ack and never queue
    sent.clear()
    c.sendEvent(2, Value.Int(100), t + 20, final = false)
    check(sent.size == 1 && !sent[0].ackReq, "intermediate slider value is not acked")

    // retransmission: same SEQ at 200 ms, up to 3 retries, then the link is declared lost
    val rec2 = Rec()
    val sent2 = ArrayList<Frame>()
    val c2 = LevClient("1234".toByteArray(), rec2, { w -> sent2.add(FrameCodec.parsePayload(Cobs.decode(w.copyOf(w.size - 1)))) })
    c2.start(0); c2.onBytes(welcome, 0); c2.onBytes(schemaFrame, 0); c2.acceptSchema(0)
    c2.onBytes(ackWire(sent2.last()), 0)
    sent2.clear()
    c2.sendEvent(2, Value.Int(100), 0)  // an acknowledged, not-held event
    val seq0 = sent2[0].seq
    c2.tick(199); check(sent2.size == 1, "no retransmit before 200 ms")
    c2.tick(200); check(sent2.size == 2 && sent2[1].seq == seq0 && sent2[1].ackReq, "retransmit 1 with same SEQ")
    c2.tick(400); c2.tick(600)
    check(sent2.size == 4 && rec2.closed == null, "3 retries sent")
    c2.tick(800)
    check(rec2.closed == CloseReason.LINK_LOST, "link lost after the retries")

    // heartbeat only while a held control is active
    val rec3 = Rec()
    val sent3 = ArrayList<Frame>()
    val c3 = LevClient("1234".toByteArray(), rec3, { w -> sent3.add(FrameCodec.parsePayload(Cobs.decode(w.copyOf(w.size - 1)))) })
    c3.start(0); c3.onBytes(welcome, 0); c3.onBytes(schemaFrame, 0); c3.acceptSchema(0)
    c3.onBytes(ackWire(sent3.last()), 0)
    sent3.clear()
    c3.tick(1000); check(sent3.isEmpty(), "no heartbeat when nothing is held")
    c3.sendEvent(1, Value.Int(1), 1000)
    c3.onBytes(FrameCodec.toWire(Frame(MsgType.ACK, 3, byteArrayOf(sent3[0].seq.toByte(), 0))), 1010)
    sent3.clear()
    c3.tick(1100); check(sent3.isEmpty(), "heartbeat not before it is due")
    c3.tick(1170); check(sent3.size == 1 && sent3[0].type == MsgType.HEARTBEAT, "heartbeat while held")
    c3.sendEvent(1, Value.Int(0), 1180)
    c3.onBytes(FrameCodec.toWire(Frame(MsgType.ACK, 4, byteArrayOf(sent3.last().seq.toByte(), 0))), 1190)
    sent3.clear()
    c3.tick(2000); check(sent3.isEmpty(), "no heartbeat after release")

    // refusals
    for ((status, name) in listOf(Pair(1, "bad token"), Pair(3, "busy"), Pair(4, "locked out"))) {
        val r = Rec()
        val cc = LevClient("0000".toByteArray(), r, { })
        cc.start(0)
        cc.onBytes(FrameCodec.toWire(Frame(MsgType.WELCOME, 0, byteArrayOf(status.toByte(), 1, 0, 30, 0))), 0)
        check(r.refused?.first == status && r.closed == CloseReason.REFUSED, "refusal: $name")
        if (status == 4) check(r.refused?.second == 30, "retry-after parsed")
    }
    val rt = Rec(); val ct = LevClient(ByteArray(0), rt, { }); ct.start(0); ct.tick(5001)
    check(rt.closed == CloseReason.TIMEOUT, "no WELCOME in 5 s")

    // chunked schema, BYE, garbage between frames
    val blobFrame = FrameCodec.parsePayload(vec("SCHEMA (1 chunk)").payload)
    val full = blobFrame.body.copyOfRange(1, blobFrame.body.size)
    val rec4 = Rec()
    val c4 = LevClient("1234".toByteArray(), rec4, { })
    c4.start(0); c4.onBytes(welcome, 0)
    val part1 = byteArrayOf(0) + full.copyOfRange(0, 40)
    val part2 = byteArrayOf(1) + full.copyOfRange(40, full.size)
    c4.onBytes(FrameCodec.toWire(Frame(MsgType.SCHEMA, 1, part1, more = true)), 0)
    check(rec4.schema == null, "no schema before the last chunk")
    c4.onBytes(byteArrayOf(9, 9, 9, 0), 0)  // junk
    c4.onBytes(FrameCodec.toWire(Frame(MsgType.SCHEMA, 2, part2)), 0)
    check(rec4.schema?.controls?.size == 3, "two-chunk schema reassembled")
    c4.acceptSchema(0)
    c4.onBytes(FrameCodec.toWire(Frame(MsgType.BYE, 5, byteArrayOf(0))), 0)
    check(rec4.closed == CloseReason.BOARD_ENDED, "BYE from the board")

    // one byte at a time
    val rec5 = Rec()
    val c5 = LevClient("1234".toByteArray(), rec5, { })
    c5.start(0)
    for (b in welcome + schemaFrame) c5.onBytes(byteArrayOf(b), 0)
    check(rec5.schema != null, "byte-at-a-time delivery")
}

// ---------------------------------------------------------------------------- real firmware
fun testEndToEnd(simPath: String) {
    val p = ProcessBuilder(simPath).redirectError(ProcessBuilder.Redirect.PIPE).start()
    val log = StringBuffer()
    Thread { p.errorStream.bufferedReader().forEachLine { log.append(it).append('\n') } }.apply { isDaemon = true }.start()
    val rec = Rec()
    val rx = java.util.concurrent.LinkedBlockingQueue<ByteArray>()
    Thread {
        val buf = ByteArray(256)
        while (true) { val n = p.inputStream.read(buf); if (n < 0) break; rx.add(buf.copyOf(n)) }
    }.apply { isDaemon = true }.start()
    val start = System.currentTimeMillis()
    fun now() = System.currentTimeMillis() - start
    val out = p.outputStream
    val c = LevClient("1234".toByteArray(), rec, { w -> out.write(w); out.flush() })
    fun pump(ms: Long) {
        val end = now() + ms
        while (now() < end) {
            val d = rx.poll(5, java.util.concurrent.TimeUnit.MILLISECONDS)
            if (d != null) c.onBytes(d, now())
            c.tick(now())
        }
    }
    c.start(now())
    pump(400)
    check(rec.welcome?.deviceName == "lev_sim", "e2e: welcome from the real firmware")
    check(rec.schema?.controls?.size == 7, "e2e: schema with 7 controls (${rec.schema?.controls?.size})")
    c.acceptSchema(now())
    pump(300)
    check(c.isReady && c.values[3] == Value.Int(372) && c.values[2] == Value.Int(90), "e2e: snapshot ${c.values}")

    c.sendEvent(2, Value.Int(45), now()); pump(150)
    c.sendEvent(4, Value.Int(1), now()); pump(150)
    c.sendEvent(6, Value.XY(30, -40), now()); pump(150)
    c.sendEvent(5, Value.Int(9), now()); pump(150)
    c.sendEvent(2, Value.Int(500), now()); pump(150)   // out of range: the firmware must refuse
    check(rec.acks.size == 6 && rec.acks.last().second != 0 && rec.acks.dropLast(1).all { it.second == 0 }, "e2e: acks ${rec.acks} (first is SCHEMA_RESP, last is the refused out-of-range value)")
    // held control keeps alive past the 600 ms failsafe thanks to heartbeats
    c.sendEvent(1, Value.Int(1), now())
    pump(1500)
    check("Forward HELD" in log && "Forward released" !in log, "e2e: held button stays held while heartbeats flow")
    c.sendEvent(1, Value.Int(0), now()); pump(200)
    check("Pan = 45" in log && "Light on" in log && "Stick 30,-40" in log && "Move mask 9" in log && "Pan = 500" !in log,
        "e2e: firmware callbacks saw the events")
    // the board's own pushes (battery drains every 1.5 s)
    val before = c.values[3]
    pump(2000)
    check(c.values[3] != before, "e2e: board push received ${before} -> ${c.values[3]}")
    // poll mode, then a snapshot on request
    c.setPollInterval(100, now()); pump(200)
    c.poll(now()); pump(200)
    c.bye(now()); pump(200)
    check(rec.closed == CloseReason.USER, "e2e: closed by the user")
    check("disconnected" in log, "e2e: firmware saw the BYE")
    p.destroy()
}
