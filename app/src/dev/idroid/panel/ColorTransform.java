// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.os.Build;
import android.util.Log;
import android.view.SurfaceControl;
import android.view.SurfaceView;

import org.lsposed.hiddenapibypass.HiddenApiBypass;

final class ColorTransform {
    private static final String TAG = "iDroidColor";
    private static final float[] NO_TRANSLATION = {0, 0, 0};
    private static final float[] IDENTITY = {1, 0, 0, 0, 1, 0, 0, 0, 1};

    private float[] matrix;
    private SurfaceView target;
    private boolean failed;

    synchronized void set(float[] m) {
        matrix = m;
        apply();
    }

    synchronized void target(SurfaceView view) {
        target = view;
        apply();
    }

    private void apply() {
        if (Build.VERSION.SDK_INT < 29 || failed || target == null) return;
        SurfaceControl sc = target.getSurfaceControl();
        if (sc == null || !sc.isValid()) return;
        float[] m = matrix != null ? matrix : IDENTITY;
        boolean neutral = true;
        for (int i = 0; i < 9; i++) neutral &= Math.abs(m[i] - IDENTITY[i]) < 0.01f;
        if (neutral) m = IDENTITY;
        float[] columns = {m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]};
        try {
            SurfaceControl.Transaction t = new SurfaceControl.Transaction();
            HiddenApiBypass.invoke(SurfaceControl.Transaction.class, t, "setColorTransform", sc, columns,
                    NO_TRANSLATION);
            HiddenApiBypass.invoke(SurfaceControl.Transaction.class, t, "setCornerRadius", sc,
                    neutral ? 0f : 1f);
            t.apply();
        } catch (Throwable e) {
            failed = true;
            Log.w(TAG, "the layer's colour transform cannot be set", e);
        }
    }
}
