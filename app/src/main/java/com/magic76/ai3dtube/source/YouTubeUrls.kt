package com.magic76.ai3dtube.source

import java.net.URI
import java.util.Locale

internal object YouTubeUrls {
    private val hosts = setOf("youtube.com", "www.youtube.com", "m.youtube.com", "youtu.be", "www.youtu.be")
    private val videoId = Regex("[A-Za-z0-9_-]{11}")

    private fun parse(input: String): URI? = try {
        URI(input.trim())
    } catch (_: IllegalArgumentException) {
        null
    } catch (_: java.net.URISyntaxException) {
        null
    }

    // Claim malformed links on known YouTube hosts too, so they cannot fall through
    // to DirectUrlSource and feed HTML to ExoPlayer.
    fun supports(input: String): Boolean {
        val uri = parse(input) ?: return false
        return uri.scheme?.lowercase(Locale.ROOT) in setOf("http", "https") &&
            uri.host?.lowercase(Locale.ROOT) in hosts
    }

    fun normalize(input: String): String {
        val uri = parse(input)
        require(uri != null && supports(input) && uri.userInfo == null && uri.port == -1) {
            "Invalid YouTube URL"
        }
        val host = uri.host.lowercase(Locale.ROOT)
        val parts = uri.path.orEmpty().split('/').filter { it.isNotEmpty() }
        val id = when {
            host == "youtu.be" || host == "www.youtu.be" -> parts.singleOrNull()
            parts == listOf("watch") -> uri.rawQuery.orEmpty().split('&')
                .filter { it.startsWith("v=") }.singleOrNull()?.substringAfter('=')
            parts.size == 2 && parts[0] == "shorts" -> parts[1]
            else -> null
        }
        require(id != null && videoId.matches(id)) { "Expected a YouTube watch, Shorts or youtu.be video URL" }
        return "https://www.youtube.com/watch?v=$id"
    }
}
