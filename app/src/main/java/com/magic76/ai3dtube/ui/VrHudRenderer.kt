package com.magic76.ai3dtube.ui

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import java.nio.ByteBuffer

/**
 * YouTube Quest VR-style layered bottom HUD (1024x384 RGBA8888):
 *  - Top (v: 0.14..0.33): Title + Time/Status + Thick Red Seek Bar (u: 0.03..0.97)
 *  - Middle Hero Transport (v: 0.36..0.64):
 *      [0] -10s (u: 0.24..0.40) | [1] BIG Play/Pause (u: 0.42..0.58) | [2] +10s (u: 0.60..0.76)
 *  - Bottom Settings Row (v: 0.69..0.94): 8 wide pill buttons (u0 = 0.02 + k*0.121, w = 0.112)
 *      [3] Curved/Flat  [4] Screen-  [5] Screen+  [6] 3D/2D
 *      [7] Depth-       [8] Depth+   [9] Quality  [10] Sidebar
 */
object VrHudRenderer {
    const val WIDTH = 1024
    const val HEIGHT = 384

    private fun formatTime(ms: Long): String {
        val totalSec = (ms / 1000L).coerceAtLeast(0L)
        val h = totalSec / 3600L
        val m = (totalSec % 3600L) / 60L
        val s = totalSec % 60L
        return if (h > 0L) "%d:%02d:%02d".format(h, m, s) else "%d:%02d".format(m, s)
    }

    fun renderRgba(
        title: String,
        isPlaying: Boolean,
        positionMs: Long,
        durationMs: Long,
        mode3d: Boolean,
        curvedScreen: Boolean,
        depthStrength: Float,
        qualityTier: Int,
        screenWidthMeters: Float,
        sidebarOpen: Boolean,
    ): ByteArray {
        val bmp = Bitmap.createBitmap(WIDTH, HEIGHT, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val p = Paint(Paint.ANTI_ALIAS_FLAG)

        // Sleek dark frosted glass card
        c.drawColor(Color.TRANSPARENT)
        p.color = Color.argb(236, 15, 17, 24)
        c.drawRoundRect(RectF(2f, 2f, WIDTH - 2f, HEIGHT - 2f), 28f, 28f, p)
        p.style = Paint.Style.STROKE
        p.strokeWidth = 2.5f
        p.color = Color.argb(135, 115, 135, 172)
        c.drawRoundRect(RectF(3f, 3f, WIDTH - 3f, HEIGHT - 3f), 27f, 27f, p)
        p.style = Paint.Style.FILL

        // 1. Top title & live status telemetry
        val titlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(240, 244, 252)
            textSize = 25f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.LEFT
        }
        val clippedTitle = if (title.length > 30) title.take(29) + "…" else title.ifBlank { "AI 3D Tube" }
        c.drawText(clippedTitle, 32f, 44f, titlePaint)

        val infoPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(186, 198, 220)
            textSize = 22f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.RIGHT
        }
        val timeText = if (durationMs > 0L) "${formatTime(positionMs)} / ${formatTime(durationMs)}" else formatTime(positionMs)
        val depthPct = ((depthStrength / 0.032f) * 100f).toInt().coerceIn(0, 100)
        val curveTag = if (curvedScreen) "曲面" else "平面"
        val infoRight = "$timeText  ·  ${if (mode3d) "3D $depthPct%" else "2D"}  ·  $curveTag ${"%.1f".format(screenWidthMeters)}m"
        c.drawText(infoRight, WIDTH - 32f, 44f, infoPaint)

        // 2. Thick YouTube Red Seek Bar (v: 0.14..0.33, centered at 0.235)
        val barLeft = 0.03f * WIDTH
        val barRight = 0.97f * WIDTH
        val barCy = 0.235f * HEIGHT
        val barH = 14f
        p.color = Color.argb(195, 76, 84, 104)
        c.drawRoundRect(RectF(barLeft, barCy - barH / 2f, barRight, barCy + barH / 2f), 7f, 7f, p)

        val frac = if (durationMs > 0L) (positionMs.toFloat() / durationMs.toFloat()).coerceIn(0f, 1f) else 0f
        val fillRight = barLeft + (barRight - barLeft) * frac
        p.color = Color.rgb(255, 36, 36)
        c.drawRoundRect(RectF(barLeft, barCy - barH / 2f, fillRight.coerceAtLeast(barLeft + 12f), barCy + barH / 2f), 7f, 7f, p)
        c.drawCircle(fillRight, barCy, 14f, p)
        p.color = Color.WHITE
        c.drawCircle(fillRight, barCy, 5.5f, p)

        // 3. Middle Hero Transport Row (3 BIG easy-to-hit buttons)
        val heroTop = 0.36f * HEIGHT
        val heroBot = 0.64f * HEIGHT
        val heroText = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 32f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.CENTER
        }
        val heroRects = arrayOf(
            RectF(0.24f * WIDTH, heroTop, 0.40f * WIDTH, heroBot),
            RectF(0.42f * WIDTH, heroTop, 0.58f * WIDTH, heroBot),
            RectF(0.60f * WIDTH, heroTop, 0.76f * WIDTH, heroBot),
        )
        val heroLabels = arrayOf("↺ -10s", if (isPlaying) "⏸ 暫停" else "▶ 播放", "↻ +10s")
        val heroColors = intArrayOf(
            Color.rgb(52, 60, 80),
            if (isPlaying) Color.rgb(224, 52, 52) else Color.rgb(34, 174, 96),
            Color.rgb(52, 60, 80),
        )
        for (i in 0 until 3) {
            p.color = heroColors[i]
            c.drawRoundRect(heroRects[i], 28f, 28f, p)
            val cy = heroRects[i].centerY() - (heroText.descent() + heroText.ascent()) / 2f
            c.drawText(heroLabels[i], heroRects[i].centerX(), cy, heroText)
        }

        // 4. Bottom Settings Row: 8 wide pill buttons
        val qualLabel = when (qualityTier) {
            0 -> "1080p"
            1 -> "2K"
            else -> "4K"
        }
        val labels = arrayOf(
            if (curvedScreen) "曲面幕" else "平面幕",
            "螢幕 -",
            "螢幕 +",
            if (mode3d) "3D 開" else "2D",
            "深度 -",
            "深度 +",
            qualLabel,
            if (sidebarOpen) "收推薦" else "推薦欄",
        )
        val btnText = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 25f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.CENTER
        }
        val btnTop = 0.69f * HEIGHT
        val btnBot = 0.94f * HEIGHT
        for (k in 0 until 8) {
            val u0 = 0.02f + k * 0.121f
            val u1 = u0 + 0.112f
            val rect = RectF(u0 * WIDTH, btnTop, u1 * WIDTH, btnBot)
            p.color = when (k) {
                0 -> if (curvedScreen) Color.rgb(34, 136, 168) else Color.rgb(58, 66, 86)
                1, 2 -> Color.rgb(38, 92, 110)
                3 -> if (mode3d) Color.rgb(44, 122, 236) else Color.rgb(66, 72, 88)
                6 -> when (qualityTier) {
                    0 -> Color.rgb(36, 138, 82)
                    1 -> Color.rgb(44, 112, 224)
                    else -> Color.rgb(132, 68, 212)
                }
                7 -> if (sidebarOpen) Color.rgb(232, 162, 34) else Color.rgb(196, 112, 26)
                else -> Color.rgb(48, 56, 74)
            }
            c.drawRoundRect(rect, 18f, 18f, p)
            val cy = rect.centerY() - (btnText.descent() + btnText.ascent()) / 2f
            c.drawText(labels[k], rect.centerX(), cy, btnText)
        }

        val buf = ByteBuffer.allocate(WIDTH * HEIGHT * 4)
        bmp.copyPixelsToBuffer(buf)
        bmp.recycle()
        return buf.array()
    }
}
