package com.magic76.ai3dtube.ui

import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.URI
import java.net.URLDecoder
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.Base64
import java.util.Locale
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

data class RemoteSearchResult(
    val title: String,
    val url: String,
    val thumbnailUrl: String? = null,
    val durationSec: Long? = null,
)

data class RemotePlaybackState(
    val isPlaying: Boolean,
    val positionMs: Long,
    val durationMs: Long?,
)

/**
 * LAN remote. Default is loopback only; opt into a specific private IPv4 interface
 * and display pairingCode() locally (never in a URL or log).
 * Existing constructor arguments and ControlState are unchanged.
 * Player/renderer callbacks and snapshots run on mainDispatcher, search on IO.
 */
class RemoteControlServer(
    private val port: Int = 8787,
    private val getState: () -> ControlState,
    private val onPlayUrl: (String) -> Unit,
    private val onUpdate3d: (Boolean?, Float?) -> Unit,
    private val onSearch: (suspend (String) -> List<RemoteSearchResult>)? = null,
    private val onPlayPause: (() -> Unit)? = null,
    private val onSeek: ((Long) -> Unit)? = null,
    private val onUpdateScreen: ((Float?, Float?) -> Unit)? = null,
    private val getPlaybackState: (() -> RemotePlaybackState)? = null,
    private val bindAddress: InetAddress = InetAddress.getByName("127.0.0.1"),
    private val mainDispatcher: CoroutineDispatcher = Dispatchers.Main.immediate,
    private val requirePairing: Boolean = true,
    private val getRecommended: (() -> List<RemoteSearchResult>)? = null,
) {
    private val random = SecureRandom()
    private var code: String? = null
    private var token: String? = null
    private var serverSocket: ServerSocket? = null
    private var pool: ThreadPoolExecutor? = null
    private val clients = mutableSetOf<Socket>()

    init {
        require(bindAddress.address.size == 4 &&
            (bindAddress.isLoopbackAddress || bindAddress.isSiteLocalAddress)) {
            "Remote must bind to loopback or a private IPv4 interface"
        }
    }

    private fun secret(): String = Base64.getUrlEncoder().withoutPadding()
        .encodeToString(ByteArray(16).also { random.nextBytes(it) })

    /** Local display only. Rotating/restarting revokes the previous session. */
    @Synchronized
    fun pairingCode(): String? = code

    @Synchronized
    fun resetPairing(): String {
        check(serverSocket != null) { "Remote is not running" }
        token = null
        return secret().also { code = it }
    }

    @Synchronized
    private fun pair(candidate: String?): String? {
        if (serverSocket == null || !matches(code, candidate)) return null
        code = null
        return secret().also { token = it }
    }

    @Synchronized
    private fun authorized(candidate: String?): Boolean =
        serverSocket != null && (!requirePairing || matches(token, candidate))

    @Synchronized
    private fun unpair(candidate: String?): Boolean {
        if (!authorized(candidate)) return false
        token = null
        return true
    }

    private fun matches(expected: String?, supplied: String?): Boolean =
        expected != null && supplied != null &&
            MessageDigest.isEqual(expected.toByteArray(), supplied.toByteArray())

    @Synchronized
    fun start() {
        if (serverSocket != null) return
        val listener = ServerSocket()
        try {
            listener.reuseAddress = true
            listener.bind(InetSocketAddress(bindAddress, port))
        } catch (e: IOException) {
            listener.close()
            throw e
        }
        val workers = ThreadPoolExecutor(4, 4, 0, TimeUnit.SECONDS,
            ArrayBlockingQueue<Runnable>(16), { task ->
                Thread(task, "AI3DTube-remote").apply { isDaemon = true }
            })
        serverSocket = listener
        pool = workers
        resetPairing()
        thread(name = "AI3DTube-HTTP", isDaemon = true) {
            try {
                while (!listener.isClosed) {
                    val client = listener.accept()
                    synchronized(this) {
                        if (serverSocket !== listener ||
                            !(client.inetAddress.isLoopbackAddress || client.inetAddress.isSiteLocalAddress)) {
                            client.close()
                        } else {
                            clients.add(client)
                            try {
                                workers.execute {
                                    try { client.use { handleClient(it) } }
                                    catch (_: Exception) { /* Do not log request data. */ }
                                    finally { synchronized(this) { clients.remove(client) } }
                                }
                            } catch (_: java.util.concurrent.RejectedExecutionException) {
                                clients.remove(client)
                                client.close()
                            }
                        }
                    }
                }
            } catch (_: IOException) {
                // Closing the listener interrupts accept.
            } finally {
                synchronized(this) { if (serverSocket === listener) stop() }
            }
        }
    }

    @Synchronized
    fun stop() {
        code = null
        token = null
        try { serverSocket?.close() } catch (_: IOException) {}
        serverSocket = null
        clients.forEach { try { it.close() } catch (_: IOException) {} }
        clients.clear()
        pool?.shutdownNow()
        pool = null
    }

    private data class Reply(val status: Int, val body: String, val html: Boolean = false)
    private fun error(status: Int, message: String) =
        Reply(status, """{"ok":false,"error":""" + json(message) + "}")

    private fun readLine(input: BufferedInputStream, limit: Int): String {
        val bytes = ByteArrayOutputStream()
        while (bytes.size() < limit) {
            val b = input.read()
            if (b == -1) throw IOException("Incomplete HTTP request")
            if (b == 10) return bytes.toString("UTF-8").removeSuffix("\r")
            bytes.write(b)
        }
        throw IOException("HTTP line too long")
    }

    private fun handleClient(socket: Socket) {
        socket.soTimeout = 3000
        val input = BufferedInputStream(socket.getInputStream())
        val reply = try {
            val request = readLine(input, 8192).split(' ')
            if (request.size != 3 || !request[2].startsWith("HTTP/1.") ||
                !request[1].startsWith("/") || request[1].startsWith("//")) {
                error(400, "Invalid request")
            } else {
                val headers = mutableMapOf<String, String>()
                var remaining = 32768
                while (true) {
                    val line = readLine(input, minOf(8192, remaining))
                    remaining -= line.length + 2
                    if (line.isEmpty()) break
                    val colon = line.indexOf(':')
                    if (colon <= 0 || remaining <= 0) throw IOException("Invalid header")
                    val key = line.substring(0, colon).lowercase(Locale.ROOT)
                    if (headers.put(key, line.substring(colon + 1).trim()) != null)
                        throw IOException("Duplicate header")
                }
                route(request[0], request[1], headers, socket)
            }
        } catch (_: IllegalArgumentException) {
            error(400, "Invalid request")
        } catch (_: IOException) {
            error(400, "Invalid request")
        } catch (_: Exception) {
            error(503, "Operation unavailable")
        }
        val reason = when (reply.status) {
            200 -> "OK"
            400 -> "Bad Request"
            401 -> "Unauthorized"
            403 -> "Forbidden"
            404 -> "Not Found"
            405 -> "Method Not Allowed"
            501 -> "Not Implemented"
            else -> "Service Unavailable"
        }
        val body = reply.body.toByteArray(Charsets.UTF_8)
        val type = if (reply.html) "text/html" else "application/json"
        val header = "HTTP/1.1 " + reply.status + " " + reason + "\r\n" +
            "Content-Type: " + type + "; charset=utf-8\r\nContent-Length: " + body.size +
            "\r\nConnection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n" +
            "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n" +
            "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src https:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n"
        socket.getOutputStream().apply { write(header.toByteArray()); write(body); flush() }
    }

    private fun route(method: String, target: String, headers: Map<String, String>, socket: Socket): Reply {
        val host = headers["host"]?.lowercase(Locale.ROOT)
        val suffix = ":" + socket.localPort
        val allowedHosts = if (bindAddress.isLoopbackAddress)
            setOf(bindAddress.hostAddress + suffix, "localhost" + suffix)
        else setOf(bindAddress.hostAddress + suffix)
        if (host !in allowedHosts || headers["sec-fetch-site"] in setOf("cross-site", "same-site") ||
            (headers["origin"] != null && headers["origin"] != "http://" + host)) {
            return error(403, "Local origin required")
        }
        val path = target.substringBefore('?')
        if (path == "/" && method == "GET") return Reply(200, REMOTE_PAGE, html = true)
        if (path == "/pair") {
            if (method != "POST") return error(405, "POST required")
            val session = pair(headers["x-pairing-code"]) ?: return error(401, "Invalid or used pairing code")
            return Reply(200, """{"ok":true,"token":""" + json(session) + "}")
        }
        val legacy = socket.inetAddress.isLoopbackAddress && method == "GET" &&
            path in setOf("/status", "/play", "/3d") &&
            headers["sec-fetch-site"] == null && headers["origin"] == null
        if (!legacy && !authorized(headers["authorization"]?.removePrefix("Bearer ")
                ?.takeIf { headers["authorization"]?.startsWith("Bearer ") == true })) {
            return error(401, "Pairing required")
        }
        if (path == "/unpair") {
            if (method != "POST") return error(405, "POST required")
            if (!unpair(headers["authorization"]?.removePrefix("Bearer ")))
                return error(401, "Pairing required")
            return Reply(200, """{"ok":true}""")
        }
        val query = parseQuery(target.substringAfter('?', ""))
        if (path == "/status" || path == "/search" || path == "/recommended") {
            if (method != "GET") return error(405, "GET required")
        } else if (path in setOf("/play", "/3d", "/play-pause", "/seek", "/screen")) {
            if (method != "POST" && !(method == "GET" && path in setOf("/play", "/3d")))
                return error(405, "POST required")
        } else return error(404, "Unknown endpoint")

        if (path == "/recommended") {
            val items = (getRecommended?.invoke() ?: emptyList()).take(15)
            return Reply(200, """{"ok":true,"results":[""" + items.joinToString(",") {
                """{"title":""" + json(it.title) + ""","url":""" + json(it.url) +
                    ""","thumbnailUrl":""" + nullableJson(it.thumbnailUrl) +
                    ""","durationSec":""" + (it.durationSec?.takeIf { d -> d >= 0 } ?: "null") + "}"
            } + "]}")
        }

        if (path == "/search") {
            val search = onSearch ?: return error(501, "Search not connected")
            val q = query["q"]?.trim().orEmpty()
            if (q.isEmpty() || q.length > 200) return error(400, "Enter 1–200 characters")
            val results = runBlocking {
                withTimeout(15000) { withContext(Dispatchers.IO) { search(q) } }
            }.take(15)
            return Reply(200, """{"ok":true,"results":[""" + results.joinToString(",") {
                """{"title":""" + json(it.title) + ""","url":""" + json(it.url) +
                    ""","thumbnailUrl":""" + nullableJson(it.thumbnailUrl) +
                    ""","durationSec":""" + (it.durationSec?.takeIf { d -> d >= 0 } ?: "null") + "}"
            } + "]}")
        }

        return runBlocking {
            withTimeout(3000) {
                withContext(mainDispatcher) {
                    when (path) {
                        "/play" -> {
                            val url = query["url"]?.trim().orEmpty()
                            if (!validVideoUrl(url)) return@withContext error(400, "HTTP(S) video URL required")
                            onPlayUrl(url)
                            // URL resolution may be asynchronous; acknowledge acceptance only.
                            return@withContext Reply(200, """{"ok":true,"url":""" + json(url) + "}")
                        }
                        "/3d" -> {
                            val enabled = query["enabled"]?.let {
                                when (it.lowercase(Locale.ROOT)) {
                                    "1", "true" -> true
                                    "0", "false" -> false
                                    else -> return@withContext error(400, "Invalid enabled")
                                }
                            }
                            val strength = query["strength"]?.let {
                                it.toFloatOrNull()?.takeIf(Float::isFinite)?.coerceIn(0f, 0.08f)
                                    ?: return@withContext error(400, "Invalid strength")
                            }
                            if (enabled == null && strength == null) return@withContext error(400, "Missing 3D settings")
                            onUpdate3d(enabled, strength)
                        }
                        "/play-pause" -> {
                            val callback = onPlayPause ?: return@withContext error(501, "Playback not connected")
                            callback()
                        }
                        "/seek" -> {
                            val callback = onSeek ?: return@withContext error(501, "Seek not connected")
                            val ms = query["ms"]?.toLongOrNull()?.takeIf { it >= 0 }
                                ?: return@withContext error(400, "Invalid position")
                            val duration = getPlaybackState?.invoke()?.durationMs?.takeIf { it > 0 }
                                ?: return@withContext error(400, "Video is not seekable")
                            callback(ms.coerceAtMost(duration))
                        }
                        "/screen" -> {
                            val callback = onUpdateScreen ?: return@withContext error(501, "Screen not connected")
                            val distance = query["dist"]?.let {
                                it.toFloatOrNull()?.takeIf { n -> n.isFinite() && n in 1f..10f }
                                    ?: return@withContext error(400, "Distance must be 1–10 m")
                            }
                            val width = query["width"]?.let {
                                it.toFloatOrNull()?.takeIf { n -> n.isFinite() && n in 1f..8f }
                                    ?: return@withContext error(400, "Width must be 1–8 m")
                            }
                            if (distance == null && width == null) return@withContext error(400, "Missing screen settings")
                            callback(distance, width)
                        }
                    }
                    Reply(200, statusJson())
                }
            }
        }
    }

    private fun statusJson(): String {
        val state = getState()
        val playback = getPlaybackState?.invoke()
        return """{"ok":true,"url":""" + json(state.currentUrl) +
            ""","mode3d":""" + state.mode3d + ""","depthStrength":""" + state.depthStrength +
            ""","screenDistanceMeters":""" + state.screenDistanceMeters +
            ""","screenWidthMeters":""" + state.screenWidthMeters +
            ""","isPlaying":""" + (playback?.isPlaying ?: state.isPlaying) +
            ""","positionMs":""" + (playback?.positionMs?.coerceAtLeast(0) ?: "null") +
            ""","durationMs":""" + (playback?.durationMs?.takeIf { it > 0 } ?: "null") +
            ""","canSearch":""" + (onSearch != null) + ""","canPlayPause":""" + (onPlayPause != null) +
            ""","canSeek":""" + (onSeek != null && getPlaybackState != null) +
            ""","canScreen":""" + (onUpdateScreen != null) + "}"
    }

    private fun validVideoUrl(url: String): Boolean = try {
        val uri = URI(url)
        url.length <= 4096 && uri.scheme?.lowercase(Locale.ROOT) in setOf("http", "https") &&
            !uri.host.isNullOrBlank() && uri.userInfo == null
    } catch (_: Exception) { false }

    private fun parseQuery(query: String): Map<String, String> = query.split('&')
        .filter { it.contains('=') }.associate {
            URLDecoder.decode(it.substringBefore('='), "UTF-8") to
                URLDecoder.decode(it.substringAfter('='), "UTF-8")
        }

    private fun nullableJson(value: String?): String = value?.let(::json) ?: "null"

    private fun json(value: String): String = buildString {
        append('"')
        value.forEach {
            when (it) {
                '"' -> append("\\\"")
                '\\' -> append("\\\\")
                in '\u0000'..'\u001f' -> append("\\u%04x".format(it.code))
                else -> append(it)
            }
        }
        append('"')
    }
}
