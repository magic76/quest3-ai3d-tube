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
    val audioStreamUrl: String? = null,
    val relatedItems: List<YouTubeSearchResult> = emptyList(),
)

interface VideoSource {
    fun supports(inputUrl: String): Boolean
    suspend fun resolve(inputUrl: String, maxHeight: Int = 2160): ResolvedStream
}

/**
 * Fallback source: passes direct MP4/HLS/DASH URLs straight to ExoPlayer.
 */
class DirectUrlSource : VideoSource {
    override fun supports(inputUrl: String): Boolean =
        inputUrl.startsWith("http://", ignoreCase = true) ||
            inputUrl.startsWith("https://", ignoreCase = true)

    override suspend fun resolve(inputUrl: String, maxHeight: Int): ResolvedStream {
        return ResolvedStream(
            title = inputUrl.substringAfterLast('/').ifBlank { "Direct Video" },
            streamUrl = inputUrl,
        )
    }
}

class VideoSourceRegistry(
    private val sources: List<VideoSource> = listOf(YouTubeSource(), DirectUrlSource()),
) {
    suspend fun resolve(inputUrl: String, maxHeight: Int = 2160): ResolvedStream {
        val handler = sources.firstOrNull { it.supports(inputUrl) }
            ?: throw IllegalArgumentException("Unsupported URL: $inputUrl")
        return handler.resolve(inputUrl, maxHeight)
    }
}
