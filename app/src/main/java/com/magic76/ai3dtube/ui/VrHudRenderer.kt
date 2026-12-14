package com.magic76.ai3dtube.ui

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import java.nio.ByteBuffer

/**
 * Renders the YouTube VR-style bottom HUD bar into a crisp 1024x256 RGBA8888 texture.
 * Normalized hit regions match hand_gestures.h:
 *  - Seek bar: u in [0.03..0.97], v in [0.16..0.38]
 *  - 10 bottom buttons (v in [0.46..0.90]):
 *      u0(i) = 0.015 + i * 0.0975, u1(i) = u0(i) + 0.0915
 */
object VrHudRenderer {
    const val WIDTH = 1024
    const val HEIGHT = 256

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
        depthStrength: Float,
        qualityTier: Int,
        screenWidthMeters: Float,
        pickerOpen: Boolean,
    ): ByteArray {
        val bmp = Bitmap.createBitmap(WIDTH, HEIGHT, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        val p = Paint(Paint.ANTI_ALIAS_FLAG)

        // Sleek YouTube VR dark translucent glass pill
        c.drawColor(Color.TRANSPARENT)
        p.color = Color.argb(232, 16, 18, 26)
        c.drawRoundRect(RectF(2f, 2f, WIDTH - 2f, HEIGHT - 2f), 26f, 26f, p)
        p.style = Paint.Style.STROKE
        p.strokeWidth = 2.5f
        p.color = Color.argb(140, 110, 130, 165)
        c.drawRoundRect(RectF(3f, 3f, WIDTH - 3f, HEIGHT - 3f), 25f, 25f, p)
        p.style = Paint.Style.FILL

        // Top info row: video title (left) + time & depth readout (right)
        val titlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(236, 240, 248)
            textSize = 23f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.LEFT
        }
        val clippedTitle = if (title.length > 34) title.take(33) + "…" else title.ifBlank { "AI 3D Tube" }
        c.drawText(clippedTitle, 32f, 38f, titlePaint)

        val timePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.rgb(188, 198, 218)
            textSize = 21f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.RIGHT
        }
        val timeText = if (durationMs > 0L) {
            "${formatTime(positionMs)} / ${formatTime(durationMs)}"
        } else {
            formatTime(positionMs)
        }
        val depthPct = ((depthStrength / 0.032f) * 100f).toInt().coerceIn(0, 100)
        val infoRight = "$timeText  ·  3D ${if (mode3d) "$depthPct%" else "關"}  ·  ${"%.1f".format(screenWidthMeters)}m"
        c.drawText(infoRight, WIDTH - 32f, 38f, timePaint)

        // YouTube Red Seek Bar (u: 0.03..0.97, v: 0.24..0.32)
        val barLeft = 0.03f * WIDTH
        val barRight = 0.97f * WIDTH
        val barCy = 0.27f * HEIGHT
        val barH = 11f
        p.color = Color.argb(190, 74, 82, 102)
        c.drawRoundRect(RectF(barLeft, barCy - barH / 2f, barRight, barCy + barH / 2f), 6f, 6f, p)

        val frac = if (durationMs > 0L) (positionMs.toFloat() / durationMs.toFloat()).coerceIn(0f, 1f) else 0f
        val fillRight = barLeft + (barRight - barLeft) * frac
        p.color = Color.rgb(255, 36, 36) // YouTube signature red
        c.drawRoundRect(RectF(barLeft, barCy - barH / 2f, fillRight.coerceAtLeast(barLeft + 10f), barCy + barH / 2f), 6f, 6f, p)
        // Red scrubber knob
        c.drawCircle(fillRight, barCy, 11f, p)
        p.color = Color.WHITE
        c.drawCircle(fillRight, barCy, 4.5f, p)

        // Bottom row: 10 crisp YouTube VR-style pill buttons
        val qualLabel = when (qualityTier) {
            0 -> "1080p"
            1 -> "2K"
            else -> "4K"
        }
        val labels = arrayOf(
            if (isPlaying) "⏸ 暫停" else "▶ 播放",
            "↺ -10s",
            "↻ +10s",
            "縮小",
            "放大",
            if (mode3d) "3D 開" else "2D",
            "深度 -",
            "深度 +",
            qualLabel,
            if (pickerOpen) "收起" else "選片",
        )
        val btnText = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 23f
            typeface = Typeface.DEFAULT_BOLD
            textAlign = Paint.Align.CENTER
        }
        val btnTop = 0.46f * HEIGHT
        val btnBot = 0.90f * HEIGHT
        for (i in 0 until 10) {
            val u0 = 0.015f + i * 0.0975f
            val u1 = u0 + 0.0915f
            val rect = RectF(u0 * WIDTH, btnTop, u1 * WIDTH, btnBot)
            p.color = when (i) {
                0 -> if (isPlaying) Color.rgb(214, 128, 36) else Color.rgb(34, 168, 92)
                3, 4 -> Color.rgb(34, 96, 114)
                5 -> if (mode3d) Color.rgb(44, 122, 236) else Color.rgb(66, 72, 88)
                8 -> when (qualityTier) {
                    0 -> Color.rgb(36, 138, 82)
                    1 -> Color.rgb(44, 112, 224)
                    else -> Color.rgb(132, 68, 212)
                }
                9 -> if (pickerOpen) Color.rgb(232, 166, 36) else Color.rgb(206, 120, 28)
                else -> Color.rgb(46, 54, 72)
            }
            c.drawRoundRect(rect, 16f, 16f, p)
            val cy = rect.centerY() - (btnText.descent() + btnText.ascent()) / 2f
            c.drawText(labels[i], rect.centerX(), cy, btnText)
        }

        val buf = ByteBuffer.allocate(WIDTH * HEIGHT * 4)
        bmp.copyPixelsToBuffer(buf)
        bmp.recycle()
        return buf.array()
    }
}
