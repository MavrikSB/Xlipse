// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class DesktopShape {
    private static final float NEAR = 1.25f;
    private static final float MAX_HEIGHT = 0.85f;

    private DesktopShape() {}

    static int[] shaped(int[] window, int caption, float aspect, int[] monitor) {
        int ww = window[2] - window[0], wh = window[3] - window[1];
        int mw = monitor[2] - monitor[0], mh = monitor[3] - monitor[1];
        if (aspect <= 0 || ww <= 0 || wh <= caption || mw <= 0 || mh <= 0) return null;
        float has = (float) ww / (wh - caption);
        if (has < aspect * NEAR && has * NEAR > aspect) return null;
        int height = Math.min(wh, Math.round(mh * MAX_HEIGHT));
        int width = Math.round((height - caption) * aspect);
        if (width > mw * MAX_HEIGHT) {
            width = Math.round(mw * MAX_HEIGHT);
            height = Math.round(width / aspect) + caption;
        }
        int left = (window[0] + window[2]) / 2 - width / 2, top = (window[1] + window[3]) / 2 - height / 2;
        left = Math.max(monitor[0], Math.min(left, monitor[2] - width));
        top = Math.max(monitor[1], Math.min(top, monitor[3] - height));
        return new int[] {left, top, left + width, top + height};
    }

    static final int KEEP = 0, FORGET = 1, SAVE = 2;

    static int left(int[] opened, int width, int height, int[][] shaped, int[] display) {
        if (display != null && display[0] == width && display[1] == height) return KEEP;
        if (opened != null && opened[0] == width && opened[1] == height) return KEEP;
        for (int[] s : shaped) if (s[0] == width && s[1] == height) return FORGET;
        return SAVE;
    }

    static int[] openedAfter(int what, int[] opened) {
        return what == SAVE ? null : opened;
    }

    static int[] openedOn(int display, int openedDisplay, int[] opened, int[] now) {
        if (display == openedDisplay) return opened;
        return display < 0 ? null : now;
    }

    static float aspect(String spec, float fallback) {
        if (spec == null) return fallback;
        int x = spec.indexOf('x');
        if (x <= 0) return fallback;
        int end = spec.indexOf('@', x);
        try {
            int w = Integer.parseInt(spec.substring(0, x).trim());
            int h = Integer.parseInt(spec.substring(x + 1, end < 0 ? spec.length() : end).trim());
            return w > 0 && h > 0 ? (float) w / h : fallback;
        } catch (NumberFormatException e) {
            return fallback;
        }
    }
}
