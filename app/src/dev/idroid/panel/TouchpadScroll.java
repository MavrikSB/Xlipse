// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class TouchpadScroll {
    static final float PIXELS_PER_WHEEL = 40f;

    private TouchpadScroll() {}

    static float wheel(float pixels) {
        return finite(pixels) / PIXELS_PER_WHEEL;
    }

    static float add(float sum, float sample) {
        return sum + finite(sample);
    }

    private static float finite(float v) {
        return Float.isNaN(v) || Float.isInfinite(v) ? 0f : v;
    }
}
