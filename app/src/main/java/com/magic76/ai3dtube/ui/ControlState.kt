package com.magic76.ai3dtube.ui

/**
 * Shared runtime control state for Module 4 (Workstream D: VR UI & Remote Bridge).
 */
data class ControlState(
    val currentUrl: String = DEFAULT_SAMPLE_URL,
    val mode3d: Boolean = true,
    val depthStrength: Float = 0.012f, // Comfortable natural 3D depth (prevents eye strain)
    val screenDistanceMeters: Float = 3.2f,
    val screenWidthMeters: Float = 3.6f,
    val isPlaying: Boolean = true,
) {
    companion object {
        const val DEFAULT_SAMPLE_URL =
            "https://commondatastorage.googleapis.com/gtv-videos-bucket/sample/BigBuckBunny.mp4"
    }
}
