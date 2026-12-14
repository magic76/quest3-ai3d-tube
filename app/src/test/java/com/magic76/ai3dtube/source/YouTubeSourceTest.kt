package com.magic76.ai3dtube.source

import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Test
import java.io.IOException

class YouTubeSourceTest {
    private val id = "BaW_jenozKc"
    private val canonical = "https://www.youtube.com/watch?v=$id"

    @Test fun normalizesWatchShortAndShorts() {
        listOf(
            canonical + "&t=10",
            "https://youtu.be/$id?si=abc",
            "https://www.youtube.com/shorts/$id",
            "https://m.youtube.com/watch?v=$id",
        ).forEach { assertEquals(canonical, YouTubeUrls.normalize(it)) }
    }

    @Test fun rejectsMalformedAndNonVideoLinks() {
        listOf(
            "https://www.youtube.com/playlist?list=abc",
            "https://youtu.be/not-valid",
            "https://www.youtube.com/watch?v=$id&v=$id",
            "https://user@youtube.com/watch?v=$id",
            "https://youtube.com.evil.example/watch?v=$id",
        ).forEach { url ->
            assertThrows(IllegalArgumentException::class.java) { YouTubeUrls.normalize(url) }
        }
    }

    @Test fun registryRejectsInvalidYouTubeBeforeDirectFallback() = runBlocking {
        try {
            VideoSourceRegistry().resolve("https://www.youtube.com/playlist?list=abc")
            fail("YouTube webpage must not be handed to ExoPlayer")
        } catch (_: IllegalArgumentException) { }
        val direct = "https://example.org/movie.mp4"
        assertEquals(direct, VideoSourceRegistry().resolve(direct).streamUrl)
    }

    @Test fun qualityPrefersHighestMuxedUpTo1080() {
        val result = selectYouTubeStream("video", false, listOf(
            MuxedVideo("https://example.org/720", 1280, 720),
            MuxedVideo("https://example.org/1080", 1920, 1080),
            MuxedVideo("https://example.org/2160", 3840, 2160),
        ), "https://example.org/index.m3u8")
        assertEquals(1080, result.height)
        assertTrue(result.streamUrl.endsWith("/1080"))
    }

    @Test fun adaptiveHlsBeforeLowResolutionAndForLive() {
        val hls = "https://example.org/index.m3u8"
        val low = listOf(MuxedVideo("https://example.org/360", 640, 360))
        assertEquals(hls, selectYouTubeStream("video", false, low, hls).streamUrl)
        assertTrue(selectYouTubeStream("live", true, low, hls).isLive)
        assertEquals(360, selectYouTubeStream("video", false, low, null).height)
        assertThrows(IOException::class.java) {
            selectYouTubeStream("video", false, emptyList(), null)
        }
    }

    @Test fun blankSearchDoesNotRequireNetwork() = runBlocking {
        assertTrue(YouTubeSearchService().search("  ").isEmpty())
    }
}
