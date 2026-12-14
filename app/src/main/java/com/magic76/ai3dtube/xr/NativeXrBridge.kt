package com.magic76.ai3dtube.xr

import android.app.Activity

/**
 * JNI bridge for Module 3 (Workstream C: Native OpenXR Stereo Cinema Renderer).
 */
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
}
