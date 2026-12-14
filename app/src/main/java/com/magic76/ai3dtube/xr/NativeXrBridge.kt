package com.magic76.ai3dtube.xr

import android.app.Activity
import android.graphics.SurfaceTexture
import android.util.Log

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
    external fun nativeSetPlayingState(playing: Boolean)
    external fun nativeSetQualityTier(tier: Int)
    external fun nativeUploadPickerRgba(width: Int, height: Int, rgba: ByteArray)
    external fun nativeSetPickerVisible(visible: Boolean)
    external fun nativeUploadHudRgba(width: Int, height: Int, rgba: ByteArray)
    external fun nativeIsHudVisible(): Boolean
    external fun nativeIsPickerVisible(): Boolean
    external fun nativeSetKeyboardVisible(visible: Boolean)
    external fun nativeIsKeyboardVisible(): Boolean
    external fun nativeGetScreenWidth(): Float
    external fun nativeGetCurvedScreen(): Boolean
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
    private external fun nativeSetFrameSamplingEnabled(enabled: Boolean): Long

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

    private class Registration(val callback: FrameCallback, val epoch: Long)
    @Volatile private var registration: Registration? = null

    /**
     * Optional: runs serially on a native background worker, never the EGL
     * thread. Slow consumers drop frames, not XR submissions. Unregister with
     * null before stopping; nativeStop joins the worker before returning.
     * A callback already executing may finish after unregister. Do not call
     * nativeStop from inside the callback, and coordinate engine cleanup.
     */
    @Synchronized
    fun setFrameCallback(callback: FrameCallback?) {
        registration = null
        val epoch = nativeSetFrameSamplingEnabled(callback != null)
        registration = callback?.let { Registration(it, epoch) }
    }

    const val GESTURE_PLAY_PAUSE = 1
    const val GESTURE_REWIND_10S = 2
    const val GESTURE_FORWARD_10S = 3
    const val GESTURE_CYCLE_QUALITY = 4
    const val GESTURE_OPEN_PICKER = 5
    const val GESTURE_OPEN_KEYBOARD = 6
    const val GESTURE_PAGE_PREV = 7
    const val GESTURE_PAGE_NEXT = 8
    const val GESTURE_PICK_TAB_BASE = 20
    const val GESTURE_PICK_VIDEO_BASE = 30
    const val GESTURE_SEEK_PERCENT_BASE = 100
    const val GESTURE_KB_KEY_BASE = 300

    fun interface GestureCallback {
        fun onGestureAction(action: Int)
    }

    @Volatile private var gestureCallback: GestureCallback? = null

    fun setGestureCallback(callback: GestureCallback?) {
        gestureCallback = callback
    }

    @Suppress("unused")
    private fun onNativeGestureAction(action: Int) {
        try {
            gestureCallback?.onGestureAction(action)
        } catch (e: Exception) {
            Log.e("AI3DTubeXR", "Gesture callback failed", e)
        }
    }

    @Suppress("unused")
    private fun onNativeVideoFrame(rgba: ByteArray, timestampNs: Long, epoch: Long) {
        val target = registration ?: return
        if (target.epoch != epoch) return
        try {
            target.callback.onFrame(rgba, timestampNs)
        } catch (e: Exception) {
            Log.e("AI3DTubeXR", "Frame consumer failed", e)
        }
    }

}
