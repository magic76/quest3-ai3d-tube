package com.magic76.ai3dtube.source

/**
 * Contract for Module 1 (Workstream A: Video Source & YouTube Extractor).
 * Implementations resolve a user-provided URL (YouTube link, Shorts, live stream,
 * or direct MP4/HLS URL) into a playable media stream for ExoPlayer.
 */
data class ResolvedStream(
    val title: String,
    val streamUrl: String,
    val isLive: Boolean = false,
    val width: Int = 1920,
    val height: Int = 1080,
)

interface VideoSource {
    fun supports(inputUrl: String): Boolean
    suspend fun resolve(inputUrl: String): ResolvedStream
}

/**
 * Stage 1 baseline source: passes direct MP4/HLS/DASH URLs straight to ExoPlayer.
 * Workstream A should add YouTubeSource (e.g. NewPipeExtractor) ahead of this fallback.
 */
class DirectUrlSource : VideoSource {
    override fun supports(inputUrl: String): Boolean =
        inputUrl.startsWith("http://", ignoreCase = true) ||
            inputUrl.startsWith("https://", ignoreCase = true)

    override suspend fun resolve(inputUrl: String): ResolvedStream {
        return ResolvedStream(
            title = inputUrl.substringAfterLast('/').ifBlank { "Direct Video" },
            streamUrl = inputUrl,
        )
    }
}

class VideoSourceRegistry(
    private val sources: List<VideoSource> = listOf(DirectUrlSource()),
) {
    suspend fun resolve(inputUrl: String): ResolvedStream {
        val handler = sources.firstOrNull { it.supports(inputUrl) }
            ?: throw IllegalArgumentException("Unsupported URL: $inputUrl")
        return handler.resolve(inputUrl)
    }
}
