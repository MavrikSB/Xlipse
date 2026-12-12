// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.view.Surface;

final class DisplayLink {
    private static volatile PanelView owner;

    static final boolean LOADED = load();

    private static boolean load() {
        try {
            System.loadLibrary("idroidpanel");
            return true;
        } catch (Throwable t) {
            return false;
        }
    }

    static synchronized void surface(PanelView view, Surface surface) {
        if (!LOADED || (surface == null && owner != view)) return;
        owner = surface == null ? null : view;
        setSurface(surface);
    }

    static synchronized void panel(PanelView view, int left, int top, int width, int height, boolean on) {
        if (view == owner) setPanel(left, top, width, height, on);
    }

    static synchronized void alpha(PanelView view, float alpha) {
        if (view == owner) setAlpha(alpha);
    }

    static long frames() {
        return LOADED ? frameCount() : 0;
    }

    static long frameSize() {
        return LOADED ? frameSizeNative() : 0;
    }

    private static void onFrameSize() {
        PanelView view = owner;
        if (view != null) view.post(view::layoutByFrameSize);
    }

    static synchronized void frameRate(PanelView view, float hz) {
        if (view == owner) setFrameRate(hz);
    }

    static void boost() {
        if (LOADED) hintBoost();
    }

    private static native void hintBoost();

    private static native void setSurface(Surface surface);

    private static native void setFrameRate(float hz);

    private static native void setAlpha(float alpha);

    private static native long frameCount();

    private static native long frameSizeNative();

    private static native void setPanel(int left, int top, int width, int height, boolean on);

    private DisplayLink() {}
}
