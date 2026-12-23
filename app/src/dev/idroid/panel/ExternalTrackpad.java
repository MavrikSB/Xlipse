// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class ExternalTrackpad {
    private ExternalTrackpad() {}

    static float verticalScale(int viewW, int viewH, float panelAspect) {
        if (viewW <= 0 || viewH <= 0 || Float.isNaN(panelAspect) || Float.isInfinite(panelAspect)
                || panelAspect <= 0f) {
            return 0f;
        }
        return Math.min(panelAspect / viewW, 1f / viewH);
    }

    static float normalizeX(float px, int viewW, int viewH, float panelAspect) {
        float k = verticalScale(viewW, viewH, panelAspect);
        if (k <= 0f) return viewW > 0 ? clamp01(px / viewW) : 0.5f;
        return clamp01(0.5f + (px - viewW * 0.5f) * (k / panelAspect));
    }

    static float normalizeY(float py, int viewW, int viewH, float panelAspect) {
        float k = verticalScale(viewW, viewH, panelAspect);
        if (k <= 0f) return viewH > 0 ? clamp01(py / viewH) : 0.5f;
        return clamp01(0.5f + (py - viewH * 0.5f) * k);
    }







    static boolean normalizeMouse(float x, float y, int viewW, int viewH,
                                  boolean hasExternalDisplay, boolean fromExternalDisplay,
                                  float screenLeft, float screenTop,
                                  float screenWidth, float screenHeight,
                                  float[] out) {
        float nx, ny;
        if (hasExternalDisplay == fromExternalDisplay && screenWidth > 0f && screenHeight > 0f) {
            nx = (x - screenLeft) / screenWidth;
            ny = (y - screenTop) / screenHeight;
        } else if (viewW > 0 && viewH > 0) {
            nx = x / viewW;
            ny = y / viewH;
        } else {
            return false;
        }
        out[0] = clamp01(nx);
        out[1] = clamp01(ny);
        return true;
    }

    private static float clamp01(float v) {
        return v < 0f ? 0f : (v > 1f ? 1f : v);
    }
}
