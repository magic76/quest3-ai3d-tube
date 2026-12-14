package com.magic76.ai3dtube.depth

import android.content.Context
import android.graphics.Bitmap
import android.util.Log
import org.tensorflow.lite.Interpreter
import org.tensorflow.lite.gpu.CompatibilityList
import org.tensorflow.lite.gpu.GpuDelegate
import java.io.FileInputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.channels.FileChannel

/**
 * Contract for Module 2 (Workstream B: AI Depth Estimation Engine).
 * Produces a normalized single-channel depth map (0..255, higher = closer to viewer)
 * asynchronously so VR rendering stays locked at 72-90 Hz.
 */
data class DepthFrame(
    val width: Int,
    val height: Int,
    val pixels: ByteArray,
    val inferenceMs: Float,
)

interface DepthEngine {
    val inputWidth: Int
    val inputHeight: Int
    fun isModelLoaded(): Boolean
    fun estimate(frame: Bitmap): DepthFrame
    fun close()
}

class TfliteDepthEngine(
    context: Context,
    assetPath: String = "models/midas_v21_small.tflite",
    override val inputWidth: Int = 256,
    override val inputHeight: Int = 256,
) : DepthEngine {

    private var interpreter: Interpreter? = null
    private var gpuDelegate: GpuDelegate? = null
    private val inputBuffer: ByteBuffer =
        ByteBuffer.allocateDirect(4 * inputWidth * inputHeight * 3).order(ByteOrder.nativeOrder())
    private val outputBuffer: ByteBuffer =
        ByteBuffer.allocateDirect(4 * inputWidth * inputHeight).order(ByteOrder.nativeOrder())
    private val intPixels = IntArray(inputWidth * inputHeight)
    private val depthBytes = ByteArray(inputWidth * inputHeight)

    init {
        try {
            val fd = context.assets.openFd(assetPath)
            val modelBuf = FileInputStream(fd.fileDescriptor).channel.map(
                FileChannel.MapMode.READ_ONLY,
                fd.startOffset,
                fd.declaredLength,
            )
            val opts = Interpreter.Options().apply {
                numThreads = 4
                val compat = CompatibilityList()
                if (compat.isDelegateSupportedOnThisDevice) {
                    gpuDelegate = GpuDelegate(compat.bestOptionsForThisDevice)
                    addDelegate(gpuDelegate)
                    Log.i(TAG, "LiteRT GPU Delegate enabled for depth model")
                } else {
                    Log.i(TAG, "Falling back to CPU threads for depth model")
                }
            }
            interpreter = Interpreter(modelBuf, opts)
            Log.i(TAG, "Loaded depth model: $assetPath")
        } catch (e: Exception) {
            Log.w(TAG, "Depth model not bundled ($assetPath); using fallback gradient: ${e.message}")
        }
    }

    override fun isModelLoaded(): Boolean = interpreter != null

    override fun estimate(frame: Bitmap): DepthFrame {
        val t0 = System.nanoTime()
        val interp = interpreter
        if (interp == null) {
            // Safe fallback depth map (radial center-forward) when model asset is absent
            for (y in 0 until inputHeight) {
                val dy = (y.toFloat() / inputHeight - 0.5f) * 2f
                for (x in 0 until inputWidth) {
                    val dx = (x.toFloat() / inputWidth - 0.5f) * 2f
                    val d = (1f - (dx * dx + dy * dy).coerceIn(0f, 1f)) * 255f
                    depthBytes[y * inputWidth + x] = d.toInt().coerceIn(0, 255).toByte()
                }
            }
            return DepthFrame(inputWidth, inputHeight, depthBytes, (System.nanoTime() - t0) / 1e6f)
        }

        val scaled = if (frame.width == inputWidth && frame.height == inputHeight) {
            frame
        } else {
            Bitmap.createScaledBitmap(frame, inputWidth, inputHeight, true)
        }
        scaled.getPixels(intPixels, 0, inputWidth, 0, 0, inputWidth, inputHeight)

        // Normalize RGB with MiDaS ImageNet mean/std
        inputBuffer.rewind()
        for (px in intPixels) {
            val r = (((px shr 16) and 0xFF) / 255f - 0.485f) / 0.229f
            val g = (((px shr 8) and 0xFF) / 255f - 0.456f) / 0.224f
            val b = ((px and 0xFF) / 255f - 0.406f) / 0.225f
            inputBuffer.putFloat(r)
            inputBuffer.putFloat(g)
            inputBuffer.putFloat(b)
        }

        outputBuffer.rewind()
        interp.run(inputBuffer, outputBuffer)

        outputBuffer.rewind()
        var minV = Float.POSITIVE_INFINITY
        var maxV = Float.NEGATIVE_INFINITY
        val total = inputWidth * inputHeight
        for (i in 0 until total) {
            val v = outputBuffer.getFloat(i * 4)
            if (v < minV) minV = v
            if (v > maxV) maxV = v
        }
        val span = (maxV - minV).coerceAtLeast(1e-5f)
        for (i in 0 until total) {
            val norm = ((outputBuffer.getFloat(i * 4) - minV) / span * 255f).toInt().coerceIn(0, 255)
            depthBytes[i] = norm.toByte()
        }

        if (scaled !== frame) scaled.recycle()
        return DepthFrame(inputWidth, inputHeight, depthBytes, (System.nanoTime() - t0) / 1e6f)
    }

    override fun close() {
        interpreter?.close()
        interpreter = null
        gpuDelegate?.close()
        gpuDelegate = null
    }

    companion object {
        private const val TAG = "TfliteDepthEngine"
    }
}
