package com.magic76.ai3dtube.ui

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Typeface
import com.magic76.ai3dtube.source.YouTubeSearchResult
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer

/**
 * Renders the Quest 3 in-VR 3D Video Picker Wall into a crisp 1024x640 RGBA8888 texture.
 * Normalized hit regions match hand_gestures.h:
 *  - Top bar tabs (y: 0.02..0.14): 4 tabs x in [0.02..0.20], [0.21..0.39], [0.40..0.58], [0.59..0.77]
 *  - Close button (y: 0.02..0.14): x in [0.82..0.98]
 *  - 2x3 video grid:
 *      cols x: [0.02..0.33], [0.345..0.655], [0.67..0.98]
 *      rows y: [0.17..0.55], [0.58..0.96]
 */
object VrPickerRenderer {
    const val WIDTH = 1024
    const val HEIGHT = 640

    val TAB_LABELS = listOf("相關推薦", "4K 風景", "AI 科技", "音樂 MV")
    val TAB_QUERIES = listOf("", "4K HDR nature scenery 60fps", "AI 科技 最新 2026", "4K 音樂 MV 熱門")

    private fun downloadThumb(url: String): Bitmap? {
        if (!url.startsWith("https://")) return null
        return try {
            val conn = URL(url).openConnection() as HttpURLConnection
            conn.connectTimeout = 2500
            conn.readTimeout = 3000
            conn.instanceFollowRedirects = true
            conn.inputStream.use { stream ->
                BitmapFactory.decodeStream(stream)
            }.also { conn.disconnect() }
        } catch (_: Exception) {
            null
        }
    }

    private fun formatDuration(sec: Long?): String {
        if (sec == null || sec <= 0L) return ""
        val m = sec / 60
        val s = sec % 60
        return "%d:%02d".format(m, s)
    }

    private fun drawWrappedTitle(canvas: Canvas, text: String, x: Float, y: Float, maxW: Float, paint: Paint) {
        val lineH = paint.textSize * 1.28f
        var start = 0
        var line = 0
        while (start < text.length && line < 2) {
            val count = paint.breakText(text, start, text.length, true, maxW, null)
            if (count <= 0) break
            var end = start + count
            val snippet = if (line == 1 && end < text.length) {
                text.substring(start, (end - 1).coerceAtLeast(start)) + "…"
            } else {
                text.substring(start, end)
            }
            canvas.drawText(snippet, x, y + line * lineH, paint)
            start = end
            line++
        }
    }

    suspend fun renderRgba(
        items: List<YouTubeSearchResult>,
        activeTab: Int,
        remoteUrl: String,
        loading: Boolean = false,
    ): ByteArray = withContext(Dispatchers.IO) {
        val visibleItems = items.take(6)
        val thumbs = visibleItems.map { downloadThumb(it.thumbnailUrl) }

        val bmp = Bitmap.createBitmap(WIDTH, HEIGHT, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val p = Paint(Paint.ANTI_ALIAS_FLAG)

        // Panel dark glass background
        c.drawColor(Color.argb(242, 16, 20, 30))
        p.style = Paint.Style.STROKE
        p.strokeWidth = 4f
        p.color = Color.argb(220, 74, 110, 175)
        c.drawRoundRect(RectF(3f, 3f, WIDTH - 3f, HEIGHT - 3f), 20f, 20f, p)
        p.style = Paint.Style.FILL

        // Top bar: 4 Category Tabs
        val tabX0 = floatArrayOf(0.02f, 0.21f, 0.40f, 0.59f)
        val tabX1 = floatArrayOf(0.20f, 0.39f, 0.58f, 0.77f)
        val topY0 = 0.02f * HEIGHT
        val topY1 = 0.14f * HEIGHT
        val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 28f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.CENTER
        }
        for (i in TAB_LABELS.indices) {
            val rect = RectF(tabX0[i] * WIDTH, topY0, tabX1[i] * WIDTH, topY1)
            p.color = if (i == activeTab) Color.rgb(52, 132, 246) else Color.rgb(36, 44, 62)
            c.drawRoundRect(rect, 14f, 14f, p)
            val cy = rect.centerY() - (textPaint.descent() + textPaint.ascent()) / 2f
            c.drawText(TAB_LABELS[i], rect.centerX(), cy, textPaint)
        }

        // Close button
        val closeRect = RectF(0.82f * WIDTH, topY0, 0.98f * WIDTH, topY1)
        p.color = Color.rgb(196, 56, 66)
        c.drawRoundRect(closeRect, 14f, 14f, p)
        val closeCy = closeRect.centerY() - (textPaint.descent() + textPaint.ascent()) / 2f
        c.drawText("✕ 關閉", closeRect.centerX(), closeCy, textPaint)

        // 2x3 Video Cards
        val colX0 = floatArrayOf(0.02f, 0.345f, 0.67f)
        val colX1 = floatArrayOf(0.33f, 0.655f, 0.98f)
        val rowY0 = floatArrayOf(0.17f, 0.58f)
        val rowY1 = floatArrayOf(0.55f, 0.94f)

        val titlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(238, 242, 250)
            textSize = 20f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.LEFT
        }
        val badgePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 17f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.RIGHT
        }

        if (loading || visibleItems.isEmpty()) {
            val statusPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.rgb(185, 200, 224)
                textSize = 34f
                textAlign = Paint.Align.CENTER
            }
            val msg = if (loading) "正在載入 YouTube 影片清單…" else "目前沒有可顯示的影片，請切換上方分類"
            c.drawText(msg, WIDTH * 0.5f, HEIGHT * 0.54f, statusPaint)
        } else {
            for (idx in visibleItems.indices) {
                val col = idx % 3
                val row = idx / 3
                val card = RectF(colX0[col] * WIDTH, rowY0[row] * HEIGHT, colX1[col] * WIDTH, rowY1[row] * HEIGHT)
                p.color = Color.rgb(30, 36, 50)
                c.drawRoundRect(card, 14f, 14f, p)

                val pad = 8f
                val thumbRect = RectF(card.left + pad, card.top + pad, card.right - pad, card.top + pad + 158f)
                val thumb = thumbs[idx]
                if (thumb != null) {
                    val src = Rect(0, 0, thumb.width, thumb.height)
                    c.drawBitmap(thumb, src, thumbRect, null)
                    thumb.recycle()
                } else {
                    p.color = Color.rgb(48, 56, 74)
                    c.drawRoundRect(thumbRect, 8f, 8f, p)
                }

                val dur = formatDuration(visibleItems[idx].durationSec)
                if (dur.isNotEmpty()) {
                    val tw = badgePaint.measureText(dur)
                    val bg = RectF(thumbRect.right - tw - 14f, thumbRect.bottom - 28f, thumbRect.right - 4f, thumbRect.bottom - 4f)
                    p.color = Color.argb(200, 0, 0, 0)
                    c.drawRoundRect(bg, 6f, 6f, p)
                    c.drawText(dur, bg.right - 6f, bg.bottom - 6f, badgePaint)
                }

                drawWrappedTitle(
                    c,
                    visibleItems[idx].title,
                    card.left + 12f,
                    thumbRect.bottom + 24f,
                    card.width() - 24f,
                    titlePaint,
                )
            }
        }

        // Subtle footer with phone remote URL
        val footerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(142, 168, 208)
            textSize = 18f
            textAlign = Paint.Align.CENTER
        }
        c.drawText("手機免配對遙控與搜尋：$remoteUrl", WIDTH * 0.5f, HEIGHT - 12f, footerPaint)

        // Convert Bitmap ARGB_8888 -> tightly packed RGBA8888 ByteArray for GL_RGBA8
        val buf = ByteBuffer.allocate(WIDTH * HEIGHT * 4)
        bmp.copyPixelsToBuffer(buf)
        bmp.recycle()
        buf.array()
    }
}
