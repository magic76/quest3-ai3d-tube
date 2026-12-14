package com.magic76.ai3dtube.depth

import android.content.Context
import android.graphics.Bitmap
import android.util.Log
import java.nio.ByteBuffer

/**
 * Opt-in bridge for C's EGL callback. All model work, including GPU delegate lifecycle,
 * is confined to one dedicated worker. No dependency on C or JNI at compile time.
 */
class VideoDepthPipeline(
    context: Context,
    private val upload: (Int, Int, ByteArray) -> Unit,
    private val engineFactory: () -> DepthEngine = { TfliteDepthEngine(context.applicationContext, preferGpu = true) },
) : AutoCloseable {
    private val mailbox = RgbaMailbox()
    @Volatile private var closed = false
    @Volatile private var resetRequested = false
    @Volatile var modelLoaded = false
        private set
    @Volatile var averageInferenceMs = 0f
        private set
    @Volatile var inferredFrames = 0L
        private set

    private val worker = Thread({ runWorker() }, "video-depth").apply { start() }

    /**
     * 256x256 RGBA8, stride in bytes, buffer position = first pixel.
     * Default bottom-up matches glReadPixels. Source may be reused immediately on return.
     * False means invalid, rate-limited, contended, or closed; never retry on render thread.
     */
    fun offerRgba(rgba: ByteBuffer, rowStride: Int = 1024, bottomUp: Boolean = true): Boolean =
        !closed && mailbox.offer(rgba, rowStride, bottomUp)

    fun offerRgba(rgba: ByteArray, rowStride: Int = 1024, bottomUp: Boolean = true): Boolean =
        offerRgba(ByteBuffer.wrap(rgba), rowStride, bottomUp)

    /** Reset temporal EMA on video switch / seek without recreating the GPU delegate. */
    fun resetTemporal() {
        resetRequested = true
    }

    private fun runWorker() {
        var engine: DepthEngine? = null
        var bitmap: Bitmap? = null
        try {
            val active = engineFactory()
            engine = active
            modelLoaded = active.isModelLoaded()
            Log.i(TAG, "Depth model loaded=$modelLoaded")
            if (!modelLoaded) return // Do not upload synthetic gradients in the video path.
            require(active.inputWidth == 256 && active.inputHeight == 256)
            val image = Bitmap.createBitmap(256, 256, Bitmap.Config.ARGB_8888)
            bitmap = image
            val argb = IntArray(256 * 256)
            val ema = DepthEma(256, 256)
            while (!closed) {
                val rgba = mailbox.take() ?: break
                val depth = if (active is TfliteDepthEngine) {
                    active.estimateRgba(rgba)
                } else {
                    rgbaToArgb(rgba, argb)
                    image.setPixels(argb, 0, 256, 0, 0, 256, 256)
                    active.estimate(image)
                }
                check(active.isModelLoaded()) { "Depth inference lost its model" }
                check(depth.width == 256 && depth.height == 256)
                if (resetRequested) {
                    resetRequested = false
                    ema.reset()
                }
                val output = ema.apply(depth.pixels)
                if (closed) break
                // Synchronous copy required from receiver; output reused on next inference.
                upload(256, 256, output)
                val count = inferredFrames + 1
                averageInferenceMs += (depth.inferenceMs - averageInferenceMs) / count.toFloat()
                inferredFrames = count
                if (count == 1L || count % 120L == 0L) {
                    Log.i(TAG, "Depth frames=$count avgMs=$averageInferenceMs lastMs=${depth.inferenceMs}")
                }
            }
        } catch (e: Exception) {
            Log.e(TAG, "Video depth worker failed; no further depth uploads", e)
        } finally {
            closed = true
            mailbox.stop()
            bitmap?.recycle()
            try { engine?.close() } finally { modelLoaded = false }
        }
    }

    /** Lifecycle thread only. Unregister callback first; wait before nativeStop(). */
    override fun close() {
        closed = true
        mailbox.stop()
        if (Thread.currentThread() !== worker) worker.join()
    }

    companion object { private const val TAG = "VideoDepthPipeline" }
}
