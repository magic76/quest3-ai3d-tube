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
 * Quest YouTube VR-style Right Sidebar (1024x1024 RGBA8888):
 * Mode A (Browse - 2 columns x 4 rows = 8 videos per page, paginated):
 *  - Zone 0 (v 0.02..0.095, u 0.02..0.82): Search bar button
 *  - Zone 1 (v 0.02..0.095, u 0.84..0.98): Close sidebar
 *  - Zones 2..5 (v 0.11..0.175): 4 category tabs
 *  - Zones 6..13 (v 0.195..0.895): 2x4 = 8 video cards
 *  - Zone 14 (v 0.91..0.98, u 0.02..0.34): Prev page
 *  - Zone 15 (v 0.91..0.98, u 0.66..0.98): Next page
 *
 * Mode B (VR Search Keyboard):
 *  - Row 0 (v 0.03..0.12): Query display + [0]=Backspace (u 0.62..0.79), [1]=Back (u 0.81..0.98)
 *  - Row 1 (v 0.15..0.25): 8 Chinese quick-search chips (cols 0..7)
 *  - Rows 2..5 (v 0.28..0.80): 4x10 QWERTY + numbers grid (row*10 + col)
 *  - Row 6 (v 0.83..0.95): [0]=Clear (u 0.02..0.24), [1]=Space (u 0.26..0.64), [2]=SEARCH (u 0.66..0.98)
 */
object VrPickerRenderer {
    const val WIDTH = 1024
    const val HEIGHT = 1024
    const val PAGE_SIZE = 8

    val TAB_LABELS = listOf("相關推薦", "4K 風景", "AI 科技", "音樂 MV")
    val TAB_QUERIES = listOf("", "4K HDR nature scenery 60fps", "AI 科技 最新 2026", "4K 音樂 MV 熱門")

    val QUICK_CHIPS = listOf("4K", "旅遊", "電影", "音樂", "AI", "動漫", "美食", "NBA")
    val KB_ROWS = listOf(
        listOf("1", "2", "3", "4", "5", "6", "7", "8", "9", "0"),
        listOf("Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"),
        listOf("A", "S", "D", "F", "G", "H", "J", "K", "L", "-"),
        listOf("Z", "X", "C", "V", "B", "N", "M", ".", "/", "+"),
    )

    private fun downloadThumb(url: String): Bitmap? {
        if (!url.startsWith("https://")) return null
        return try {
            val conn = URL(url).openConnection() as HttpURLConnection
            conn.connectTimeout = 2500
            conn.readTimeout = 3000
            conn.instanceFollowRedirects = true
            conn.inputStream.use { BitmapFactory.decodeStream(it) }.also { conn.disconnect() }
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

    private fun drawWrappedTitle(canvas: Canvas, text: String, x: Float, y: Float, maxW: Float, paint: Paint, maxLines: Int = 3) {
        val lineH = paint.textSize * 1.26f
        var start = 0
        var line = 0
        while (start < text.length && line < maxLines) {
            val count = paint.breakText(text, start, text.length, true, maxW, null)
            if (count <= 0) break
            val end = start + count
            val snippet = if (line == maxLines - 1 && end < text.length) {
                text.substring(start, (end - 1).coerceAtLeast(start)) + "…"
            } else {
                text.substring(start, end)
            }
            canvas.drawText(snippet, x, y + line * lineH, paint)
            start = end
            line++
        }
    }

    suspend fun renderBrowseRgba(
        items: List<YouTubeSearchResult>,
        activeTab: Int,
        pageIndex: Int,
        totalPages: Int,
        searchQuery: String,
        loading: Boolean = false,
    ): ByteArray = withContext(Dispatchers.IO) {
        val pageItems = items.take(PAGE_SIZE)
        val thumbs = pageItems.map { downloadThumb(it.thumbnailUrl) }

        val bmp = Bitmap.createBitmap(WIDTH, HEIGHT, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val p = Paint(Paint.ANTI_ALIAS_FLAG)

        // Dark glass panel
        c.drawColor(Color.argb(242, 16, 18, 26))
        p.style = Paint.Style.STROKE
        p.strokeWidth = 4f
        p.color = Color.argb(200, 82, 114, 174)
        c.drawRoundRect(RectF(3f, 3f, WIDTH - 3f, HEIGHT - 3f), 24f, 24f, p)
        p.style = Paint.Style.FILL

        val centerText = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 27f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.CENTER
        }

        // Zone 0: Search bar
        val searchRect = RectF(0.02f * WIDTH, 0.02f * HEIGHT, 0.82f * WIDTH, 0.095f * HEIGHT)
        p.color = Color.rgb(32, 38, 52)
        c.drawRoundRect(searchRect, 18f, 18f, p)
        val searchTextPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = if (searchQuery.isBlank()) Color.rgb(168, 182, 206) else Color.WHITE
            textSize = 27f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.LEFT
        }
        val searchLabel = if (searchQuery.isBlank()) "🔍 點此搜尋 YouTube 影片…" else "🔍 $searchQuery"
        val sCy = searchRect.centerY() - (searchTextPaint.descent() + searchTextPaint.ascent()) / 2f
        c.drawText(searchLabel, searchRect.left + 22f, sCy, searchTextPaint)

        // Zone 1: Close
        val closeRect = RectF(0.84f * WIDTH, 0.02f * HEIGHT, 0.98f * WIDTH, 0.095f * HEIGHT)
        p.color = Color.rgb(186, 52, 62)
        c.drawRoundRect(closeRect, 18f, 18f, p)
        val cCy = closeRect.centerY() - (centerText.descent() + centerText.ascent()) / 2f
        c.drawText("✕", closeRect.centerX(), cCy, centerText)

        // Zones 2..5: 4 Category Tabs
        val tabTop = 0.11f * HEIGHT
        val tabBot = 0.175f * HEIGHT
        for (i in TAB_LABELS.indices) {
            val u0 = 0.02f + i * 0.2425f
            val rect = RectF(u0 * WIDTH, tabTop, (u0 + 0.2325f) * WIDTH, tabBot)
            p.color = if (i == activeTab) Color.rgb(52, 132, 246) else Color.rgb(36, 44, 62)
            c.drawRoundRect(rect, 14f, 14f, p)
            val cy = rect.centerY() - (centerText.descent() + centerText.ascent()) / 2f
            c.drawText(TAB_LABELS[i], rect.centerX(), cy, centerText)
        }

        // Zones 6..13: 2 Columns x 4 Rows = 8 Video Cards
        val titlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(238, 242, 250)
            textSize = 21f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.LEFT
        }
        val badgePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 17f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.RIGHT
        }

        if (loading || pageItems.isEmpty()) {
            val msgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.rgb(182, 198, 224)
                textSize = 34f
                textAlign = Paint.Align.CENTER
            }
            val msg = if (loading) "正在載入 YouTube 影片…" else "找不到影片，請點上方搜尋或切換分類"
            c.drawText(msg, WIDTH * 0.5f, HEIGHT * 0.54f, msgPaint)
        } else {
            for (idx in pageItems.indices) {
                val col = idx % 2
                val row = idx / 2
                val x0 = (if (col == 0) 0.02f else 0.51f) * WIDTH
                val x1 = (if (col == 0) 0.49f else 0.98f) * WIDTH
                val y0 = (0.195f + row * 0.177f) * HEIGHT
                val y1 = y0 + 0.165f * HEIGHT
                val card = RectF(x0, y0, x1, y1)
                p.color = Color.rgb(28, 34, 48)
                c.drawRoundRect(card, 14f, 14f, p)

                // Thumbnail on left half of each compact card (16:9 ~ 216x132)
                val pad = 10f
                val thumbW = 214f
                val thumbRect = RectF(card.left + pad, card.top + pad, card.left + pad + thumbW, card.bottom - pad)
                val thumb = thumbs[idx]
                if (thumb != null) {
                    c.drawBitmap(thumb, Rect(0, 0, thumb.width, thumb.height), thumbRect, null)
                    thumb.recycle()
                } else {
                    p.color = Color.rgb(46, 54, 72)
                    c.drawRoundRect(thumbRect, 8f, 8f, p)
                }

                val dur = formatDuration(pageItems[idx].durationSec)
                if (dur.isNotEmpty()) {
                    val tw = badgePaint.measureText(dur)
                    val bg = RectF(thumbRect.right - tw - 12f, thumbRect.bottom - 26f, thumbRect.right - 4f, thumbRect.bottom - 4f)
                    p.color = Color.argb(205, 0, 0, 0)
                    c.drawRoundRect(bg, 6f, 6f, p)
                    c.drawText(dur, bg.right - 5f, bg.bottom - 5f, badgePaint)
                }

                // Title on right half of card
                drawWrappedTitle(
                    c,
                    pageItems[idx].title,
                    thumbRect.right + 12f,
                    card.top + 36f,
                    card.right - thumbRect.right - 22f,
                    titlePaint,
                    maxLines = 4,
                )
            }
        }

        // Pagination footer (Zones 14 & 15)
        val footTop = 0.91f * HEIGHT
        val footBot = 0.98f * HEIGHT
        val prevRect = RectF(0.02f * WIDTH, footTop, 0.34f * WIDTH, footBot)
        val nextRect = RectF(0.66f * WIDTH, footTop, 0.98f * WIDTH, footBot)
        p.color = if (pageIndex > 0) Color.rgb(46, 60, 88) else Color.rgb(30, 34, 44)
        c.drawRoundRect(prevRect, 14f, 14f, p)
        val pCy = prevRect.centerY() - (centerText.descent() + centerText.ascent()) / 2f
        c.drawText("▲ 上一頁", prevRect.centerX(), pCy, centerText)

        p.color = if (pageIndex + 1 < totalPages) Color.rgb(46, 60, 88) else Color.rgb(30, 34, 44)
        c.drawRoundRect(nextRect, 14f, 14f, p)
        c.drawText("▼ 下一頁", nextRect.centerX(), pCy, centerText)

        val pageText = "第 ${pageIndex + 1} / ${totalPages.coerceAtLeast(1)} 頁"
        c.drawText(pageText, WIDTH * 0.5f, pCy, centerText)

        val buf = ByteBuffer.allocate(WIDTH * HEIGHT * 4)
        bmp.copyPixelsToBuffer(buf)
        bmp.recycle()
        buf.array()
    }

    fun renderKeyboardRgba(query: String): ByteArray {
        val bmp = Bitmap.createBitmap(WIDTH, HEIGHT, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val p = Paint(Paint.ANTI_ALIAS_FLAG)

        c.drawColor(Color.argb(246, 16, 18, 28))
        p.style = Paint.Style.STROKE
        p.strokeWidth = 4f
        p.color = Color.argb(215, 86, 140, 232)
        c.drawRoundRect(RectF(3f, 3f, WIDTH - 3f, HEIGHT - 3f), 24f, 24f, p)
        p.style = Paint.Style.FILL

        val keyPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 32f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.CENTER
        }
        val queryPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 30f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.LEFT
        }

        // Row 0: Query box + Backspace + Back
        val qRect = RectF(0.02f * WIDTH, 0.03f * HEIGHT, 0.60f * WIDTH, 0.12f * HEIGHT)
        p.color = Color.rgb(28, 34, 48)
        c.drawRoundRect(qRect, 16f, 16f, p)
        val qCy = qRect.centerY() - (queryPaint.descent() + queryPaint.ascent()) / 2f
        c.drawText(if (query.isEmpty()) "輸入關鍵字或點下方快捷詞…" else "$query|", qRect.left + 20f, qCy, queryPaint)

        val bsRect = RectF(0.62f * WIDTH, 0.03f * HEIGHT, 0.79f * WIDTH, 0.12f * HEIGHT)
        p.color = Color.rgb(74, 82, 102)
        c.drawRoundRect(bsRect, 16f, 16f, p)
        val kCy0 = bsRect.centerY() - (keyPaint.descent() + keyPaint.ascent()) / 2f
        c.drawText("⌫ 退格", bsRect.centerX(), kCy0, keyPaint)

        val backRect = RectF(0.81f * WIDTH, 0.03f * HEIGHT, 0.98f * WIDTH, 0.12f * HEIGHT)
        p.color = Color.rgb(186, 52, 62)
        c.drawRoundRect(backRect, 16f, 16f, p)
        c.drawText("返回", backRect.centerX(), kCy0, keyPaint)

        // Row 1: 8 Chinese quick-search chips
        val chipTop = 0.15f * HEIGHT
        val chipBot = 0.25f * HEIGHT
        for (i in QUICK_CHIPS.indices) {
            val u0 = 0.02f + i * 0.121f
            val rect = RectF(u0 * WIDTH, chipTop, (u0 + 0.112f) * WIDTH, chipBot)
            p.color = Color.rgb(38, 94, 152)
            c.drawRoundRect(rect, 14f, 14f, p)
            val cy = rect.centerY() - (keyPaint.descent() + keyPaint.ascent()) / 2f
            c.drawText(QUICK_CHIPS[i], rect.centerX(), cy, keyPaint)
        }

        // Rows 2..5: 4x10 QWERTY + numbers keyboard
        for (r in KB_ROWS.indices) {
            val v0 = 0.28f + r * 0.132f
            val v1 = v0 + 0.118f
            for (col in 0 until 10) {
                val u0 = 0.02f + col * 0.0965f
                val u1 = u0 + 0.088f
                val rect = RectF(u0 * WIDTH, v0 * HEIGHT, u1 * WIDTH, v1 * HEIGHT)
                p.color = Color.rgb(44, 52, 70)
                c.drawRoundRect(rect, 14f, 14f, p)
                val cy = rect.centerY() - (keyPaint.descent() + keyPaint.ascent()) / 2f
                c.drawText(KB_ROWS[r][col], rect.centerX(), cy, keyPaint)
            }
        }

        // Row 6: Clear | Space | Search
        val botTop = 0.83f * HEIGHT
        val botBot = 0.95f * HEIGHT
        val clrRect = RectF(0.02f * WIDTH, botTop, 0.24f * WIDTH, botBot)
        val spcRect = RectF(0.26f * WIDTH, botTop, 0.64f * WIDTH, botBot)
        val goRect = RectF(0.66f * WIDTH, botTop, 0.98f * WIDTH, botBot)
        val bCy = clrRect.centerY() - (keyPaint.descent() + keyPaint.ascent()) / 2f

        p.color = Color.rgb(74, 82, 102)
        c.drawRoundRect(clrRect, 16f, 16f, p)
        c.drawText("清除", clrRect.centerX(), bCy, keyPaint)

        p.color = Color.rgb(52, 62, 82)
        c.drawRoundRect(spcRect, 16f, 16f, p)
        c.drawText("空白鍵", spcRect.centerX(), bCy, keyPaint)

        p.color = Color.rgb(36, 152, 92)
        c.drawRoundRect(goRect, 16f, 16f, p)
        c.drawText("🔍 搜尋", goRect.centerX(), bCy, keyPaint)

        val buf = ByteBuffer.allocate(WIDTH * HEIGHT * 4)
        bmp.copyPixelsToBuffer(buf)
        bmp.recycle()
        return buf.array()
    }
}
