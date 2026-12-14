package com.magic76.ai3dtube

import android.content.Intent
import android.graphics.SurfaceTexture
import android.os.Bundle
import android.util.Log
import android.view.Surface
import androidx.appcompat.app.AppCompatActivity
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.datasource.DefaultHttpDataSource
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory
import androidx.media3.exoplayer.source.MergingMediaSource
import androidx.media3.exoplayer.trackselection.DefaultTrackSelector
import com.magic76.ai3dtube.depth.VideoDepthPipeline
import com.magic76.ai3dtube.source.VideoSourceRegistry
import com.magic76.ai3dtube.source.YouTubeSearchService
import com.magic76.ai3dtube.ui.ControlState
import com.magic76.ai3dtube.ui.RemoteControlServer
import com.magic76.ai3dtube.ui.RemotePlaybackState
import com.magic76.ai3dtube.ui.RemoteSearchResult
import com.magic76.ai3dtube.xr.NativeXrBridge
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.net.Inet4Address
import java.net.InetAddress
import java.net.NetworkInterface

class MainActivity : AppCompatActivity() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val sourceRegistry = VideoSourceRegistry()
    private val youtubeSearch = YouTubeSearchService()

    private var player: ExoPlayer? = null
    private var videoSurfaceTexture: SurfaceTexture? = null
    private var videoSurface: Surface? = null
    private var depthPipeline: VideoDepthPipeline? = null
    private var remoteServer: RemoteControlServer? = null

    @Volatile
    private var state = ControlState()
    @Volatile
    private var qualityTier = 2 // 0=1080p, 1=1440p(2K), 2=2160p(4K)

    private fun maxHeightForTier(tier: Int): Int = when (tier) {
        0 -> 1080
        1 -> 1440
        else -> 2160
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        extractIntentUrl(intent)?.let { url ->
            state = state.copy(currentUrl = url)
        }

        val xrStarted = NativeXrBridge.nativeStart(this)
        Log.i(TAG, "OpenXR started=$xrStarted")

        NativeXrBridge.setGestureCallback { action ->
            runOnUiThread {
                val p = player ?: return@runOnUiThread
                when (action) {
                    NativeXrBridge.GESTURE_PLAY_PAUSE -> {
                        if (p.playWhenReady) p.pause() else p.play()
                        NativeXrBridge.nativeSetPlayingState(p.playWhenReady)
                    }
                    NativeXrBridge.GESTURE_REWIND_10S -> {
                        p.seekTo((p.currentPosition - 10_000L).coerceAtLeast(0L))
                    }
                    NativeXrBridge.GESTURE_FORWARD_10S -> {
                        p.seekTo(p.currentPosition + 10_000L)
                    }
                    NativeXrBridge.GESTURE_CYCLE_QUALITY -> {
                        qualityTier = (qualityTier + 1) % 3
                        NativeXrBridge.nativeSetQualityTier(qualityTier)
                        val resumePos = p.currentPosition.coerceAtLeast(0L)
                        Log.i(TAG, "Cycling quality tier -> ${maxHeightForTier(qualityTier)}p at ${resumePos}ms")
                        playUrl(state.currentUrl, resumePos)
                    }
                }
            }
        }

        startDepthPipeline()
        setupExoPlayer()
        setupRemoteServer()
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

    private fun startDepthPipeline() {
        NativeXrBridge.setFrameCallback(null)
        depthPipeline?.close()
        val pipeline = VideoDepthPipeline(applicationContext, NativeXrBridge::nativeUploadDepthMap)
        depthPipeline = pipeline
        // Workstream C delivers top-down RGBA8888 (stride 1024), so bottomUp=false.
        NativeXrBridge.setFrameCallback { rgba, _ ->
            pipeline.offerRgba(rgba, rowStride = NativeXrBridge.FRAME_STRIDE, bottomUp = false)
        }
    }

    private fun setupExoPlayer() {
        val trackSelector = DefaultTrackSelector(this).apply {
            setParameters(buildUponParameters().setMaxVideoSize(3840, 2160))
        }
        val exo = ExoPlayer.Builder(this)
            .setTrackSelector(trackSelector)
            .build()
            .apply {
                repeatMode = Player.REPEAT_MODE_ONE
                playWhenReady = true
                addListener(object : Player.Listener {
                    override fun onIsPlayingChanged(isPlaying: Boolean) {
                        state = state.copy(isPlaying = isPlaying)
                        NativeXrBridge.nativeSetPlayingState(isPlaying)
                    }
                })
            }
        player = exo

        scope.launch {
            var st: SurfaceTexture? = null
            repeat(60) {
                st = NativeXrBridge.nativeRegisterVideoSurfaceTexture()
                if (st != null) return@repeat
                delay(50)
            }
            val registered = st
            if (registered != null) {
                registered.setDefaultBufferSize(1920, 1080)
                registered.setOnFrameAvailableListener {
                    NativeXrBridge.nativeNotifyVideoFrameAvailable()
                }
                val surface = Surface(registered)
                videoSurfaceTexture = registered
                videoSurface = surface
                exo.setVideoSurface(surface)
                Log.i(TAG, "Bound ExoPlayer to EGL-owned SurfaceTexture")
            } else {
                Log.w(TAG, "EGL-owned SurfaceTexture unavailable (non-VR device or OpenXR init pending)")
            }
        }
    }

    private fun findPrivateLanIpv4(): InetAddress {
        try {
            val ifaces = NetworkInterface.getNetworkInterfaces()
            while (ifaces.hasMoreElements()) {
                val iface = ifaces.nextElement()
                if (!iface.isUp || iface.isLoopback) continue
                val addrs = iface.inetAddresses
                while (addrs.hasMoreElements()) {
                    val addr = addrs.nextElement()
                    if (addr is Inet4Address && addr.isSiteLocalAddress) {
                        return addr
                    }
                }
            }
        } catch (_: Exception) {}
        return InetAddress.getByName("127.0.0.1")
    }

    private fun setupRemoteServer() {
        val bindAddr = findPrivateLanIpv4()
        val srv = RemoteControlServer(
            port = 8787,
            getState = {
                state.copy(
                    mode3d = NativeXrBridge.nativeGetMode3d(),
                    depthStrength = NativeXrBridge.nativeGetDepthStrength(),
                    isPlaying = player?.isPlaying ?: state.isPlaying,
                )
            },
            onPlayUrl = { url -> playUrl(url) },
            onUpdate3d = { enabled, strength ->
                val curMode = enabled ?: NativeXrBridge.nativeGetMode3d()
                val curStrength = strength ?: NativeXrBridge.nativeGetDepthStrength()
                state = state.copy(mode3d = curMode, depthStrength = curStrength)
                NativeXrBridge.nativeSet3dParams(curMode, curStrength)
            },
            onSearch = { query ->
                youtubeSearch.search(query).map {
                    RemoteSearchResult(
                        title = it.title,
                        url = it.url,
                        thumbnailUrl = it.thumbnailUrl.ifBlank { null },
                        durationSec = it.durationSec,
                    )
                }
            },
            onPlayPause = {
                player?.let { p ->
                    if (p.isPlaying) p.pause() else p.play()
                    state = state.copy(isPlaying = p.isPlaying)
                }
            },
            onSeek = { posMs ->
                player?.seekTo(posMs.coerceAtLeast(0L))
                startDepthPipeline()
            },
            onUpdateScreen = { dist, width ->
                val next = state.copy(
                    screenDistanceMeters = dist ?: state.screenDistanceMeters,
                    screenWidthMeters = width ?: state.screenWidthMeters,
                )
                state = next
                NativeXrBridge.nativeSetScreenGeometry(next.screenDistanceMeters, next.screenWidthMeters)
            },
            getPlaybackState = {
                val p = player
                val dur = p?.duration?.takeIf { it > 0L }
                RemotePlaybackState(
                    isPlaying = p?.isPlaying ?: false,
                    positionMs = p?.currentPosition?.coerceAtLeast(0L) ?: 0L,
                    durationMs = dur,
                )
            },
            bindAddress = bindAddr,
        )
        srv.start()
        remoteServer = srv
        Log.i(TAG, "RemoteControlServer started on ${bindAddr.hostAddress}:8787")
    }

    private fun playUrl(inputUrl: String, seekMs: Long = 0L) {
        scope.launch {
            try {
                val maxH = maxHeightForTier(qualityTier)
                val resolved = withContext(Dispatchers.IO) { sourceRegistry.resolve(inputUrl, maxH) }
                state = state.copy(currentUrl = inputUrl)
                startDepthPipeline()
                player?.apply {
                    val audioUrl = resolved.audioStreamUrl
                    if (!audioUrl.isNullOrBlank()) {
                        val factory = DefaultMediaSourceFactory(DefaultHttpDataSource.Factory())
                        val videoSrc = factory.createMediaSource(MediaItem.fromUri(resolved.streamUrl))
                        val audioSrc = factory.createMediaSource(MediaItem.fromUri(audioUrl))
                        setMediaSource(MergingMediaSource(videoSrc, audioSrc))
                    } else {
                        setMediaItem(MediaItem.fromUri(resolved.streamUrl))
                    }
                    prepare()
                    if (seekMs > 0L) seekTo(seekMs)
                    play()
                }
                NativeXrBridge.nativeSetQualityTier(qualityTier)
                NativeXrBridge.nativeSet3dParams(state.mode3d, state.depthStrength)
                NativeXrBridge.nativeSetScreenGeometry(state.screenDistanceMeters, state.screenWidthMeters)
                Log.i(TAG, "Playing resolved stream: ${resolved.title} (${resolved.width}x${resolved.height}, cap=${maxH}p, mergedAudio=${resolved.audioStreamUrl != null})")
            } catch (e: Exception) {
                Log.e(TAG, "Failed to resolve/play URL ($inputUrl): ${e.message}")
            }
        }
    }

    override fun onDestroy() {
        // Strict teardown order required by Workstreams B & C:
        // 1. Stop remote server & unregister frame callback
        remoteServer?.stop()
        NativeXrBridge.setGestureCallback(null)
        NativeXrBridge.setFrameCallback(null)
        // 2. Close depth pipeline worker cleanly before nativeStop
        depthPipeline?.close()
        depthPipeline = null
        // 3. Detach ExoPlayer surface & clear SurfaceTexture listener (do NOT release EGL-owned SurfaceTexture)
        player?.setVideoSurface(null)
        player?.release()
        player = null
        videoSurfaceTexture?.setOnFrameAvailableListener(null)
        videoSurfaceTexture = null
        videoSurface?.release()
        videoSurface = null
        // 4. Release native SurfaceTexture & stop OpenXR thread
        NativeXrBridge.nativeReleaseVideoSurfaceTexture()
        NativeXrBridge.nativeStop()
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        private const val TAG = "AI3DTubeMain"
    }
}
