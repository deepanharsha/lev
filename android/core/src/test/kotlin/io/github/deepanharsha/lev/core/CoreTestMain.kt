// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.core

import io.github.deepanharsha.lev.protocol.*
import java.io.File

/** Usage: CoreTestMainKt <vectors.tsv> [path-to-lev_sim] */
var checks = 0
var failed = 0

fun check(cond: Boolean, what: String) {
    checks++
    if (!cond) { failed++; println("FAIL: $what") }
}

/** Drives a controller and a demo board on a fake clock. */
class Rig(token: String = "", pin: String = "") {
    var t = 1000L
    val board = DemoBoard(token, clock = { t })
    val states = ArrayList<UiState>()
    val ctrl = SessionController(pin, { t }, { states.add(it) })
    val st get() = ctrl.state

    fun run(ms: Int) { repeat(ms / 20) { t += 20; ctrl.tick() } }
    fun connectToConfirm(): Rig { ctrl.connect(board); run(200); return this }
    fun connectLive(): Rig { connectToConfirm(); ctrl.accept(); run(100); return this }
}

fun main(args: Array<String>) {
    testBoardMatchesVector(args[0])
    if (args.size > 1 && File(args[1]).exists()) testSchemaMatchesRealFirmware(args[1]) else println("(skipping firmware schema comparison: no simulator given)")
    testBoardRaw()
    testHappyPath()
    testWrongPin()
    testRetransmit()
    testHeartbeatAndFailsafe()
    testSchemaPush()
    testBatteryAndPoll()
    testRelease()
    testLinkLoss()
    println("core tests: $checks checks, $failed failed")
    if (failed != 0) System.exit(1)
}

fun testBoardMatchesVector(tsv: String) {
    // The reference vector is a smaller rover (3 controls); the demo rover is the firmware simulator's (7).
    val s = SchemaParser.parse(DemoBoard.ROVER_SCHEMA_HEX.hexToBytes())
    check(s.controls.size == 7, "7 controls")
    check(s.controls.map { it.label } == listOf("Forward", "Pan", "Battery", "Light", "Move", "Stick", "Steer"), "labels")
    check(s.controls.map { it.type } == listOf(ControlType.HOLD_BUTTON, ControlType.SLIDER, ControlType.READOUT,
        ControlType.TOGGLE, ControlType.DPAD, ControlType.JOYSTICK, ControlType.SLIDER), "types")
    val ref = SchemaParser.parse(File(tsv).readLines().first { it.startsWith("S\t") }.split("\t")[1].hexToBytes())
    for (c in ref.controls) {
        val d = s.find(c.id)!!
        check(d.label == c.label && d.typeCode == c.typeCode && d.flags == c.flags && d.valueLen == c.valueLen && d.params == c.params,
            "demo control ${c.label} matches the reference schema")
    }
}

/** Run the real firmware simulator, read the schema it sends, and compare with the demo board's copy. */
fun testSchemaMatchesRealFirmware(sim: String) {
    val p = ProcessBuilder(sim).redirectErrorStream(false).start()
    val hello = byteArrayOf('L'.code.toByte(), 'E'.code.toByte(), 'V'.code.toByte(), 1, 0, 128.toByte(), 0, 1, 4) + "1234".toByteArray()
    p.outputStream.write(FrameCodec.toWire(Frame(MsgType.HELLO, 0, hello))); p.outputStream.flush()
    val split = FrameSplitter()
    val blob = java.io.ByteArrayOutputStream()
    val deadline = System.currentTimeMillis() + 5000
    var done = false
    while (!done && System.currentTimeMillis() < deadline) {
        if (p.inputStream.available() == 0) { Thread.sleep(5); continue }
        val b = p.inputStream.read().toByte()
        val payload = split.feed(b) ?: continue
        val f = FrameCodec.parsePayload(payload)
        if (f.type == MsgType.SCHEMA) { blob.write(f.body, 1, f.body.size - 1); if (!f.more) done = true }
    }
    p.outputStream.write(FrameCodec.toWire(Frame(MsgType.BYE, 1, byteArrayOf(0)))); p.outputStream.flush()
    p.destroy()
    check(done, "got the schema from the firmware simulator")
    if (System.getenv("PRINT_SCHEMA") != null) println(blob.toByteArray().toHex())
    check(blob.toByteArray().toHex() == DemoBoard.ROVER_SCHEMA_HEX, "demo board schema is byte-identical to the real firmware's")
}

/** Speak raw frames at the board, as a phone would. */
fun testBoardRaw() {
    var t = 0L
    val board = DemoBoard("", clock = { t })
    val got = ArrayList<Frame>()
    val split = FrameSplitter()
    board.open(object : TransportListener {
        override fun onOpen() {}
        override fun onBytes(data: ByteArray) {
            for (b in data) { val p = split.feed(b) ?: continue; got.add(FrameCodec.parsePayload(p)) }
        }
        override fun onClosed(error: String?) {}
    })
    fun pump() { t += 20; board.tick(t) }
    fun tx(type: Int, seq: Int, body: ByteArray, ack: Boolean = false) = board.send(FrameCodec.toWire(Frame(type, seq, body, ackReq = ack)))

    pump()
    tx(MsgType.HELLO, 0, byteArrayOf('L'.code.toByte(), 'E'.code.toByte(), 'V'.code.toByte(), 1, 0, 128.toByte(), 0, 1, 0))
    pump()
    check(got.firstOrNull()?.type == MsgType.WELCOME && got[0].body[0].toInt() == 0, "WELCOME ok")
    check(got.drop(1).all { it.type == MsgType.SCHEMA }, "schema follows")
    check(got.drop(1).isNotEmpty() && !got.last().more && got.dropLast(1).drop(1).all { it.more }, "MORE flag on all but the last chunk (128-byte frames force a split)")
    val blob = got.filter { it.type == MsgType.SCHEMA }.flatMap { it.body.drop(1) }.toByteArray()
    check(blob.toHex() == DemoBoard.ROVER_SCHEMA_HEX, "chunks reassemble to the schema")
    got.clear()
    tx(MsgType.SCHEMA_RESP, 1, byteArrayOf(0xde.toByte(), 0x62, 1), ack = true)
    pump()
    check(got.any { it.type == MsgType.ACK && it.body[0].toInt() == 1 && it.body[1].toInt() == 0 }, "SCHEMA_RESP acked")
    val snap = got.firstOrNull { it.type == MsgType.STATE }
    check(snap != null && snap.body.size > 10, "first STATE is a snapshot")
    // Pan is id 2, slider i16 0..180
    fun ackOf(seq: Int) = got.lastOrNull { it.type == MsgType.ACK && it.body[0].toInt() == seq }?.body?.get(1)?.toInt()
    got.clear()
    tx(MsgType.EVENT, 2, byteArrayOf(2, 200.toByte(), 0), ack = true); pump()
    check(ackOf(2) == 3, "out of range -> OUT_OF_RANGE")
    check((board.current(2) as Value.Int).v == 90, "value unchanged after refusal")
    tx(MsgType.EVENT, 3, byteArrayOf(99, 1), ack = true); pump()
    check(ackOf(3) == 2, "unknown control")
    tx(MsgType.EVENT, 4, byteArrayOf(3, 1, 0), ack = true); pump()
    check(ackOf(4) == 6, "read-only control refused")
    tx(MsgType.EVENT, 5, byteArrayOf(2, 120, 0), ack = true); pump()
    tx(MsgType.EVENT, 5, byteArrayOf(2, 120, 0), ack = true); pump() // retransmit of the same frame
    check(got.count { it.type == MsgType.ACK && it.body[0].toInt() == 5 } == 2, "duplicate is re-ACKed")
    check(board.eventsApplied == 1, "duplicate not executed twice")
    check((board.current(2) as Value.Int).v == 120, "value applied")
    // wrong checksum mode after the handshake is dropped
    val before = got.size
    board.send(FrameCodec.toWire(Frame(MsgType.EVENT, 6, byteArrayOf(2, 100, 0), ackReq = true, chk = Checksum.NONE))); pump()
    check(got.size == before, "frame with the wrong checksum mode is dropped")
    // garbage must not crash
    board.send(ByteArray(300) { (it * 7).toByte() }); pump()
    check(true, "garbage survived")
}

fun testHappyPath() {
    val r = Rig().connectToConfirm()
    check(r.st.phase == Phase.CONFIRM_DEVICE, "reaches the identity prompt")
    check(r.st.welcome?.deviceName == "Demo Rover", "device name shown")
    check(r.st.schema?.controls?.size == 7, "schema available for the prompt")
    r.ctrl.accept(); r.run(100)
    check(r.st.phase == Phase.LIVE, "live after accept")
    check(r.st.values[2] == Value.Int(90), "snapshot has current Pan")
    check(r.st.values[3] is Value.Int, "snapshot has the battery")
    r.ctrl.setValue(2, Value.Int(120)); r.run(100)
    check((r.board.current(2) as Value.Int).v == 120, "slider reached the board")
    r.ctrl.setValue(2, Value.Int(500)); r.run(100)
    check((r.board.current(2) as Value.Int).v == 180, "out-of-range drag is clamped to the declared max")
    r.ctrl.setValue(6, Value.XY(-500, 40)); r.run(100)
    check(r.board.current(6) == Value.XY(-100, 40), "joystick clamped")
    r.ctrl.setValue(4, Value.Int(1)); r.run(100)
    check(r.board.current(4) == Value.Int(1), "toggle reached the board")
    r.ctrl.setValue(3, Value.Int(1)); r.run(60)
    check(r.st.lastBoardNotice != null, "read-only control gives a notice, no crash")
    r.ctrl.disconnect()
    check(r.st.phase == Phase.CLOSED && r.st.closeReason == CloseReason.USER && r.st.message == null, "user disconnect is silent")
}

fun testWrongPin() {
    val bad = Rig(token = "1234", pin = "0000").connectToConfirm()
    check(bad.st.phase == Phase.CLOSED && bad.st.closeReason == CloseReason.REFUSED, "wrong PIN closes")
    check(bad.st.message == "Wrong PIN.", "wrong PIN message: ${bad.st.message}")
    val good = Rig(token = "1234", pin = "1234").connectToConfirm()
    check(good.st.phase == Phase.CONFIRM_DEVICE, "right PIN gets through")
    val any = Rig(token = "", pin = "whatever").connectToConfirm()
    check(any.st.phase == Phase.CONFIRM_DEVICE, "demo board without a token accepts any PIN")
    check(UserText.refusal(Status.LOCKED_OUT, 30) == "Too many wrong PINs. Try again in 30 s.", "lockout text")
}

fun testRetransmit() {
    val r = Rig().connectLive()
    r.board.dropNextOutgoing = 1 // lose the ACK of the next event
    r.ctrl.setValue(4, Value.Int(1))
    r.run(1000)
    check(r.st.phase == Phase.LIVE, "one lost ACK does not kill the link")
    check(r.board.eventsApplied == 1, "retransmitted event ran once")
    r.board.dropNextOutgoing = 100 // the board goes deaf
    r.ctrl.setValue(4, Value.Int(0))
    r.run(2000)
    check(r.st.phase == Phase.CLOSED && r.st.closeReason == CloseReason.LINK_LOST, "a silent board ends the session")
    check(r.st.message == "Connection lost.", "link-lost message")
}

fun testHeartbeatAndFailsafe() {
    val r = Rig().connectLive()
    r.ctrl.press(1); r.run(3000)
    check(r.board.current(1) == Value.Int(1), "held button stays held while heartbeats flow")
    // the phone goes silent: only the board's clock runs
    r.t += 700
    r.board.tick(r.t)
    r.run(40)
    check(r.board.current(1) == Value.Int(0), "board released the button by itself")
    check(r.st.values[1] == Value.Int(0), "phone learned about the release from the STATE push")
}

fun testSchemaPush() {
    val r = Rig().connectLive()
    val rev0 = r.st.schema!!.rev
    r.board.pushSchema(); r.run(200)
    check(r.st.pushedSchema?.rev == rev0 + 1, "push is offered to the user")
    check(r.st.phase == Phase.LIVE && r.st.schema!!.rev == rev0, "old schema stays until the user answers")
    r.ctrl.accept(); r.run(100)
    check(r.st.pushedSchema == null && r.st.schema!!.rev == rev0 + 1 && r.st.phase == Phase.LIVE, "accepted push becomes the schema")
    r.board.pushSchema(); r.run(200)
    r.ctrl.reject(); r.run(100)
    check(r.st.phase == Phase.CLOSED && r.st.closeReason == CloseReason.USER, "rejecting a push ends the session")
}

fun testBatteryAndPoll() {
    val r = Rig().connectLive()
    val b0 = (r.st.values[3] as Value.Int).v
    r.run(3200)
    val b1 = (r.st.values[3] as Value.Int).v
    check(b1 < b0, "battery pushes arrive and drain ($b0 -> $b1)")
    r.ctrl.setPollInterval(100); r.run(200)
    check(r.st.pollMs == 100, "poll mode recorded")
    val frozen = (r.st.values[3] as Value.Int).v
    r.run(3200)
    check((r.st.values[3] as Value.Int).v == frozen, "no pushes in poll mode")
    r.ctrl.poll(); r.run(100)
    check((r.st.values[3] as Value.Int).v < frozen, "poll fetches fresh values")
    check(r.st.lastBoardNotice == null, "no stray notices")
    r.ctrl.setPollInterval(5); r.run(100)
    check(r.st.lastBoardNotice != null, "interval below 20 ms refused with a notice")
}

fun testRelease() {
    val r = Rig().connectLive()
    r.ctrl.setValue(7, Value.Int(50)); r.run(100)
    check(r.board.current(7) == Value.Int(50), "steer set")
    r.ctrl.release(7); r.run(100)
    check(r.board.current(7) == Value.Int(0), "spring slider back to rest")
    r.ctrl.setValue(6, Value.XY(30, 30)); r.run(100)
    r.ctrl.release(6); r.run(100)
    check(r.board.current(6) == Value.XY(0, 0), "joystick back to centre")
}

fun testLinkLoss() {
    val r = Rig().connectLive()
    r.board.close()
    check(r.st.phase == Phase.CLOSED && r.st.closeReason == CloseReason.LINK_LOST, "transport drop is reported")
    check(r.st.message == "Connection lost.", "with a plain message")
    r.ctrl.press(1); r.run(60) // must not crash after closing
    check(r.st.phase == Phase.CLOSED, "actions after close are ignored")
    val cold = Rig()
    cold.ctrl.connect(object : Transport {
        override val name = "Fail"
        override fun open(listener: TransportListener) { listener.onClosed("Bluetooth is turned off.") }
        override fun send(data: ByteArray) {}
        override fun close() {}
    })
    check(cold.st.phase == Phase.CLOSED && cold.st.message == "Bluetooth is turned off.", "transport error text is shown: ${cold.st.message}")
}
