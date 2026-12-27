// SPDX-License-Identifier: LGPL-2.1-or-later
package io.github.deepanharsha.lev.protocol

import java.nio.ByteBuffer
import java.nio.ByteOrder

enum class ControlType(val code: Int) {
    BUTTON(0x01), HOLD_BUTTON(0x02), TOGGLE(0x03), SLIDER(0x04),
    DPAD(0x05), JOYSTICK(0x06), READOUT(0x07), LED(0x08);

    companion object {
        fun fromCode(c: Int): ControlType? = values().firstOrNull { it.code == c }
    }
}

object ControlFlags {
    const val READ_ONLY = 0x01
    const val LOGGABLE = 0x02
    const val INTERRUPT = 0x04
    const val SPRING = 0x08
    const val DEADMAN = 0x10
    const val HIDDEN = 0x20
    const val EVENT_ONLY = 0x40
}

/** Readout value types (PROTOCOL.md 7.4). */
object ValueType {
    const val U8 = 0
    const val I16 = 1
    const val I32 = 2
    const val F32 = 3
    const val BOOL = 4
}

sealed class ControlParams {
    object None : ControlParams()
    data class Slider(val min: Int, val max: Int, val step: Int, val decimals: Int, val rest: Int) : ControlParams()
    data class DPad(val dirs: Int) : ControlParams()
    data class Joystick(val range: Int, val axes: Int) : ControlParams()
    data class Readout(val vtype: Int, val decimals: Int, val unit: String, val min: Int, val max: Int) : ControlParams()
    class Unknown(val raw: ByteArray) : ControlParams()
}

class ControlSpec(
    val id: Int,
    val typeCode: Int,
    val flags: Int,
    val group: Int, // 0 = none, otherwise 1-based index into Schema.groups
    val label: String,
    val valueLen: Int,
    val params: ControlParams,
    val periodMs: Int,
    val minIntervalMs: Int,
) {
    /** Null for a control type this app version does not know: draw a placeholder. */
    val type: ControlType? get() = ControlType.fromCode(typeCode)
    fun has(flag: Int) = flags and flag != 0
    val isDeadman get() = has(ControlFlags.DEADMAN)
    val isReadOnly get() = has(ControlFlags.READ_ONLY)

    /** True when [v] is the "released" value of a held control. */
    fun isAtRest(v: Value): Boolean = when {
        v is Value.XY -> v.x == 0 && v.y == 0
        params is ControlParams.Slider && v is Value.Int -> v.v == params.rest
        v is Value.Int -> v.v == 0
        else -> true
    }
}

class Schema(val rev: Int, val groups: List<String>, val controls: List<ControlSpec>) {
    private val byId = controls.associateBy { it.id }
    fun find(id: Int): ControlSpec? = byId[id]
    fun groupName(c: ControlSpec): String? = if (c.group in 1..groups.size) groups[c.group - 1] else null
}

/** A control value on the phone side. Sliders and integer readouts keep the raw integer. */
sealed class Value {
    data class Int(val v: kotlin.Int) : Value()
    data class XY(val x: kotlin.Int, val y: kotlin.Int) : Value()
    data class Real(val f: Float) : Value()
}

object ValueCodec {
    fun decode(spec: ControlSpec, raw: ByteArray): Value {
        val bb = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN)
        return when (spec.type) {
            ControlType.SLIDER -> Value.Int(bb.short.toInt())
            ControlType.JOYSTICK -> Value.XY(bb.short.toInt(), bb.short.toInt())
            ControlType.READOUT -> {
                val vt = (spec.params as? ControlParams.Readout)?.vtype ?: ValueType.U8
                when (vt) {
                    ValueType.F32 -> Value.Real(bb.float)
                    ValueType.I32 -> Value.Int(bb.int)
                    ValueType.I16 -> Value.Int(bb.short.toInt())
                    else -> Value.Int(raw[0].toInt() and 0xFF)
                }
            }
            else -> Value.Int(raw[0].toInt() and 0xFF)
        }
    }

    fun encode(spec: ControlSpec, v: Value): ByteArray {
        val bb = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
        when (spec.type) {
            ControlType.SLIDER -> bb.putShort((v as Value.Int).v.toShort())
            ControlType.JOYSTICK -> { val xy = v as Value.XY; bb.putShort(xy.x.toShort()).putShort(xy.y.toShort()) }
            ControlType.BUTTON, ControlType.HOLD_BUTTON, ControlType.TOGGLE, ControlType.DPAD ->
                bb.put((v as Value.Int).v.toByte())
            else -> throw ProtocolException("control ${spec.id} is read-only")
        }
        return bb.array().copyOf(bb.position())
    }

    /** What to show for a raw value, applying the board's decimals. */
    fun display(spec: ControlSpec, v: Value): String {
        val p = spec.params
        return when {
            v is Value.Real -> "%g".format(v.f)
            v is Value.XY -> "${v.x}, ${v.y}"
            v is Value.Int && p is ControlParams.Readout && p.decimals > 0 && p.vtype != ValueType.F32 ->
                "%.${p.decimals}f".format(v.v / Math.pow(10.0, p.decimals.toDouble()))
            v is Value.Int && p is ControlParams.Slider && p.decimals > 0 ->
                "%.${p.decimals}f".format(v.v / Math.pow(10.0, p.decimals.toDouble()))
            v is Value.Int -> v.v.toString()
            else -> v.toString()
        }
    }
}

object SchemaParser {
    private class R(val b: ByteArray, var i: Int = 0) {
        fun u8(): Int { need(1); return b[i++].toInt() and 0xFF }
        fun u16(): Int = u8() or (u8() shl 8)
        fun s16(): Int = u16().toShort().toInt()
        fun s32(): Int = u16() or (u16() shl 16)
        fun varint(): Int { val a = u8(); return if (a < 0x80) a else (a and 0x7F) or (u8() shl 7) }
        fun bytes(n: Int): ByteArray { need(n); val r = b.copyOfRange(i, i + n); i += n; return r }
        fun str(): String = String(bytes(u8()), Charsets.UTF_8)
        fun need(n: Int) { if (i + n > b.size) throw ProtocolException("schema truncated") }
    }

    fun parse(blob: ByteArray): Schema {
        val r = R(blob)
        val format = r.u8()
        if (format != 1) throw ProtocolException("unsupported schema format $format")
        val rev = r.u16()
        val groups = List(r.u8()) { r.str() }
        val count = r.varint()
        val controls = ArrayList<ControlSpec>(count)
        repeat(count) {
            val id = r.varint()
            val typeCode = r.u8()
            val flags = r.u8()
            val group = r.u8()
            val label = r.str()
            val vlen = r.u8()
            val plen = r.u8()
            if (plen < 4) throw ProtocolException("control $id: parameters too short")
            val pr = R(r.bytes(plen))
            val specific = pr.b.copyOf(plen - 4)
            val policy = R(pr.b, plen - 4)
            val period = policy.u16()
            val minInterval = policy.u16()
            controls.add(ControlSpec(id, typeCode, flags, group, label, vlen, parseParams(typeCode, specific), period, minInterval))
        }
        return Schema(rev, groups, controls)
    }

    private fun parseParams(typeCode: Int, p: ByteArray): ControlParams {
        val r = R(p)
        return try {
            when (ControlType.fromCode(typeCode)) {
                ControlType.SLIDER -> ControlParams.Slider(r.s16(), r.s16(), r.u16(), r.u8(), r.s16())
                ControlType.DPAD -> ControlParams.DPad(r.u8())
                ControlType.JOYSTICK -> ControlParams.Joystick(r.s16(), r.u8())
                ControlType.READOUT -> ControlParams.Readout(r.u8(), r.u8(), r.str(), r.s32(), r.s32())
                null -> ControlParams.Unknown(p)
                else -> ControlParams.None
            }
        } catch (e: ProtocolException) {
            ControlParams.Unknown(p) // a future, longer form: keep the control, lose the details
        }
    }
}
