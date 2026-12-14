package com.magic76.ai3dtube.xr

import android.app.Activity
import android.graphics.SurfaceTexture
import android.util.Log
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/** JNI bridge. EGL and SurfaceTexture operations belong to the native XR thread. */
object NativeXrBridge {
    init {
        System.loadLibrary("ai3dtube_xr")
    }

    external fun nativeStart(activity: Activity): Boolean
    external fun nativeStop()
    external fun nativeGetVideoTextureId(): Int
    external fun nativeUploadDepthMap(width: Int, height: Int, data: ByteArray)
    external fun nativeSet3dParams(enabled: Boolean, strength: Float)
    external fun nativeSetScreenGeometry(distanceMeters: Float, widthMeters: Float)
    external fun nativeNotifyVideoFrameAvailable()

    /**
     * Requests registration and returns the EGL-owned texture once ready (poll on
     * the main thread with delay). Do NOT create a second SurfaceTexture from its
     * GL name or call updateTexImage/release on the returned object.
     * Set a frame listener calling nativeNotifyVideoFrameAvailable(), wrap it in
     * a Surface and attach that Surface to the player. Clear the player surface,
     * remove the listener and release the Surface before nativeReleaseVideoSurfaceTexture().
     */
    external fun nativeRegisterVideoSurfaceTexture(): SurfaceTexture?
    /** Invalidates registration; EGL thread releases the texture. Call before nativeStop. */
    external fun nativeReleaseVideoSurfaceTexture()
    external fun nativeSetCurvedScreen(enabled: Boolean)
    external fun nativeGetMode3d(): Boolean
    external fun nativeGetDepthStrength(): Float
    private external fun nativeSetFrameSamplingEnabled(enabled: Boolean)

    const val FRAME_WIDTH = 256
    const val FRAME_HEIGHT = 256
    const val FRAME_STRIDE = FRAME_WIDTH * 4

    /**
     * RGBA8888, 256×256, top-left origin, rows left-to-right/top-to-bottom,
     * stride 1024 bytes, no padding, alpha 255. Timestamp is SurfaceTexture's
     * producer timestamp in ns (not wall clock). Array is owned by the receiver
     * and may be retained. At most 25 samples/s; no backlog.
     */
    fun interface FrameCallback {
        fun onFrame(rgba: ByteArray, timestampNs: Long)
    }

    private class Registration(val callback: FrameCallback)
    @Volatile private var registration: Registration? = null
    private val busy = AtomicBoolean(false)
    private val executor = Executors.newSingleThreadExecutor { task ->
        Thread(task, "AI3DTube-frame-consumer").apply { isDaemon = true }
    }

    /**
     * Optional. Callback runs serially on a background worker, never the EGL
     * thread. Slow consumers drop frames. Unregister with null before stopping
     * or closing B's engine; a callback already executing may finish afterwards.
     * Coordinate engine cleanup with its worker; do not block the EGL thread.
     */
    @Synchronized
    fun setFrameCallback(callback: FrameCallback?) {
        registration = callback?.let { Registration(it) }
        nativeSetFrameSamplingEnabled(callback != null)
    }

    // JNI entry point: just a bounded dispatch; never invoke user code here.
    @Suppress("unused")
    private fun onNativeVideoFrame(rgba: ByteArray, timestampNs: Long) {
        val target = registration ?: return
        if (!busy.compareAndSet(false, true)) return
        try {
            executor.execute {
                try {
                    if (registration === target) target.callback.onFrame(rgba, timestampNs)
                } catch (e: Exception) {
                    Log.e("AI3DTubeXR", "Frame consumer failed", e)
                } finally {
                    busy.set(false)
                }
            }
        } catch (e: RuntimeException) {
            busy.set(false)
            Log.e("AI3DTubeXR", "Frame dispatch failed", e)
        }
    }
}
