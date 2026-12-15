// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.graphics.Insets;
import android.os.Build;
import android.view.DisplayCutout;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;












final class ImmersiveMode {
    
    private static final long REHIDE_DELAY_MS = 2000L;

    static ImmersiveMode attach(Activity activity, View content) {
        ImmersiveMode mode = new ImmersiveMode(activity, content);
        mode.install();
        mode.apply();
        return mode;
    }

    private final Activity activity;
    private final View decor;
    private final View content;
    private final int basePaddingLeft;
    private final int basePaddingTop;
    private final int basePaddingRight;
    private final int basePaddingBottom;
    private final Runnable rehide = this::apply;

    private ImmersiveMode(Activity activity, View content) {
        this.activity = activity;
        this.decor = activity.getWindow().getDecorView();
        this.content = content;
        
        this.basePaddingLeft = content.getPaddingLeft();
        this.basePaddingTop = content.getPaddingTop();
        this.basePaddingRight = content.getPaddingRight();
        this.basePaddingBottom = content.getPaddingBottom();
    }

    private void install() {
        if (Build.VERSION.SDK_INT >= 30) {
            decor.setOnApplyWindowInsetsListener((v, insets) -> {
                boolean barsVisible = insets.isVisible(WindowInsets.Type.statusBars())
                        || insets.isVisible(WindowInsets.Type.navigationBars());
                if (activity.hasWindowFocus() && !activity.isInMultiWindowMode()
                        && !insets.isVisible(WindowInsets.Type.ime()) && barsVisible) {
                    v.removeCallbacks(rehide);
                    v.postDelayed(rehide, REHIDE_DELAY_MS);
                } else {
                    v.removeCallbacks(rehide);
                }
                return v.onApplyWindowInsets(insets);
            });
        }

        content.setOnApplyWindowInsetsListener((v, insets) -> {
            int left, top, right, bottom;
            if (Build.VERSION.SDK_INT >= 30) {
                
                
                
                Insets navigation = insets.getInsetsIgnoringVisibility(
                        WindowInsets.Type.navigationBars());
                Insets cutout = insets.getInsets(WindowInsets.Type.displayCutout());
                left = Math.max(navigation.left, cutout.left);
                top = cutout.top;
                right = Math.max(navigation.right, cutout.right);
                bottom = Math.max(navigation.bottom, cutout.bottom);
            } else {
                
                
                left = insets.getStableInsetLeft();
                top = insets.getStableInsetTop();
                right = insets.getStableInsetRight();
                bottom = insets.getStableInsetBottom();
                if (Build.VERSION.SDK_INT >= 28) {
                    DisplayCutout cutout = insets.getDisplayCutout();
                    if (cutout != null) {
                        left = Math.max(left, cutout.getSafeInsetLeft());
                        top = Math.max(top, cutout.getSafeInsetTop());
                        right = Math.max(right, cutout.getSafeInsetRight());
                        bottom = Math.max(bottom, cutout.getSafeInsetBottom());
                    }
                }
                if (Build.VERSION.SDK_INT >= 29) {
                    Insets gestures = insets.getSystemGestureInsets();
                    left = Math.max(left, gestures.left);
                    right = Math.max(right, gestures.right);
                }
            }
            v.setPadding(basePaddingLeft + left, basePaddingTop + top,
                    basePaddingRight + right, basePaddingBottom + bottom);
            return insets;
        });
        content.requestApplyInsets();
    }

    
    void apply() {
        if (activity.isFinishing()) return;
        Window window = activity.getWindow();

        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
            WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            }
        } else {
            window.getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }

        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams attrs = window.getAttributes();
            attrs.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
                    ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                    : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(attrs);
        }
    }

    
    void cancel() {
        decor.removeCallbacks(rehide);
    }
}
