// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.core

import io.github.deepanharsha.lev.protocol.*

/** Where a session is, as the UI sees it. */
enum class Phase {
    IDLE,

    /** Transport is connecting, or waiting for the board's WELCOME (PIN check). */
    CONNECTING,

    /** The board identified itself and sent its controls: show who it is, ask to accept. */
    CONFIRM_DEVICE,

    /** Controls are live. */
    LIVE,

    /** Over. See [UiState.closeReason] and [UiState.message]. */
    CLOSED,
}

/** Everything the UI draws. Immutable; a new one is published on every change. */
data class UiState(
    val phase: Phase = Phase.IDLE,
    val transportName: String = "",
    val welcome: WelcomeInfo? = null,
    /** The schema being confirmed (first connect) or the live one. */
    val schema: Schema? = null,
    /** Set while the board has pushed a new schema that the user has not answered yet. */
    val pushedSchema: Schema? = null,
    val values: Map<Int, Value> = emptyMap(),
    val closeReason: CloseReason? = null,
    /** Plain-words text to show the user (error or status), or null. */
    val message: String? = null,
    /** Poll interval in ms, 0 while the board broadcasts changes itself. */
    val pollMs: Int = 0,
    /** The board rejected or clamped an action: the last refusal, for a toast. */
    val lastBoardNotice: String? = null,
)

/** Plain-words texts for the things that can go wrong. Kept here so they are tested and translatable. */
object UserText {
    fun refusal(status: Int, retryAfterSeconds: Int): String = when (status) {
        Status.BAD_TOKEN -> "Wrong PIN."
        Status.VERSION_UNSUPPORTED -> "This board and this app use different protocol versions. Update the app or the board's library."
        Status.BUSY -> "Another phone is already connected to this board."
        Status.LOCKED_OUT -> "Too many wrong PINs. Try again in $retryAfterSeconds s."
        else -> "The board refused the connection (code $status)."
    }

    fun closed(reason: CloseReason): String? = when (reason) {
        CloseReason.USER -> null
        CloseReason.REFUSED -> null // the refusal text is used instead
        CloseReason.LINK_LOST -> "Connection lost."
        CloseReason.BOARD_ENDED -> "The board ended the session."
        CloseReason.TIMEOUT -> "The board did not answer."
        CloseReason.PROTOCOL_ERROR -> "The board sent something this app could not understand."
    }

    fun boardError(code: Int): String = when (code) {
        1 -> "The board could not read a message."
        2 -> "The board does not know that control."
        3 -> "Value out of range; the board ignored it."
        5 -> "The board is busy."
        6 -> "The board does not support that."
        7 -> "The board limited that request."
        9 -> "The board refused that."
        10 -> "The board released held controls (heartbeat lost)."
        else -> "The board reported an error (code $code)."
    }
}

/**
 * Owns one connection: glues a [Transport] to a [LevClient] and turns their callbacks into
 * [UiState]. Pure Kotlin so it is unit-tested; the Android layer only adds a thread, a
 * foreground service and a 20 ms timer that calls [tick].
 *
 * Single-threaded: call everything from the session thread (see [Transport]).
 */
class SessionController(
    private val pin: String,
    private val clock: () -> Long,
    private val onState: (UiState) -> Unit,
) {
    var state = UiState()
        private set

    private var transport: Transport? = null
    private var client: LevClient? = null
    private var refusalText: String? = null

    private fun publish(s: UiState) {
        state = s
        onState(s)
    }

    /** Connect over [t]. One controller handles one connection; make a new one to reconnect. */
    fun connect(t: Transport) {
        check(state.phase == Phase.IDLE) { "already used: create a new SessionController" }
        transport = t
        publish(state.copy(phase = Phase.CONNECTING, transportName = t.name))
        val c = LevClient(pin.toByteArray(Charsets.UTF_8), Events(), { t.send(it) })
        client = c
        t.open(object : TransportListener {
            override fun onOpen() = c.start(clock())
            override fun onBytes(data: ByteArray) = c.onBytes(data, clock())
            override fun onClosed(error: String?) {
                if (state.phase == Phase.CLOSED) return
                if (error != null) pendingTransportError = error
                c.linkLost()
                if (state.phase != Phase.CLOSED) finish(CloseReason.LINK_LOST)
            }
        })
    }

    private var pendingTransportError: String? = null

    /** Call about every 20 ms. Drives timeouts, retransmits and the held-button heartbeat. */
    fun tick() {
        val now = clock()
        transport?.tick(now)
        client?.tick(now)
    }

    // ------------------------------------------------------------------ user actions
    /** The user accepted the schema (first connect) or a pushed one. */
    fun accept() {
        val c = client ?: return
        val s = state
        when {
            s.phase == Phase.CONFIRM_DEVICE -> {
                c.acceptSchema(clock())
                if (c.isOpen) publish(s.copy(phase = Phase.LIVE, values = HashMap(c.values)))
            }
            s.pushedSchema != null -> {
                val pushed = s.pushedSchema
                c.acceptSchema(clock())
                if (c.isOpen) publish(s.copy(schema = pushed, pushedSchema = null, values = HashMap(c.values)))
            }
        }
    }

    /** The user rejected the schema: the session ends (PROTOCOL.md 7.6); offer "Reconnect". */
    fun reject() {
        client?.rejectSchema(clock())
    }

    fun press(id: Int) = send(id, Value.Int(1))
    fun setValue(id: Int, value: Value, final: Boolean = true) = send(id, value, final)

    /** Let go of a control: a hold button goes up, a spring slider or joystick returns to rest. */
    fun release(id: Int) {
        val spec = state.schema?.find(id) ?: return
        val rest = when (val p = spec.params) {
            is ControlParams.Slider -> Value.Int(p.rest)
            is ControlParams.Joystick -> Value.XY(0, 0)
            else -> Value.Int(0)
        }
        send(id, rest)
    }

    /** 0 = board broadcasts changes; >= 20 = the phone polls at that interval (the app calls [poll]). */
    fun setPollInterval(ms: Int) {
        val c = client ?: return
        c.setPollInterval(ms, clock())
        publish(state.copy(pollMs = ms))
    }

    fun poll() { client?.poll(clock()) }

    fun disconnect() {
        val c = client
        if (c != null && c.isOpen) c.bye(clock()) // ends up in Events.onClosed(USER)
        transport?.close()
        if (state.phase != Phase.CLOSED && state.phase != Phase.IDLE) finish(CloseReason.USER)
    }

    /** Keep a value inside what the board declared, so a fast drag never sends an out-of-range value. */
    private fun clamp(spec: ControlSpec?, v: Value): Value {
        val p = spec?.params
        return when {
            p is ControlParams.Slider && v is Value.Int -> Value.Int(v.v.coerceIn(p.min, p.max))
            p is ControlParams.Joystick && v is Value.XY -> Value.XY(v.x.coerceIn(-p.range, p.range), v.y.coerceIn(-p.range, p.range))
            else -> v
        }
    }

    private fun send(id: Int, value: Value, final: Boolean = true) {
        val c = client ?: return
        if (state.phase != Phase.LIVE) return
        val v = clamp(state.schema?.find(id), value)
        try {
            c.sendEvent(id, v, clock(), final)
        } catch (e: ProtocolException) {
            publish(state.copy(lastBoardNotice = "That control cannot be operated."))
            return
        }
        publish(state.copy(values = HashMap(c.values)))
    }

    private fun finish(reason: CloseReason) {
        if (state.phase == Phase.CLOSED) return
        val msg = refusalText ?: pendingTransportError?.takeIf { reason == CloseReason.LINK_LOST } ?: UserText.closed(reason)
        publish(state.copy(phase = Phase.CLOSED, closeReason = reason, message = msg, pushedSchema = null))
    }

    // ------------------------------------------------------------------ LevClient -> UiState
    private inner class Events : LevListener {
        override fun onWelcome(info: WelcomeInfo) = publish(state.copy(welcome = info))

        override fun onSchema(schema: Schema, initial: Boolean) {
            if (initial) publish(state.copy(phase = Phase.CONFIRM_DEVICE, schema = schema))
            else publish(state.copy(pushedSchema = schema))
        }

        override fun onState(values: Map<Int, Value>) {
            val c = client ?: return
            if (state.phase == Phase.LIVE) publish(state.copy(values = HashMap(c.values)))
        }

        override fun onAck(refSeq: Int, status: Int) {
            if (status != Status.OK) publish(state.copy(lastBoardNotice = UserText.boardError(status)))
        }

        override fun onBoardError(code: Int) = publish(state.copy(lastBoardNotice = UserText.boardError(code)))

        override fun onRefused(status: Int, retryAfterSeconds: Int) {
            refusalText = UserText.refusal(status, retryAfterSeconds)
        }

        override fun onClosed(reason: CloseReason) {
            finish(reason)
            transport?.close()
        }
    }
}
