package com.magic76.ai3dtube.source

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.schabi.newpipe.extractor.MediaFormat
import org.schabi.newpipe.extractor.NewPipe
import org.schabi.newpipe.extractor.ServiceList
import org.schabi.newpipe.extractor.downloader.Downloader
import org.schabi.newpipe.extractor.downloader.Request
import org.schabi.newpipe.extractor.downloader.Response
import org.schabi.newpipe.extractor.search.SearchInfo
import org.schabi.newpipe.extractor.stream.ContentAvailability
import org.schabi.newpipe.extractor.stream.DeliveryMethod
import org.schabi.newpipe.extractor.stream.StreamExtractor
import org.schabi.newpipe.extractor.stream.StreamInfo
import org.schabi.newpipe.extractor.stream.StreamInfoItem
import org.schabi.newpipe.extractor.stream.StreamType
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/** Anonymous HTTP transport; no user credentials, cookies or proxy overrides. */
private object PublicDownloader : Downloader() {
    override fun execute(request: Request): Response {
        val connection = URL(request.url()).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 20_000
            connection.requestMethod = request.httpMethod()
            connection.instanceFollowRedirects = true
            request.headers().forEach { (name, values) ->
                if (!name.equals("Cookie", true) && !name.equals("Authorization", true)) {
                    values.forEach { connection.addRequestProperty(name, it) }
                }
            }
            request.dataToSend()?.let { data ->
                connection.doOutput = true
                connection.outputStream.use { it.write(data) }
            }
            val status = connection.responseCode
            if (status == 401 || status == 403 || status == 429) {
                throw IOException("YouTube request rejected (HTTP $status)")
            }
            val body = if (request.httpMethod() == "HEAD") "" else {
                val input = if (status >= 400) connection.errorStream else connection.inputStream
                input?.bufferedReader(Charsets.UTF_8)?.use { it.readText() }.orEmpty()
            }
            val headers = connection.headerFields.filterKeys { it != null }
            return Response(status, connection.responseMessage.orEmpty(), headers, body, connection.url.toString())
        } finally {
            connection.disconnect()
        }
    }
}

private object YouTubeExtractor {
    // Kotlin object initialization is synchronized and shared by playback and search.
    init { NewPipe.init(PublicDownloader) }

    fun stream(url: String): StreamInfo = StreamInfo.getInfo(ServiceList.YouTube, url)
    fun search(query: String): SearchInfo = SearchInfo.getInfo(ServiceList.YouTube, ServiceList.YouTube.searchQHFactory.fromQuery(query))
}

internal data class MuxedVideo(val url: String, val width: Int, val height: Int)

internal fun selectYouTubeStream(
    title: String,
    isLive: Boolean,
    mp4: List<MuxedVideo>,
    hlsUrl: String?,
    videoOnly: List<MuxedVideo> = emptyList(),
    audioUrl: String? = null,
    maxHeight: Int = 2160,
): ResolvedStream {
    val hls = hlsUrl?.takeIf { it.startsWith("https://") }
    if (hls != null && isLive) {
        return ResolvedStream(title, hls, true, width = 0, height = 0)
    }
    // Prefer crisp adaptive video (up to maxHeight: 1080p / 1440p 2K / 2160p 4K) + best audio
    if (!isLive && !audioUrl.isNullOrBlank() && audioUrl.startsWith("https://")) {
        val bestVo = videoOnly.filter { it.height in 480..maxHeight && it.width > 0 && it.url.startsWith("https://") }
            .maxByOrNull { it.height }
        if (bestVo != null) {
            return ResolvedStream(title, bestVo.url, false, bestVo.width, bestVo.height, audioStreamUrl = audioUrl)
        }
    }
    val best = mp4.filter { it.height in 1..maxHeight && it.width > 0 && it.url.startsWith("https://") }
        .maxByOrNull { it.height }
    if (hls != null && (best == null || best.height < 720)) {
        return ResolvedStream(title, hls, isLive, width = 0, height = 0)
    }
    if (best != null && !isLive) {
        return ResolvedStream(title, best.url, false, best.width, best.height)
    }
    throw IOException("No compatible public MP4/HLS/DASH stream available")
}

class YouTubeSource : VideoSource {
    override fun supports(inputUrl: String): Boolean = YouTubeUrls.supports(inputUrl)

    override suspend fun resolve(inputUrl: String, maxHeight: Int): ResolvedStream = withContext(Dispatchers.IO) {
        val info = YouTubeExtractor.stream(YouTubeUrls.normalize(inputUrl))
        require((info.contentAvailability == ContentAvailability.AVAILABLE ||
            info.contentAvailability == ContentAvailability.UNKNOWN) &&
            info.ageLimit == 0 &&
            info.privacy == StreamExtractor.Privacy.PUBLIC) {
            "Only unrestricted public YouTube videos are supported"
        }
        val live = info.streamType == StreamType.LIVE_STREAM
        val mp4 = info.videoStreams.filter {
            it.isUrl && !it.isVideoOnly && it.format == MediaFormat.MPEG_4 &&
                it.deliveryMethod == DeliveryMethod.PROGRESSIVE_HTTP
        }.map { MuxedVideo(it.content, it.width, it.height) }
        val videoOnly = info.videoOnlyStreams.filter {
            it.isUrl && (it.format == MediaFormat.MPEG_4 || it.format == MediaFormat.WEBM) &&
                it.deliveryMethod == DeliveryMethod.PROGRESSIVE_HTTP
        }.sortedWith(compareByDescending<org.schabi.newpipe.extractor.stream.VideoStream> { it.format == MediaFormat.MPEG_4 }.thenByDescending { it.height })
            .map { MuxedVideo(it.content, it.width, it.height) }
        val bestAudio = info.audioStreams.filter {
            it.isUrl && it.deliveryMethod == DeliveryMethod.PROGRESSIVE_HTTP && it.content.startsWith("https://")
        }.sortedWith(compareByDescending<org.schabi.newpipe.extractor.stream.AudioStream> { it.format == MediaFormat.M4A }.thenByDescending { it.averageBitrate })
            .firstOrNull()?.content
        val related = info.relatedItems.asSequence()
            .filterIsInstance<StreamInfoItem>()
            .filter {
                it.contentAvailability == ContentAvailability.AVAILABLE ||
                    it.contentAvailability == ContentAvailability.UNKNOWN
            }
            .mapNotNull { item ->
                val url = try {
                    YouTubeUrls.normalize(item.url)
                } catch (_: IllegalArgumentException) {
                    return@mapNotNull null
                }
                YouTubeSearchResult(
                    title = item.name,
                    url = url,
                    thumbnailUrl = item.thumbnails.maxByOrNull { it.width }?.url.orEmpty(),
                    durationSec = item.duration.takeIf { d -> d >= 0 && item.streamType != StreamType.LIVE_STREAM },
                )
            }
            .distinctBy { it.url }
            .take(24)
            .toList()
        selectYouTubeStream(info.name, live, mp4, info.hlsUrl, videoOnly, bestAudio, maxHeight)
            .copy(relatedItems = related)
    }
}

/** Stable Workstream D contract. An absent thumbnail is represented by an empty URL. */
data class YouTubeSearchResult(
    val title: String,
    val url: String,
    val thumbnailUrl: String,
    val durationSec: Long?,
)

class YouTubeSearchService {
    suspend fun search(query: String): List<YouTubeSearchResult> = withContext(Dispatchers.IO) {
        val keyword = query.trim()
        if (keyword.isEmpty()) return@withContext emptyList()
        YouTubeExtractor.search(keyword).relatedItems.asSequence()
            .filterIsInstance<StreamInfoItem>()
            .filter { it.contentAvailability == ContentAvailability.AVAILABLE ||
                it.contentAvailability == ContentAvailability.UNKNOWN }
            .mapNotNull { item ->
                val url = try {
                    YouTubeUrls.normalize(item.url)
                } catch (_: IllegalArgumentException) {
                    return@mapNotNull null
                }
                YouTubeSearchResult(
                    title = item.name,
                    url = url,
                    thumbnailUrl = item.thumbnails.maxByOrNull { it.width }?.url.orEmpty(),
                    durationSec = item.duration.takeIf { it >= 0 && item.streamType != StreamType.LIVE_STREAM },
                )
            }
            .distinctBy { it.url }
            .take(24)
            .toList()
    }
}
