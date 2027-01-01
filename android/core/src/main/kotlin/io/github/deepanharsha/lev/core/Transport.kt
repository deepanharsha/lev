// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.core

/** Events a [Transport] reports. Always delivered on the session thread (see [Transport]). */
interface TransportListener {
    /** The link is up and bytes may be sent. */
    fun onOpen()

    /** Bytes arrived. Frame boundaries are NOT preserved: this is a byte stream. */
    fun onBytes(data: ByteArray)

    /** The link is gone. [error] is null for a normal close, else a short plain-words reason. */
    fun onClosed(error: String?)
}

/**
 * A byte pipe to one board: BLE, Wi-Fi TCP, Bluetooth SPP, USB serial, or the built-in demo board.
 *
 * Threading: every method is called from, and every listener callback must be delivered on, the
 * single "session thread" (on Android a one-thread executor or the main looper). Implementations
 * with their own threads must hop onto it before calling the listener. Nothing here is thread-safe.
 */
interface Transport {
    /** Shown in the UI, for example "Bluetooth LE" or "Demo". */
    val name: String

    /** Start connecting. Reports the result through [listener]; calling it twice is an error. */
    fun open(listener: TransportListener)

    /** Queue bytes for the board. Must not block. Ignored if the link is not open. */
    fun send(data: ByteArray)

    /** Close the link. The listener gets [TransportListener.onClosed] once. Safe to call repeatedly. */
    fun close()

    /**
     * Called by the session about every 20 ms. Real transports ignore it; the demo board uses it
     * as its clock, so it needs no thread of its own.
     */
    fun tick(now: Long) {}
}
