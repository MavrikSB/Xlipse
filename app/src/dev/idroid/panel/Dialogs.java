// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.os.Build;
import android.view.View;
import android.widget.Button;









final class Dialogs {
    private static final java.util.WeakHashMap<View, Integer> BLUR_DEPTH = new java.util.WeakHashMap<>();

    static void blurBackdrop(View view, int radius) {
        if (Build.VERSION.SDK_INT < 31 || view == null) return;
        Integer depth = BLUR_DEPTH.get(view);
        BLUR_DEPTH.put(view, (depth == null ? 0 : depth) + 1);
        view.setRenderEffect(android.graphics.RenderEffect.createBlurEffect(
                radius, radius, android.graphics.Shader.TileMode.CLAMP));
    }

    static void unblurBackdrop(View view) {
        if (Build.VERSION.SDK_INT < 31 || view == null) return;
        Integer depth = BLUR_DEPTH.get(view);
        if (depth == null || depth <= 1) {
            BLUR_DEPTH.remove(view);
            view.setRenderEffect(null);
        } else {
            BLUR_DEPTH.put(view, depth - 1);
        }
    }

    private Dialogs() {
    }

    static AlertDialog.Builder builder(Context context) {
        return new AlertDialog.Builder(context, R.style.Idroid_Dialog);
    }

    
    static AlertDialog danger(AlertDialog dialog) {
        return tint(dialog, DialogInterface.BUTTON_POSITIVE, R.color.error);
    }

    
    static AlertDialog tint(AlertDialog dialog, int whichButton, int colorRes) {
        if (dialog == null) return null;
        Button button = dialog.getButton(whichButton);
        if (button != null) button.setTextColor(dialog.getContext().getColor(colorRes));
        return dialog;
    }
}
