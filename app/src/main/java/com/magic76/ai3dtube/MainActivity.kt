package com.magic76.ai3dtube

import android.content.Intent
import android.graphics.SurfaceTexture
import android.os.Bundle
import android.util.Log
import android.view.Surface
import androidx.appcompat.app.AppCompatActivity
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.exoplayer.ExoPlayer
import com.magic76.ai3dtube.depth.DepthEngine
import com.magic76.ai3dtube.depth.TfliteDepthEngine
import com.magic76.ai3dtube.source.VideoSourceRegistry
import com.magic76.ai3dtube.ui.ControlState
import com.magic76.ai3dtube.ui.RemoteControlServer
import com.magic76.ai3dtube.xr.NativeXrBridge
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class MainActivity : AppCompatActivity() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val sourceRegistry = VideoSourceRegistry()

    private var player: ExoPlayer? = null
    private var videoSurfaceTexture: SurfaceTexture? = null
    private var videoSurface: Surface? = null
    private var depthEngine: DepthEngine? = null
    private var remoteServer: RemoteControlServer? = null
    private var depthLoopJob: Job? = null

    @Volatile
    private var state = ControlState()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        extractIntentUrl(intent)?.let { url ->
            state = state.copy(currentUrl = url)
        }

        depthEngine = TfliteDepthEngine(this)
        val xrStarted = NativeXrBridge.nativeStart(this)
        Log.i(TAG, "OpenXR started=$xrStarted, depthModelLoaded=${depthEngine?.isModelLoaded()}")

        setupExoPlayer()
        setupRemoteServer()
        startFallbackDepthLoop()
        playUrl(state.currentUrl)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        extractIntentUrl(intent)?.let { playUrl(it) }
    }

    private fun extractIntentUrl(intent: Intent?): String? {
        val extraUrl = intent?.getStringExtra("url")
        if (!extraUrl.isNullOrBlank()) return extraUrl
        val dataUrl = intent?.dataString
        if (!dataUrl.isNullOrBlank()) return dataUrl
        return null
    }

    private fun setupExoPlayer() {
        val exo = ExoPlayer.Builder(this).build().apply {
            repeatMode = Player.REPEAT_MODE_ONE
            playWhenReady = true
        }
        player = exo

        scope.launch {
            // Wait briefly for native OpenXR EGL thread to create external OES texture
            var texId = 0
            repeat(40) {
                texId = NativeXrBridge.nativeGetVideoTextureId()
                if (texId > 0) return@repeat
                delay(50)
            }
            if (texId > 0) {
                val st = SurfaceTexture(texId).apply {
                    setDefaultBufferSize(1920, 1080)
                    setOnFrameAvailableListener {
                        NativeXrBridge.nativeNotifyVideoFrameAvailable()
                    }
                }
                val surface = Surface(st)
                videoSurfaceTexture = st
                videoSurface = surface
                exo.setVideoSurface(surface)
                Log.i(TAG, "Bound ExoPlayer to native OES texture #$texId")
            } else {
                Log.w(TAG, "Native OES texture unavailable (non-VR device or OpenXR init pending)")
            }
        }
    }

    private fun setupRemoteServer() {
        remoteServer = RemoteControlServer(
            port = 8787,
            getState = { state },
            onPlayUrl = { url -> runOnUiThread { playUrl(url) } },
            onUpdate3d = { enabled, strength ->
                val next = state.copy(
                    mode3d = enabled ?: state.mode3d,
                    depthStrength = strength ?: state.depthStrength,
                )
                state = next
                NativeXrBridge.nativeSet3dParams(next.mode3d, next.depthStrength)
            },
        ).also { it.start() }
    }

    /**
     * Stage 1 async depth uploader.
     * Workstream B will replace the synthetic bitmap capture with direct GPU/PixelCopy
     * or ImageReader sampling from the active video frame.
     */
    private fun startFallbackDepthLoop() {
        depthLoopJob = scope.launch(Dispatchers.Default) {
            val engine = depthEngine ?: return@launch
            val dummy = android.graphics.Bitmap.createBitmap(
                engine.inputWidth,
                engine.inputHeight,
                android.graphics.Bitmap.Config.ARGB_8888,
            )
            try {
                while (isActive) {
                    val depth = engine.estimate(dummy)
                    NativeXrBridge.nativeUploadDepthMap(depth.width, depth.height, depth.pixels)
                    delay(100)
                }
            } finally {
                dummy.recycle()
            }
        }
    }

    private fun playUrl(inputUrl: String) {
        scope.launch {
            try {
                val resolved = withContext(Dispatchers.IO) { sourceRegistry.resolve(inputUrl) }
                state = state.copy(currentUrl = inputUrl)
                player?.apply {
                    setMediaItem(MediaItem.fromUri(resolved.streamUrl))
                    prepare()
                    play()
                }
                NativeXrBridge.nativeSet3dParams(state.mode3d, state.depthStrength)
                NativeXrBridge.nativeSetScreenGeometry(state.screenDistanceMeters, state.screenWidthMeters)
                Log.i(TAG, "Playing resolved stream: ${resolved.title}")
            } catch (e: Exception) {
                Log.e(TAG, "Failed to resolve/play URL ($inputUrl): ${e.message}")
            }
        }
    }

    override fun onDestroy() {
        depthLoopJob?.cancel()
        remoteServer?.stop()
        player?.release()
        videoSurface?.release()
        videoSurfaceTexture?.release()
        depthEngine?.close()
        NativeXrBridge.nativeStop()
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        private const val TAG = "AI3DTubeMain"
    }
}
