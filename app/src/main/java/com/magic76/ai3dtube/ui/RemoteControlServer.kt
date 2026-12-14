package com.magic76.ai3dtube.ui

import android.util.Log
import java.io.BufferedReader
import java.io.InputStreamReader
import java.net.ServerSocket
import java.net.URLDecoder
import kotlin.concurrent.thread

/**
 * Tiny zero-dependency LAN HTTP control bridge (port 8787) so adb-tv-hub or curl
 * can send URLs and tune 3D depth strength while wearing Quest 3.
 *
 * Endpoints:
 *   GET /status
 *   GET /play?url=<encoded_url>
 *   GET /3d?enabled=1&strength=0.03
 */
class RemoteControlServer(
    private val port: Int = 8787,
    private val getState: () -> ControlState,
    private val onPlayUrl: (String) -> Unit,
    private val onUpdate3d: (Boolean?, Float?) -> Unit,
) {
    @Volatile
    private var running = false
    private var serverSocket: ServerSocket? = null

    fun start() {
        if (running) return
        running = true
        thread(name = "AI3DTube-HTTP", isDaemon = true) {
            try {
                val ss = ServerSocket(port)
                serverSocket = ss
                Log.i(TAG, "Remote control HTTP listening on :$port")
                while (running) {
                    val sock = try { ss.accept() } catch (_: Exception) { break }
                    thread(isDaemon = true) { handleClient(sock) }
                }
            } catch (e: Exception) {
                Log.w(TAG, "HTTP server stopped: ${e.message}")
            }
        }
    }

    private fun handleClient(sock: java.net.Socket) {
        sock.use { s ->
            s.soTimeout = 3000
            val reader = BufferedReader(InputStreamReader(s.getInputStream()))
            val reqLine = reader.readLine() ?: return
            val parts = reqLine.split(" ")
            val pathAndQuery = parts.getOrNull(1) ?: "/"
            val path = pathAndQuery.substringBefore("?")
            val query = parseQuery(pathAndQuery.substringAfter("?", ""))

            val body = when (path) {
                "/play" -> {
                    val u = query["url"]
                    if (!u.isNullOrBlank()) {
                        onPlayUrl(u)
                        """{"ok":true,"url":"${escapeJson(u)}"}"""
                    } else {
                        """{"ok":false,"error":"missing url"}"""
                    }
                }
                "/3d" -> {
                    val en = query["enabled"]?.let { it == "1" || it.equals("true", true) }
                    val st = query["strength"]?.toFloatOrNull()?.coerceIn(0f, 0.08f)
                    onUpdate3d(en, st)
                    val cur = getState()
                    """{"ok":true,"mode3d":${cur.mode3d},"depthStrength":${cur.depthStrength}}"""
                }
                else -> {
                    val cur = getState()
                    """{"ok":true,"mode3d":${cur.mode3d},"depthStrength":${cur.depthStrength},"url":"${escapeJson(cur.currentUrl)}"}"""
                }
            }
            val resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ${body.toByteArray().size}\r\nConnection: close\r\n\r\n$body"
            s.getOutputStream().write(resp.toByteArray())
        }
    }

    private fun parseQuery(q: String): Map<String, String> {
        if (q.isBlank()) return emptyMap()
        return q.split("&").mapNotNull { pair ->
            val idx = pair.indexOf('=')
            if (idx <= 0) null
            else URLDecoder.decode(pair.substring(0, idx), "UTF-8") to
                URLDecoder.decode(pair.substring(idx + 1), "UTF-8")
        }.toMap()
    }

    private fun escapeJson(s: String): String =
        s.replace("\\", "\\\\").replace("\"", "\\\"")

    fun stop() {
        running = false
        try { serverSocket?.close() } catch (_: Exception) {}
        serverSocket = null
    }

    companion object {
        private const val TAG = "RemoteControlServer"
    }
}
