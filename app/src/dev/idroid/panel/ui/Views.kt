// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel.ui

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.os.Build
import android.text.Layout
import android.util.TypedValue
import android.view.View
import android.widget.TextView
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.toArgb

internal fun Context.dp(value: Int) = Math.round(value * resources.displayMetrics.density)

internal fun View.dp(value: Int) = context.dp(value)

internal fun shape(fill: Color, radius: Int) = GradientDrawable().apply {
    setColor(fill.toArgb())
    cornerRadius = radius.toFloat()
}

internal fun pressed(palette: Palette, content: GradientDrawable?) = RippleDrawable(
    ColorStateList.valueOf(palette.ink.copy(alpha = .12f).toArgb()), content,
    if (content == null) shape(Color.White, 0) else null,
)

internal fun label(context: Context, text: CharSequence?, size: Float, line: Float, weight: Int, color: Color) =
    TextView(context).apply {
        typeface = typeface(context, weight)
        setTextSize(TypedValue.COMPLEX_UNIT_SP, size)
        if (Build.VERSION.SDK_INT >= 28) lineHeight =
            TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, line, resources.displayMetrics).toInt()
        setTextColor(color.toArgb())
        textAlignment = View.TEXT_ALIGNMENT_VIEW_START
        this.text = text
        textLocales = resources.configuration.locales
    }

internal fun name(context: Context, text: CharSequence, size: Float, line: Float, weight: Int, color: Color) =
    label(context, text, size, line, weight, color).apply {
        val most = 1.25f * resources.displayMetrics.density
        if (textSize > size * most) {
            setTextSize(TypedValue.COMPLEX_UNIT_PX, size * most)
            if (Build.VERSION.SDK_INT >= 28) lineHeight = (line * most).toInt()
        }
        hyphenationFrequency = Layout.HYPHENATION_FREQUENCY_NORMAL
        importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
    }

object Floating {
    const val INK = 0xFFF5F5F7.toInt()
    const val GROUND = 0xCC2C2C32.toInt()
    const val BAR = 0xF21C1C1F.toInt()
    const val KEY = 0xFF3A3A41.toInt()
    const val QUIET_KEY = 0xFF28282D.toInt()
    const val PRESSED = 0x36FFFFFF
    @JvmField val ACTIVE = Palette.Action.toArgb()
    @JvmField val ACTIVE_TOO = Hue.Green.toArgb()
    @JvmField val TINT = Palette.Dark.tint.toArgb()

    @JvmStatic
    fun shape(context: Context, color: Int, radius: Int): Drawable = GradientDrawable().apply {
        setColor(color)
        cornerRadius = context.dp(radius).toFloat()
    }

    @JvmStatic
    fun button(context: Context, radius: Int): Drawable = RippleDrawable(
        ColorStateList.valueOf(PRESSED),
        (shape(context, GROUND, radius) as GradientDrawable).apply { setStroke(context.dp(1), 0x33FFFFFF) }, null,
    )
}
