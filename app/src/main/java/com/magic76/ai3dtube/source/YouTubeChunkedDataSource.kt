package com.magic76.ai3dtube.source

import android.net.Uri
import androidx.media3.common.C
import androidx.media3.datasource.DataSource
import androidx.media3.datasource.DataSpec
import androidx.media3.datasource.DefaultHttpDataSource
import androidx.media3.datasource.TransferListener
import java.io.IOException

/**
 * Wraps DefaultHttpDataSource and splits unbounded googlevideo.com requests into
 * 2 MB HTTP Range chunks (same proven anti-throttling strategy used by NewPipe / SmartTube).
 * Prevents YouTube CDN from stalling/freezing playback after the initial ~3-4 second burst.
 */
class YouTubeChunkedDataSourceFactory(
    private val chunkSizeBytes: Long = 2L * 1024L * 1024L,
) : DataSource.Factory {
    private val upstreamFactory = DefaultHttpDataSource.Factory()
        .setAllowCrossProtocolRedirects(true)
        .setConnectTimeoutMs(10_000)
        .setReadTimeoutMs(12_000)

    override fun createDataSource(): DataSource = ChunkedHttpDataSource(upstreamFactory.createDataSource(), chunkSizeBytes)
}

private class ChunkedHttpDataSource(
    private val upstream: DataSource,
    private val chunkSize: Long,
) : DataSource {
    private var baseSpec: DataSpec? = null
    private var currentPos: Long = 0L
    private var bytesRemainingTotal: Long = C.LENGTH_UNSET.toLong()
    private var chunkRemaining: Long = 0L
    private var chunkedMode: Boolean = false
    private var upstreamOpen: Boolean = false

    override fun addTransferListener(transferListener: TransferListener) {
        upstream.addTransferListener(transferListener)
    }

    override fun open(dataSpec: DataSpec): Long {
        baseSpec = dataSpec
        currentPos = dataSpec.position
        bytesRemainingTotal = dataSpec.length
        val host = dataSpec.uri.host.orEmpty()
        chunkedMode = host.contains("googlevideo.com", ignoreCase = true) &&
            (dataSpec.length == C.LENGTH_UNSET.toLong() || dataSpec.length > chunkSize)
        if (!chunkedMode) {
            upstreamOpen = true
            return upstream.open(dataSpec)
        }
        openNextChunk()
        return bytesRemainingTotal
    }

    private fun openNextChunk(): Boolean {
        closeUpstreamQuietly()
        val spec = baseSpec ?: return false
        if (bytesRemainingTotal == 0L) return false
        val reqLen = if (bytesRemainingTotal == C.LENGTH_UNSET.toLong()) {
            chunkSize
        } else {
            minOf(chunkSize, bytesRemainingTotal)
        }
        val chunkSpec = spec.buildUpon()
            .setPosition(currentPos)
            .setLength(reqLen)
            .build()
        val opened = upstream.open(chunkSpec)
        upstreamOpen = true
        chunkRemaining = if (opened == C.LENGTH_UNSET.toLong()) reqLen else opened
        return chunkRemaining > 0L
    }

    override fun read(buffer: ByteArray, offset: Int, length: Int): Int {
        if (length == 0) return 0
        if (!chunkedMode) return upstream.read(buffer, offset, length)
        if (bytesRemainingTotal == 0L) return C.RESULT_END_OF_INPUT

        while (true) {
            if (!upstreamOpen || chunkRemaining == 0L) {
                if (!openNextChunk()) return C.RESULT_END_OF_INPUT
            }
            val toRead = minOf(length.toLong(), chunkRemaining).toInt()
            val read = upstream.read(buffer, offset, toRead)
            if (read == C.RESULT_END_OF_INPUT) {
                // Reached actual EOF of the stream if this chunk ended shorter than requested
                closeUpstreamQuietly()
                if (chunkRemaining > 0L) {
                    bytesRemainingTotal = 0L
                    return C.RESULT_END_OF_INPUT
                }
                continue
            }
            currentPos += read
            chunkRemaining -= read
            if (bytesRemainingTotal != C.LENGTH_UNSET.toLong()) {
                bytesRemainingTotal = (bytesRemainingTotal - read).coerceAtLeast(0L)
            }
            return read
        }
    }

    override fun getUri(): Uri? = upstream.uri ?: baseSpec?.uri

    override fun getResponseHeaders(): Map<String, List<String>> = upstream.responseHeaders

    override fun close() {
        baseSpec = null
        chunkRemaining = 0L
        bytesRemainingTotal = 0L
        closeUpstreamQuietly()
    }

    private fun closeUpstreamQuietly() {
        if (upstreamOpen) {
            upstreamOpen = false
            try { upstream.close() } catch (_: IOException) {}
        }
    }
}
