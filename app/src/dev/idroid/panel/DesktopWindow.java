// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.app.ActivityOptions;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.view.Display;
import android.view.WindowInsets;
import android.view.WindowMetrics;

final class DesktopWindow {
    private static final String SHAPED = "dev.idroid.panel.extra.DESKTOP_SHAPED";
    private static final String PREFS = "desktop-window", LEFT_WIDTH = "left-width-", LEFT_HEIGHT = "left-height-";
    private static final String SHAPED_WIDTH = "shaped-width-", SHAPED_HEIGHT = "shaped-height-";
    private static final String CAPTION = "caption";
    private static final int CAPTION_DP = 40;

    private DesktopWindow() {}

    static boolean onDesktop(Activity a) {
        if (Build.VERSION.SDK_INT < 30 || !a.isInMultiWindowMode() || a.isInPictureInPictureMode()) return false;
        Display d = a.getDisplay();
        return d != null && d.getDisplayId() != Display.DEFAULT_DISPLAY;
    }

    static boolean fillsDisplay(Activity a) {
        if (!a.isInMultiWindowMode()) return true;
        if (Build.VERSION.SDK_INT < 30) return false;
        android.view.WindowManager wm = a.getWindowManager();
        return wm.getCurrentWindowMetrics().getBounds().equals(wm.getMaximumWindowMetrics().getBounds());
    }

    static boolean reshape(Activity a, Device device, Bundle saved) {
        if (Build.VERSION.SDK_INT < 30 || saved != null) return false;
        Intent intent = a.getIntent();
        if (intent == null || intent.getBooleanExtra(SHAPED, false)) return false;
        String action = intent.getAction();
        if (action != null && !Intent.ACTION_MAIN.equals(action)) return false;
        if (intent.getData() != null || !onDesktop(a)) return false;
        WindowMetrics now = a.getWindowManager().getCurrentWindowMetrics();
        Rect bounds = now.getBounds();
        if (bounds.width() <= 0 || bounds.height() <= 0) return false;
        Rect to = boundsFor(a, now, device);
        if (to == null) return false;
        if (!openAgain(a, new Intent(intent).setClass(a, a.getClass()), to)) return false;
        android.util.Log.i("iDroid", "desktop window " + bounds + " opened again as " + to);
        return true;
    }

    private static boolean openAgain(Activity a, Intent again, Rect to) {
        Intent step = new Intent(a, DesktopReshape.class)
                .putExtra(DesktopReshape.INTENT, again.putExtra(SHAPED, true))
                .putExtra(DesktopReshape.BOUNDS, to)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
        ActivityOptions o = ActivityOptions.makeBasic().setLaunchBounds(to);
        if (a.getDisplay() != null) o.setLaunchDisplayId(a.getDisplay().getDisplayId());
        try {
            a.startActivity(step, o.toBundle());
        } catch (RuntimeException e) {
            android.util.Log.w("iDroid", "desktop window not opened again", e);
            return false;
        }
        a.finishAndRemoveTask();
        return true;
    }

    @android.annotation.TargetApi(30)
    private static Rect boundsFor(Activity a, WindowMetrics now, Device device) {
        Rect bounds = now.getBounds();
        String way = key(device);
        SharedPreferences p = a.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        int leftWidth = p.getInt(LEFT_WIDTH + way, 0), leftHeight = p.getInt(LEFT_HEIGHT + way, 0);
        if (leftWidth == bounds.width() && leftHeight == bounds.height())
            return null;
        Rect max = a.getWindowManager().getMaximumWindowMetrics().getBounds();
        if (leftWidth > 0 && leftHeight > 0) {
            int w = Math.min(leftWidth, max.width()), h = Math.min(leftHeight, max.height());
            int l = Math.max(max.left, Math.min(bounds.left, max.right - w));
            int t = Math.max(max.top, Math.min(bounds.top, max.bottom - h));
            return new Rect(l, t, l + w, t + h);
        }
        Rect to = shaped(a, now, p, bounds, max, aspect(a, device));
        if (to != null)
            p.edit().putInt(SHAPED_WIDTH + way, to.width()).putInt(SHAPED_HEIGHT + way, to.height()).apply();
        return to;
    }

    private static float aspect(Activity a, Device device) {
        if (device != Device.MAC) return device.aspect;
        String spec = Kernel.cachedMacPanelSpec();
        if (spec == null || spec.isEmpty()) {
            ExternalDisplay.setLaunchDisplayId(ExternalDisplay.activityDisplayId(a));
            try {
                spec = Kernel.effectiveMacPanelSpec(a);
            } catch (RuntimeException e) {
                spec = null;
            }
        }
        return DesktopShape.aspect(spec, device.aspect);
    }

    static int desktopDisplay(Activity a) {
        return onDesktop(a) ? a.getDisplay().getDisplayId() : -1;
    }

    static boolean openAs(Activity from, Device device) {
        if (Build.VERSION.SDK_INT < 30) return false;
        Activity where = MainActivity.window();
        if (where == null || where.isFinishing() || where.isDestroyed() || !onDesktop(where)) return false;
        WindowMetrics now = where.getWindowManager().getCurrentWindowMetrics();
        Rect to = boundsFor(where, now, device);
        if (to == null) to = now.getBounds();
        if (!openInPlaceOf(from, where, to)) return false;
        android.util.Log.i("iDroid", "desktop window " + now.getBounds() + " switched to " + device + " as " + to);
        return true;
    }

    private static boolean openInPlaceOf(Activity from, Activity where, Rect to) {
        Intent next = new Intent(from, MainActivity.class).putExtra(SHAPED, true)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_MULTIPLE_TASK);
        ActivityOptions o = ActivityOptions.makeBasic().setLaunchBounds(to);
        if (where.getDisplay() != null) o.setLaunchDisplayId(where.getDisplay().getDisplayId());
        try {
            from.startActivity(next, o.toBundle());
        } catch (RuntimeException e) {
            android.util.Log.w("iDroid", "desktop window not opened again", e);
            return false;
        }
        if (!where.isFinishing()) where.finishAndRemoveTask();
        return true;
    }

    static android.graphics.Point openedSize(Activity a) {
        if (Build.VERSION.SDK_INT < 30 || !onDesktop(a)) return null;
        Rect b = a.getWindowManager().getCurrentWindowMetrics().getBounds();
        return new android.graphics.Point(b.width(), b.height());
    }

    private static Rect shaped(Activity a, WindowMetrics now, SharedPreferences p, Rect bounds, Rect max, float aspect) {
        int caption = caption(a, now, p);
        int[] r = DesktopShape.shaped(new int[] {bounds.left, bounds.top, bounds.right, bounds.bottom}, caption,
                aspect, new int[] {max.left, max.top, max.right, max.bottom});
        return r == null ? null : new Rect(r[0], r[1], r[2], r[3]);
    }

    @android.annotation.TargetApi(30)
    private static int caption(Activity a, WindowMetrics now, SharedPreferences p) {
        int caption = now.getWindowInsets().getInsets(WindowInsets.Type.captionBar()).top;
        if (caption <= 0) caption = p.getInt(CAPTION, 0);
        if (caption <= 0) caption = Math.round(CAPTION_DP * a.getResources().getDisplayMetrics().density);
        return caption;
    }

    private static String key(Device device) {
        return device.name().toLowerCase(java.util.Locale.ROOT);
    }

    static int left(Activity a, Device device, android.graphics.Point opened) {
        if (!onDesktop(a)) return DesktopShape.KEEP;
        WindowMetrics now = a.getWindowManager().getCurrentWindowMetrics();
        Rect b = now.getBounds();
        String way = key(device);
        SharedPreferences p = a.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        SharedPreferences.Editor e = p.edit();
        int caption = now.getWindowInsets().getInsets(WindowInsets.Type.captionBar()).top;
        if (caption > 0) e.putInt(CAPTION, caption);
        int[][] shaped = {{p.getInt(SHAPED_WIDTH + way, 0), p.getInt(SHAPED_HEIGHT + way, 0)}};
        Rect max = a.getWindowManager().getMaximumWindowMetrics().getBounds();
        int what = DesktopShape.left(opened == null ? null : new int[] {opened.x, opened.y}, b.width(), b.height(),
                shaped, new int[] {max.width(), max.height()});
        if (what == DesktopShape.FORGET)
            e.remove(LEFT_WIDTH + way).remove(LEFT_HEIGHT + way);
        else if (what == DesktopShape.SAVE)
            e.putInt(LEFT_WIDTH + way, b.width()).putInt(LEFT_HEIGHT + way, b.height());
        e.apply();
        return what;
    }
}
