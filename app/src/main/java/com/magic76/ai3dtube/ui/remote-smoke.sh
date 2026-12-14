#!/usr/bin/env bash
# Host JVM HTTP smoke; no APK/device required. Needs JDK 17 and Kotlin with coroutines.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
kotlinc_bin="$(command -v kotlinc)"
kotlin_lib="$(cd "$(dirname "$(readlink -f "$kotlinc_bin" 2>/dev/null || printf '%s' "$kotlinc_bin")")/../lib" && pwd)"
coroutines="${COROUTINES_JAR:-$kotlin_lib/kotlinx-coroutines-core-jvm.jar}"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/Smoke.kt" <<'KOTLIN'
import com.magic76.ai3dtube.ui.*
import kotlinx.coroutines.asCoroutineDispatcher
import java.net.ServerSocket
import java.net.Socket
import java.net.URLEncoder
import java.util.concurrent.Executors

fun main() {
    val port = ServerSocket(0).use { it.localPort }
    val main = Executors.newSingleThreadExecutor { r -> Thread(r, "fake-player-main") }.asCoroutineDispatcher()
    var state = ControlState()
    var playback = RemotePlaybackState(true, 0, 120000)
    fun checkMain() = check(Thread.currentThread().name == "fake-player-main")
    val server = RemoteControlServer(
        port = port,
        getState = { checkMain(); state },
        onPlayUrl = { checkMain(); state = state.copy(currentUrl = it) },
        onUpdate3d = { enabled, strength ->
            checkMain()
            state = state.copy(mode3d = enabled ?: state.mode3d, depthStrength = strength ?: state.depthStrength)
        },
        onSearch = { q ->
            check(Thread.currentThread().name != "fake-player-main")
            check(q == "cats & dogs")
            listOf(RemoteSearchResult("Cat \"video\"\n", "https://youtu.be/example", null, 75))
        },
        onPlayPause = { checkMain(); playback = playback.copy(isPlaying = !playback.isPlaying) },
        onSeek = { checkMain(); playback = playback.copy(positionMs = it) },
        onUpdateScreen = { d, w ->
            checkMain()
            state = state.copy(screenDistanceMeters = d ?: state.screenDistanceMeters,
                screenWidthMeters = w ?: state.screenWidthMeters)
        },
        getPlaybackState = { checkMain(); playback },
        mainDispatcher = main,
    )
    fun request(method: String, path: String, token: String? = null,
                pairing: String? = null, origin: String? = null, host: String = "127.0.0.1") =
        Socket("127.0.0.1", port).use { s ->
            s.soTimeout = 5000
            val headers = buildString {
                append(method + " " + path + " HTTP/1.1\r\nHost: " + host + ":" + port + "\r\n")
                if (token != null) append("Authorization: Bearer " + token + "\r\n")
                if (pairing != null) append("X-Pairing-Code: " + pairing + "\r\n")
                if (origin != null) append("Origin: " + origin + "\r\n")
                append("Connection: close\r\n\r\n")
            }
            s.getOutputStream().write(headers.toByteArray())
            val raw = s.getInputStream().bufferedReader().readText()
            raw.substringBefore("\r\n").split(" ")[1].toInt() to raw.substringAfter("\r\n\r\n")
        }
    fun expect(status: Int, response: Pair<Int, String>): String {
        check(response.first == status) { "Unexpected HTTP status " + response.first + ", expected " + status }
        return response.second
    }
    fun encode(value: String) = URLEncoder.encode(value, "UTF-8")
    try {
        server.start()
        val code = checkNotNull(server.pairingCode())
        val page = expect(200, request("GET", "/"))
        check(page.contains("Quest 3") && page.contains("pairForm") && page.contains("searchForm"))
        check(!page.contains(code))
        expect(401, request("POST", "/play-pause"))
        expect(401, request("GET", "/search?q=x"))
        expect(401, request("POST", "/3d?enabled=0"))
        expect(403, request("GET", "/", host = "evil.invalid"))
        expect(403, request("POST", "/pair", pairing = code, origin = "http://evil.invalid"))
        expect(401, request("POST", "/pair", pairing = "incorrect"))
        val pair = expect(200, request("POST", "/pair", pairing = code))
        val token = checkNotNull(Regex("\"token\":\"([^\"]+)\"").find(pair)).groupValues[1]
        check(server.pairingCode() == null)
        expect(401, request("POST", "/pair", pairing = code))
        check(expect(200, request("GET", "/status", token)).contains("\"durationMs\":120000"))
        // Legacy local caller still works without a token.
        check(expect(200, request("GET", "/status")).contains("\"mode3d\":true"))
        val search = expect(200, request("GET", "/search?q=" + encode("cats & dogs"), token))
        check(search.contains("\"durationSec\":75") && search.contains("\"thumbnailUrl\":null"))
        check(search.contains("Cat \\\"video\\\"\\u000a"))
        val video = "https://youtu.be/example"
        expect(200, request("POST", "/play?url=" + encode(video), token))
        check(expect(200, request("GET", "/status", token)).contains(video))
        check(expect(200, request("POST", "/play-pause", token)).contains("\"isPlaying\":false"))
        check(expect(200, request("POST", "/seek?ms=180000", token)).contains("\"positionMs\":120000"))
        check(expect(200, request("POST", "/3d?enabled=0&strength=0.2", token)).contains("\"depthStrength\":0.08"))
        check(expect(200, request("POST", "/screen?dist=4.2&width=5", token)).contains("\"screenWidthMeters\":5.0"))
        expect(400, request("POST", "/screen?dist=NaN", token))
        expect(400, request("POST", "/3d?strength=Infinity", token))
        expect(400, request("POST", "/seek?ms=-1", token))
        expect(400, request("POST", "/play?url=file%3A%2F%2F%2Fetc%2Fpasswd", token))
        expect(405, request("GET", "/play-pause", token))
        expect(200, request("POST", "/unpair", token))
        expect(401, request("GET", "/status", token, origin = "http://127.0.0.1:" + port))
        check(server.resetPairing() != code)
        println("PASS: mobile entry, pairing, origin, search, playback, 3D, geometry, validation, revocation")
    } finally {
        server.stop()
        main.close()
    }
}
KOTLIN
kotlinc "$here/ControlState.kt" "$here/RemoteControlServer.kt" "$here/RemotePage.kt" "$tmp/Smoke.kt" \
  -cp "$coroutines" -include-runtime -d "$tmp/smoke.jar"
java -cp "$tmp/smoke.jar:$coroutines" SmokeKt
