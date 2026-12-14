package com.magic76.ai3dtube

import android.content.Intent
import android.graphics.SurfaceTexture
import android.os.Bundle
import android.util.Log
import android.view.Surface
import androidx.appcompat.app.AppCompatActivity
import androidx.media3.common.MediaItem
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.exoplayer.DefaultLoadControl
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory
import androidx.media3.exoplayer.source.MergingMediaSource
import androidx.media3.exoplayer.trackselection.DefaultTrackSelector
import com.magic76.ai3dtube.depth.VideoDepthPipeline
import com.magic76.ai3dtube.source.VideoSourceRegistry
import com.magic76.ai3dtube.source.YouTubeChunkedDataSourceFactory
import com.magic76.ai3dtube.source.YouTubeSearchResult
import com.magic76.ai3dtube.source.YouTubeSearchService
import com.magic76.ai3dtube.ui.ControlState
import com.magic76.ai3dtube.ui.RemoteControlServer
import com.magic76.ai3dtube.ui.RemotePlaybackState
import com.magic76.ai3dtube.ui.RemoteSearchResult
import com.magic76.ai3dtube.ui.VrHudRenderer
import com.magic76.ai3dtube.ui.VrPickerRenderer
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
    @Volatile
    private var relatedVideos: List<YouTubeSearchResult> = emptyList()
    @Volatile
    private var pickerAllItems: List<YouTubeSearchResult> = emptyList()
    @Volatile
    private var pickerPage = 0
    @Volatile
    private var pickerTab = 0
    @Volatile
    private var searchQuery = ""
    @Volatile
    private var currentTitle = "AI 3D Tube"
    @Volatile
    private var remoteUrlLabel = "http://Quest3:8787"
    private val playHistory = ArrayDeque<YouTubeSearchResult>()

    private fun startHudUpdater() {
        scope.launch {
            var lastKey = ""
            while (true) {
                val visible = NativeXrBridge.nativeIsHudVisible()
                if (visible || lastKey.isEmpty()) {
                    val p = player
                    val playing = p?.playWhenReady ?: state.isPlaying
                    val posMs = p?.currentPosition?.coerceAtLeast(0L) ?: 0L
                    val durMs = p?.duration?.takeIf { it > 0L } ?: 0L
                    val mode3d = NativeXrBridge.nativeGetMode3d()
                    val curved = NativeXrBridge.nativeGetCurvedScreen()
                    val depth = NativeXrBridge.nativeGetDepthStrength()
                    val widthM = NativeXrBridge.nativeGetScreenWidth()
                    val sidebarOpen = NativeXrBridge.nativeIsPickerVisible()
                    val key = "$currentTitle|$playing|${posMs / 1000L}|${durMs / 1000L}|$mode3d|$curved|${(depth * 1000).toInt()}|$qualityTier|${(widthM * 10).toInt()}|$sidebarOpen"
                    if (key != lastKey) {
                        lastKey = key
                        val rgba = withContext(Dispatchers.Default) {
                            VrHudRenderer.renderRgba(
                                title = currentTitle,
                                isPlaying = playing,
                                positionMs = posMs,
                                durationMs = durMs,
                                mode3d = mode3d,
                                curvedScreen = curved,
                                depthStrength = depth,
                                qualityTier = qualityTier,
                                screenWidthMeters = widthM,
                                sidebarOpen = sidebarOpen,
                            )
                        }
                        NativeXrBridge.nativeUploadHudRgba(VrHudRenderer.WIDTH, VrHudRenderer.HEIGHT, rgba)
                    }
                }
                delay(350L)
            }
        }
    }

    private fun buildRecommendedList(): List<RemoteSearchResult> {
        val combined = LinkedHashMap<String, YouTubeSearchResult>()
        relatedVideos.forEach { combined.putIfAbsent(it.url, it) }
        synchronized(playHistory) { playHistory.forEach { combined.putIfAbsent(it.url, it) } }
        return combined.values.take(24).map {
            RemoteSearchResult(
                title = it.title,
                url = it.url,
                thumbnailUrl = it.thumbnailUrl.ifBlank { null },
                durationSec = it.durationSec,
            )
        }
    }

    private fun renderCurrentSidebarPage(loading: Boolean = false) {
        scope.launch {
            try {
                if (NativeXrBridge.nativeIsKeyboardVisible()) {
                    val kbRgba = withContext(Dispatchers.Default) { VrPickerRenderer.renderKeyboardRgba(searchQuery) }
                    NativeXrBridge.nativeUploadPickerRgba(VrPickerRenderer.WIDTH, VrPickerRenderer.HEIGHT, kbRgba)
                    return@launch
                }
                val totalPages = ((pickerAllItems.size + VrPickerRenderer.PAGE_SIZE - 1) / VrPickerRenderer.PAGE_SIZE).coerceAtLeast(1)
                pickerPage = pickerPage.coerceIn(0, totalPages - 1)
                val start = pickerPage * VrPickerRenderer.PAGE_SIZE
                val pageSlice = if (loading) emptyList() else pickerAllItems.drop(start).take(VrPickerRenderer.PAGE_SIZE)
                val rgba = VrPickerRenderer.renderBrowseRgba(
                    items = pageSlice,
                    activeTab = pickerTab,
                    pageIndex = pickerPage,
                    totalPages = totalPages,
                    searchQuery = searchQuery,
                    loading = loading,
                )
                NativeXrBridge.nativeUploadPickerRgba(VrPickerRenderer.WIDTH, VrPickerRenderer.HEIGHT, rgba)
            } catch (e: Exception) {
                Log.e(TAG, "Failed to render sidebar: ${e.message}")
            }
        }
    }

    private fun refreshVrPicker(tabIndex: Int = pickerTab) {
        pickerTab = tabIndex.coerceIn(0, VrPickerRenderer.TAB_LABELS.lastIndex)
        pickerPage = 0
        NativeXrBridge.nativeSetKeyboardVisible(false)
        scope.launch {
            try {
                if (pickerTab == 0) {
                    val items = relatedVideos.ifEmpty {
                        synchronized(playHistory) { playHistory.toList() }
                    }
                    pickerAllItems = items.take(24)
                    renderCurrentSidebarPage(loading = false)
                } else {
                    renderCurrentSidebarPage(loading = true)
                    val query = VrPickerRenderer.TAB_QUERIES[pickerTab]
                    val results = withContext(Dispatchers.IO) { youtubeSearch.search(query) }.take(24)
                    pickerAllItems = results
                    pickerPage = 0
                    renderCurrentSidebarPage(loading = false)
                }
            } catch (e: Exception) {
                Log.e(TAG, "Failed to refresh VR picker: ${e.message}")
            }
        }
    }

    private fun executeVrSearch(query: String) {
        val q = query.trim()
        NativeXrBridge.nativeSetKeyboardVisible(false)
        if (q.isEmpty()) {
            renderCurrentSidebarPage(loading = false)
            return
        }
        searchQuery = q
        pickerTab = -1
        pickerPage = 0
        scope.launch {
            try {
                renderCurrentSidebarPage(loading = true)
                val results = withContext(Dispatchers.IO) { youtubeSearch.search(q) }.take(24)
                pickerAllItems = results
                pickerPage = 0
                renderCurrentSidebarPage(loading = false)
            } catch (e: Exception) {
                Log.e(TAG, "VR search failed ($q): ${e.message}")
                renderCurrentSidebarPage(loading = false)
            }
        }
    }

    private fun handleVrKeyboardKey(keyCode: Int) {
        when (keyCode) {
            0 -> { // Backspace
                if (searchQuery.isNotEmpty()) searchQuery = searchQuery.dropLast(1)
                renderCurrentSidebarPage()
            }
            1 -> { // Back to browse
                NativeXrBridge.nativeSetKeyboardVisible(false)
                renderCurrentSidebarPage()
            }
            in 10..17 -> { // Quick Chinese chips -> search immediately!
                val chip = VrPickerRenderer.QUICK_CHIPS[keyCode - 10]
                val q = if (searchQuery.isBlank()) chip else "$searchQuery $chip"
                executeVrSearch(q)
            }
            in 20..59 -> { // 4x10 QWERTY + numbers
                val idx = keyCode - 20
                val r = idx / 10
                val c = idx % 10
                if (searchQuery.length < 40) {
                    searchQuery += VrPickerRenderer.KB_ROWS[r][c]
                }
                renderCurrentSidebarPage()
            }
            60 -> { // Clear
                searchQuery = ""
                renderCurrentSidebarPage()
            }
            61 -> { // Space
                if (searchQuery.isNotEmpty() && !searchQuery.endsWith(" ") && searchQuery.length < 40) {
                    searchQuery += " "
                }
                renderCurrentSidebarPage()
            }
            62 -> { // Submit search
                executeVrSearch(searchQuery)
            }
        }
    }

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
                    NativeXrBridge.GESTURE_OPEN_PICKER -> {
                        if (pickerAllItems.isEmpty()) refreshVrPicker(0) else renderCurrentSidebarPage()
                    }
                    NativeXrBridge.GESTURE_OPEN_KEYBOARD -> {
                        renderCurrentSidebarPage()
                    }
                    NativeXrBridge.GESTURE_PAGE_PREV -> {
                        if (pickerPage > 0) {
                            pickerPage--
                            renderCurrentSidebarPage()
                        }
                    }
                    NativeXrBridge.GESTURE_PAGE_NEXT -> {
                        val totalPages = ((pickerAllItems.size + VrPickerRenderer.PAGE_SIZE - 1) / VrPickerRenderer.PAGE_SIZE).coerceAtLeast(1)
                        if (pickerPage + 1 < totalPages) {
                            pickerPage++
                            renderCurrentSidebarPage()
                        }
                    }
                    in NativeXrBridge.GESTURE_PICK_TAB_BASE until (NativeXrBridge.GESTURE_PICK_TAB_BASE + 4) -> {
                        val tab = action - NativeXrBridge.GESTURE_PICK_TAB_BASE
                        refreshVrPicker(tab)
                    }
                    in NativeXrBridge.GESTURE_PICK_VIDEO_BASE until (NativeXrBridge.GESTURE_PICK_VIDEO_BASE + 8) -> {
                        val slot = action - NativeXrBridge.GESTURE_PICK_VIDEO_BASE
                        val globalIdx = pickerPage * VrPickerRenderer.PAGE_SIZE + slot
                        pickerAllItems.getOrNull(globalIdx)?.let { chosen ->
                            Log.i(TAG, "VR Sidebar selected: ${chosen.title} (${chosen.url})")
                            playUrl(chosen.url)
                        }
                    }
                    in NativeXrBridge.GESTURE_KB_KEY_BASE..(NativeXrBridge.GESTURE_KB_KEY_BASE + 70) -> {
                        handleVrKeyboardKey(action - NativeXrBridge.GESTURE_KB_KEY_BASE)
                    }
                    in NativeXrBridge.GESTURE_SEEK_PERCENT_BASE..(NativeXrBridge.GESTURE_SEEK_PERCENT_BASE + 100) -> {
                        val pct = action - NativeXrBridge.GESTURE_SEEK_PERCENT_BASE
                        val dur = p.duration
                        if (dur > 0L) {
                            val targetMs = (dur * pct) / 100L
                            p.seekTo(targetMs.coerceIn(0L, dur))
                            Log.i(TAG, "HUD seek bar -> $pct% (${targetMs}ms)")
                        }
                    }
                }
            }
        }

        startDepthPipeline()
        setupExoPlayer()
        setupRemoteServer()
        startHudUpdater()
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
        if (depthPipeline != null) {
            depthPipeline?.resetTemporal()
            return
        }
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
        val loadControl = DefaultLoadControl.Builder()
            .setBufferDurationsMs(10_000, 35_000, 1_000, 1_500)
            .build()
        val exo = ExoPlayer.Builder(this)
            .setTrackSelector(trackSelector)
            .setLoadControl(loadControl)
            .build()
            .apply {
                repeatMode = Player.REPEAT_MODE_ONE
                playWhenReady = true
                addListener(object : Player.Listener {
                    override fun onIsPlayingChanged(isPlaying: Boolean) {
                        state = state.copy(isPlaying = isPlaying)
                        NativeXrBridge.nativeSetPlayingState(isPlaying)
                    }
                    override fun onPlayerError(error: PlaybackException) {
                        Log.e(TAG, "ExoPlayer error (${error.errorCodeName}): ${error.message}")
                        // Auto-fallback to 1080p if 4K/2K stream failed
                        if (qualityTier > 0) {
                            qualityTier = 0
                            NativeXrBridge.nativeSetQualityTier(0)
                            val pos = currentPosition.coerceAtLeast(0L)
                            playUrl(state.currentUrl, pos)
                        }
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
                depthPipeline?.resetTemporal()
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
            requirePairing = false,
            getRecommended = { buildRecommendedList() },
        )
        srv.start()
        remoteServer = srv
        remoteUrlLabel = "http://${bindAddr.hostAddress}:8787"
        Log.i(TAG, "RemoteControlServer started on ${bindAddr.hostAddress}:8787 (LAN direct)")
    }

    private fun playUrl(inputUrl: String, seekMs: Long = 0L) {
        scope.launch {
            try {
                val maxH = maxHeightForTier(qualityTier)
                val resolved = withContext(Dispatchers.IO) { sourceRegistry.resolve(inputUrl, maxH) }
                currentTitle = resolved.title
                state = state.copy(currentUrl = inputUrl)
                depthPipeline?.resetTemporal()
                player?.apply {
                    val audioUrl = resolved.audioStreamUrl
                    val factory = DefaultMediaSourceFactory(YouTubeChunkedDataSourceFactory())
                    if (!audioUrl.isNullOrBlank()) {
                        val videoSrc = factory.createMediaSource(MediaItem.fromUri(resolved.streamUrl))
                        val audioSrc = factory.createMediaSource(MediaItem.fromUri(audioUrl))
                        setMediaSource(MergingMediaSource(videoSrc, audioSrc))
                    } else {
                        setMediaSource(factory.createMediaSource(MediaItem.fromUri(resolved.streamUrl)))
                    }
                    prepare()
                    if (seekMs > 0L) seekTo(seekMs)
                    play()
                }
                NativeXrBridge.nativeSetQualityTier(qualityTier)
                NativeXrBridge.nativeSet3dParams(state.mode3d, state.depthStrength)
                NativeXrBridge.nativeSetScreenGeometry(state.screenDistanceMeters, state.screenWidthMeters)
                if (resolved.relatedItems.isNotEmpty()) {
                    relatedVideos = resolved.relatedItems
                }
                synchronized(playHistory) {
                    playHistory.removeAll { it.url == inputUrl }
                    playHistory.addFirst(YouTubeSearchResult(resolved.title, inputUrl, "", null))
                    while (playHistory.size > 10) playHistory.removeLast()
                }
                if (pickerTab == 0) refreshVrPicker(0)
                Log.i(TAG, "Playing resolved stream: ${resolved.title} (${resolved.width}x${resolved.height}, cap=${maxH}p, related=${resolved.relatedItems.size}, mergedAudio=${resolved.audioStreamUrl != null})")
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
