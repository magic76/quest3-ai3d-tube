package com.magic76.ai3dtube.depth

import android.content.Context
import android.graphics.Bitmap
import android.util.Log
import org.tensorflow.lite.DataType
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
    private val preferGpu: Boolean = false,
) : DepthEngine {

    private var interpreter: Interpreter? = null
    private var gpuDelegate: GpuDelegate? = null
    private val inputBuffer: ByteBuffer =
        ByteBuffer.allocateDirect(4 * inputWidth * inputHeight * 3).order(ByteOrder.nativeOrder())
    private val inputFloats = inputBuffer.asFloatBuffer()
    private val outputBuffer: ByteBuffer =
        ByteBuffer.allocateDirect(4 * inputWidth * inputHeight).order(ByteOrder.nativeOrder())
    private val outputFloats = outputBuffer.asFloatBuffer()
    private val intPixels = IntArray(inputWidth * inputHeight)
    private val depthBytes = ByteArray(inputWidth * inputHeight)
    private val rLut = FloatArray(256) { (it / 255f - 0.485f) / 0.229f }
    private val gLut = FloatArray(256) { (it / 255f - 0.456f) / 0.224f }
    private val bLut = FloatArray(256) { (it / 255f - 0.406f) / 0.225f }

    // Legacy MainActivity uses a migrating coroutine; CPU by default. GPU is opt-in
    // for callers that construct, estimate and close on the same dedicated thread.
    private val owner = Thread.currentThread()
    private var model: ByteBuffer? = null
    private var backend = "none"

    init {
        try {
            model = context.assets.openFd(assetPath).use { fd ->
                FileInputStream(fd.fileDescriptor).channel.use { channel ->
                    channel.map(FileChannel.MapMode.READ_ONLY, fd.startOffset, fd.declaredLength)
                }
            }
            if (preferGpu) {
                try {
                    val compat = CompatibilityList()
                    val gpuOpts = if (compat.isDelegateSupportedOnThisDevice) {
                        compat.bestOptionsForThisDevice
                    } else {
                        Log.i(TAG, "CompatibilityList returned false; probing explicit FP16 GPU delegate")
                        GpuDelegate.Options().apply {
                            setPrecisionLossAllowed(true)
                            setInferencePreference(GpuDelegate.Options.INFERENCE_PREFERENCE_SUSTAINED_SPEED)
                        }
                    }
                    // Cache compiled OpenCL GPU shader graph on Quest 3 storage (4s cold start -> <0.3s)
                    try {
                        gpuOpts.setSerializationParams(context.cacheDir.absolutePath, "midas_v21_small_fp16")
                    } catch (se: Throwable) {
                        Log.w(TAG, "GPU serialization cache unsupported: ${se.message}")
                    }
                    gpuDelegate = GpuDelegate(gpuOpts)
                    openInterpreter(true)
                } catch (e: Exception) {
                    Log.w(TAG, "GPU model initialization failed; falling back to CPU: ${e.message}")
                    releaseInterpreter()
                }
            }
            if (interpreter == null) openInterpreter(false)
            Log.i(TAG, "Loaded depth model: $assetPath backend=$backend")
        } catch (e: Exception) {
            releaseInterpreter()
            Log.e(TAG, "Depth model unavailable ($assetPath)", e)
        }
    }

    private fun openInterpreter(gpu: Boolean) {
        val opts = Interpreter.Options().apply {
            numThreads = if (gpu) 4 else 2
            if (gpu) addDelegate(checkNotNull(gpuDelegate))
        }
        val loaded = Interpreter(checkNotNull(model), opts)
        try {
            loaded.allocateTensors()
            val input = loaded.getInputTensor(0)
            val output = loaded.getOutputTensor(0)
            require(loaded.inputTensorCount == 1 && loaded.outputTensorCount == 1)
            require(input.dataType() == DataType.FLOAT32 &&
                input.shape().contentEquals(intArrayOf(1, inputHeight, inputWidth, 3)))
            require(output.dataType() == DataType.FLOAT32 &&
                output.shape().contentEquals(intArrayOf(1, inputHeight, inputWidth)))
            interpreter = loaded
            backend = if (gpu) "GPU" else "CPU"
        } catch (e: Exception) {
            loaded.close()
            throw e
        }
    }

    private fun releaseInterpreter() {
        try { interpreter?.close() } finally {
            interpreter = null
            try { gpuDelegate?.close() } finally {
                gpuDelegate = null
                backend = "none"
            }
        }
    }

    private fun requireOwnerIfGpu() {
        check(gpuDelegate == null || Thread.currentThread() === owner) {
            "GPU depth engine must run on its construction thread"
        }
    }

    @Synchronized
    override fun isModelLoaded(): Boolean = interpreter != null

    @Synchronized
    override fun estimate(frame: Bitmap): DepthFrame {
        requireOwnerIfGpu()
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
        try {
            scaled.getPixels(intPixels, 0, inputWidth, 0, 0, inputWidth, inputHeight)
        } finally {
            if (scaled !== frame) scaled.recycle()
        }

        // Normalize RGB with precomputed MiDaS ImageNet LUT
        inputFloats.rewind()
        for (px in intPixels) {
            inputFloats.put(rLut[(px shr 16) and 0xFF])
            inputFloats.put(gLut[(px shr 8) and 0xFF])
            inputFloats.put(bLut[px and 0xFF])
        }
        return runPreparedInput(interp, t0)
    }

    /** Zero-Bitmap fast path: directly reads 256x256 RGBA8888 bytes into FloatBuffer via LUT. */
    @Synchronized
    fun estimateRgba(rgba: ByteArray): DepthFrame {
        requireOwnerIfGpu()
        val t0 = System.nanoTime()
        val interp = interpreter ?: return estimate(Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888))
        val total = inputWidth * inputHeight
        require(rgba.size == total * 4)
        inputFloats.rewind()
        var j = 0
        for (i in 0 until total) {
            inputFloats.put(rLut[rgba[j].toInt() and 0xFF])
            inputFloats.put(gLut[rgba[j + 1].toInt() and 0xFF])
            inputFloats.put(bLut[rgba[j + 2].toInt() and 0xFF])
            j += 4
        }
        return runPreparedInput(interp, t0)
    }

    private fun runPreparedInput(interp: Interpreter, t0: Long): DepthFrame {
        inputBuffer.rewind()
        outputBuffer.rewind()
        try {
            interp.run(inputBuffer, outputBuffer)
        } catch (e: Exception) {
            if (gpuDelegate == null) {
                releaseInterpreter()
                Log.e(TAG, "CPU depth inference failed", e)
                throw e
            }
            Log.w(TAG, "GPU inference failed; trying CPU", e)
            releaseInterpreter()
            try {
                openInterpreter(false)
                inputBuffer.rewind()
                outputBuffer.rewind()
                checkNotNull(interpreter).run(inputBuffer, outputBuffer)
            } catch (cpuError: Exception) {
                releaseInterpreter()
                Log.e(TAG, "CPU fallback inference failed", cpuError)
                throw cpuError
            }
        }

        outputFloats.rewind()
        var minV = Float.POSITIVE_INFINITY
        var maxV = Float.NEGATIVE_INFINITY
        val total = inputWidth * inputHeight
        for (i in 0 until total) {
            val v = outputFloats.get(i)
            check(v.isFinite()) { "Non-finite model depth output" }
            if (v < minV) minV = v
            if (v > maxV) maxV = v
        }
        val invSpan = 255f / (maxV - minV).coerceAtLeast(1e-5f)
        for (i in 0 until total) {
            val norm = ((outputFloats.get(i) - minV) * invSpan).toInt().coerceIn(0, 255)
            depthBytes[i] = norm.toByte()
        }

        return DepthFrame(inputWidth, inputHeight, depthBytes, (System.nanoTime() - t0) / 1e6f)
    }

    @Synchronized
    override fun close() {
        requireOwnerIfGpu()
        releaseInterpreter()
        model = null
    }

    companion object {
        private const val TAG = "TfliteDepthEngine"
    }
}
