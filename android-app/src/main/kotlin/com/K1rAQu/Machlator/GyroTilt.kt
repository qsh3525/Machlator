package com.K1rAQu.Machlator

import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.hypot
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sign
import kotlin.math.sqrt

/** Smooths slow turns; fast turns pass through. */
class Smoother {
    private val slow = FloatArray(2)
    /** Smoothing time, seconds; 0 = off. */
    var smooth = 0.02f
        set(v) { field = v; if (v <= 0f) slow.fill(0f) }

    fun reset() { slow.fill(0f) }

    fun apply(x: Float, y: Float, dt: Float): Pair<Float, Float> {
        if (smooth <= 0f || dt <= 0f) return x to y
        val v = hypot(x, y)
        val direct = ((v - CALM) / (QUICK - CALM)).coerceIn(0f, 1f)
        val k = 1f - exp(-dt / smooth)
        slow[0] += (x * (1 - direct) - slow[0]) * k
        slow[1] += (y * (1 - direct) - slow[1]) * k
        val sx = x * direct + slow[0]; val sy = y * direct + slow[1]
        // Soft tremble threshold.
        val soft = (hypot(sx, sy) / TREMBLE).coerceAtMost(1f)
        return (sx * soft) to (sy * soft)
    }

    private companion object {
        const val TREMBLE = 0.015f
        const val CALM = 0.05f
        const val QUICK = 0.12f
    }
}

/**
 * Phone gyro to aim in player space. No Android classes, for tests.
 * Ported from DirectGames (com.directgames.play.Gyro).
 */
class Tilt {
    /** Radians a second, to the right and up. */
    var right = 0f; private set
    var up = 0f; private set
    /** Sensor rest offset. */
    val rest = FloatArray(3)
    private val soft = Smoother()
    /** Smoothing time, seconds; 0 = off. */
    var smooth: Float
        get() = soft.smooth
        set(v) { soft.smooth = v }

    private val sky = FloatArray(3)
    private var level = false
    private var levelAt = 0L
    private var at = 0L

    private var from = 0L
    private var count = 0
    private val sum = DoubleArray(3)
    private val squares = DoubleArray(3)

    /** Up vector; [rough] = accelerometer. */
    fun gravity(ns: Long, x: Float, y: Float, z: Float, rough: Boolean) {
        val n = sqrt(x * x + y * y + z * z)
        if (n < 1f) return
        val k = if (!rough || !level) 1f else 1f - exp(-((ns - levelAt) / 1e9f).coerceIn(0f, 0.1f) / 0.2f)
        sky[0] += (x / n - sky[0]) * k; sky[1] += (y / n - sky[1]) * k; sky[2] += (z / n - sky[2]) * k
        level = true; levelAt = ns
    }

    /** One reading; returns elapsed seconds. */
    fun turn(ns: Long, x: Float, y: Float, z: Float): Float {
        settle(ns, x, y, z)
        val dt = if (at == 0L) 0f else ((ns - at) / 1e9f).coerceIn(0f, 0.05f)
        at = ns
        val a = x - rest[0]; val b = y - rest[1]; val c = z - rest[2]
        val n = hypot(sky[1], sky[2])
        // Right-turn sign; screen axis fallback.
        val sideways = if (level && n > 0.1f) -(b * sky[1] + c * sky[2]) / n else -b
        aim(if (level && n > 0.1f) sign(sideways) * min(abs(sideways) * 1.41f, hypot(b, c)) else sideways, a, dt)
        return dt
    }

    /** Smooth turn. */
    private fun aim(x: Float, y: Float, dt: Float) {
        val (sx, sy) = soft.apply(x, y, dt)
        right = sx; up = sy
    }

    /** Measures rest while still. */
    private fun settle(ns: Long, x: Float, y: Float, z: Float) {
        if (from == 0L || ns < from) { from = ns; count = 0; sum.fill(0.0); squares.fill(0.0) }
        for ((i, v) in floatArrayOf(x, y, z).withIndex()) { sum[i] += v.toDouble(); squares[i] += v.toDouble() * v }
        count++
        if (ns - from < 500_000_000L) return
        if (count >= 20 && (0..2).all { i -> val m = sum[i] / count; abs(m) < 0.1 && squares[i] / count - m * m < STILL * STILL }) for (i in 0..2) rest[i] = (sum[i] / count).toFloat()
        from = 0L
    }

    /** Reset. */
    fun stop() { right = 0f; up = 0f; soft.reset(); at = 0L; from = 0L }

    companion object {
        private const val STILL = 0.004
        /** Fallback degrees/s; mouse steps per degree. */
        const val TOP = 120
        const val STEPS = 20f

        /** Stick output with dead zone, curve and top speed undone. */
        fun stick(x: Float, y: Float, right: Float, up: Float, ratio: Float, dead: Float, top: Float, curve: Float): Pair<Float, Float> {
            val k = Math.toDegrees(1.0).toFloat() * ratio / top
            val gx = right * k; val gy = -up * k
            if (hypot(gx, gy) < 0.0003f) return x to y
            val n = hypot(x, y)
            // Thumb rate fraction.
            val own = if (n <= dead) 0f else ((n - dead) / (1 - dead)).pow(curve) / n
            val sx = x * own + gx; val sy = y * own + gy
            val s = hypot(sx, sy)
            if (s < 0.0001f) return 0f to 0f
            // Keep corner >1.
            val out = (if (s >= 1f) maxOf(1f, n) else dead + (1 - dead) * s.pow(1 / curve)) / s
            return (sx * out).coerceIn(-1f, 1f) to (sy * out).coerceIn(-1f, 1f)
        }

        /** Mouse steps for a turn. */
        fun steps(rate: Float, dt: Float, ratio: Float, steps: Float) = Math.toDegrees((rate * dt).toDouble()).toFloat() * ratio * steps

        /** Display rotation to picture axes. */
        fun turned(rotation: Int, x: Float, y: Float): Pair<Float, Float> = when (rotation) {
            1 -> -y to x
            2 -> -x to -y
            3 -> y to -x
            else -> x to y
        }
    }
}

/** Hold-to-aim button with trigger hysteresis. */
class AimButton {
    var held = false; private set

    fun read(button: String, buttons: Int, l2: Float, r2: Float): Boolean {
        val from = if (held) 0.06f else 0.12f
        held = when (button) { "always" -> true; "r2" -> r2 >= from; "l1" -> buttons and (1 shl 4) != 0; "r1" -> buttons and (1 shl 5) != 0; else -> l2 >= from }
        return held
    }
}
