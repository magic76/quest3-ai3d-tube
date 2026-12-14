package com.magic76.ai3dtube.depth

import java.nio.ByteBuffer
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock
import kotlin.math.roundToInt

/** Single pending frame; the producer never waits for the worker. */
internal class RgbaMailbox(
    private val width: Int = 256,
    private val height: Int = 256,
    private val intervalNs: Long = 33_333_333L,
) {
    private val lock = ReentrantLock()
    private val ready = lock.newCondition()
    private val rowBytes = width * 4
    private var pending = ByteArray(rowBytes * height)
    private var work = ByteArray(rowBytes * height)
    private var available = false
    private var stopped = false
    private var lastAccepted: Long? = null

    // Copies only row bytes (not padding), canonicalizing to top-left image coordinates.
    // Caller retains ownership, including buffer position and limit.
    fun offer(rgba: ByteBuffer, rowStride: Int, bottomUp: Boolean, nowNs: Long = System.nanoTime()): Boolean {
        if (rowStride < rowBytes ||
            rgba.remaining().toLong() < (height - 1L) * rowStride + rowBytes) return false
        if (!lock.tryLock()) return false
        try {
            if (stopped || lastAccepted?.let { nowNs - it < intervalNs } == true) return false
            val src = rgba.duplicate()
            val base = src.position()
            for (y in 0 until height) {
                val sourceRow = if (bottomUp) height - 1 - y else y
                src.position(base + sourceRow * rowStride)
                src.get(pending, y * rowBytes, rowBytes)
            }
            lastAccepted = nowNs
            available = true
            ready.signal()
            return true
        } finally {
            lock.unlock()
        }
    }

    /** Worker-only: returned storage remains valid until its next take(). */
    fun take(): ByteArray? = lock.withLock {
        while (!available && !stopped) ready.await()
        if (stopped) return null
        val old = work
        work = pending
        pending = old
        available = false
        work
    }

    fun stop() = lock.withLock {
        stopped = true
        available = false
        ready.signalAll()
    }
}

internal fun rgbaToArgb(rgba: ByteArray, argb: IntArray) {
    require(rgba.size == argb.size * 4)
    for (i in argb.indices) {
        val j = i * 4
        // Ignore video alpha: avoid premultiplied RGB when populating the Bitmap.
        argb[i] = (0xff shl 24) or ((rgba[j].toInt() and 255) shl 16) or
            ((rgba[j + 1].toInt() and 255) shl 8) or (rgba[j + 2].toInt() and 255)
    }
}

/** Keep fractional EMA state, output R8 in GL texture (bottom row first) order. */
internal class DepthEma(private val width: Int, private val height: Int, private val alpha: Float = 0.55f) {
    init { require(alpha > 0f && alpha <= 1f) }
    private val history = FloatArray(width * height)
    private val output = ByteArray(width * height)
    private var initialized = false

    fun reset() {
        initialized = false
    }

    fun apply(topDown: ByteArray): ByteArray {
        require(topDown.size == history.size)
        for (i in history.indices) {
            val next = (topDown[i].toInt() and 255).toFloat()
            history[i] = if (initialized) history[i] + alpha * (next - history[i]) else next
            val glIndex = (height - 1 - i / width) * width + i % width
            output[glIndex] = history[i].roundToInt().coerceIn(0, 255).toByte()
        }
        initialized = true
        return output
    }
}
