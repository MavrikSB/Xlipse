// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.SurfaceControl;
import android.view.SurfaceView;

import java.util.Arrays;

import org.lsposed.hiddenapibypass.HiddenApiBypass;

final class ColorTransform {
    private static final String TAG = "iDroidColor";
    private static final float[] NO_TRANSLATION = {0, 0, 0};

    private final ColorTransformState state = new ColorTransformState();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private SurfaceView target;
    private SurfaceControl appliedControl;
    private float[] appliedColumns;
    private Runnable idleTask;
    private long scheduledToken;
    private boolean failed;

    synchronized void set(float[] m) {
        execute(state.setTarget(m));
    }

    synchronized void setGpuBaked(float[] baked) {
        execute(state.setGpuBaked(baked));
    }

    synchronized void target(SurfaceView view) {
        boolean changed = target != view;
        if (changed) {
            appliedControl = null;
            appliedColumns = null;
        }
        target = view;
        execute(state.onTargetViewChanged(view != null, changed));
    }

    interface TransactionCommit {
        boolean commit(SurfaceControl.Transaction tx);
    }

    synchronized boolean applyGpuBakedAtomic(float[] baked, TransactionCommit commit) {
        ColorTransformState.Action action = state.setGpuBaked(baked);
        applyTimer(action);
        SurfaceControl.Transaction tx = null;
        SurfaceControl pendingControl = null;
        float[] pendingColumns = null;
        if (action.applyNow && Build.VERSION.SDK_INT >= 29 && !failed && target != null) {
            SurfaceControl sc = target.getSurfaceControl();
            if (sc != null && sc.isValid()) {
                if (sc == appliedControl && Arrays.equals(action.columns, appliedColumns)) {
                    state.confirmApplied(!action.neutral);
                } else {
                    try {
                        SurfaceControl.Transaction staged = new SurfaceControl.Transaction();
                        HiddenApiBypass.invoke(SurfaceControl.Transaction.class, staged,
                                "setColorTransform", sc, action.columns, NO_TRANSLATION);
                        HiddenApiBypass.invoke(SurfaceControl.Transaction.class, staged,
                                "setCornerRadius", sc, action.neutral ? 0f : 1f);
                        tx = staged;
                        pendingControl = sc;
                        pendingColumns = action.columns;
                    } catch (Throwable e) {
                        failed = true;
                        Log.w(TAG, "the layer's colour transform cannot be set", e);
                    }
                }
            }
        }
        boolean committed = false;
        try {
            committed = commit.commit(tx);
        } finally {
            if (tx != null) tx.close();
        }
        if (tx != null && committed) {
            appliedControl = pendingControl;
            appliedColumns = pendingColumns;
            state.confirmApplied(!action.neutral);
        }
        return committed;
    }

    private synchronized void onIdleTimeout(long token) {
        if (idleTask != null && token == scheduledToken) idleTask = null;
        execute(state.onIdleTimeout(token));
    }

    private void applyTimer(ColorTransformState.Action action) {
        if (action.cancelPending && idleTask != null) {
            handler.removeCallbacks(idleTask);
            idleTask = null;
        }
        if (action.scheduleDelayMs >= 0 && target != null && Build.VERSION.SDK_INT >= 29 && !failed) {
            final long token = action.token;
            scheduledToken = token;
            idleTask = () -> onIdleTimeout(token);
            handler.postDelayed(idleTask, action.scheduleDelayMs);
        }
    }

    private void execute(ColorTransformState.Action action) {
        applyTimer(action);
        if (action.applyNow) {
            if (applyToSurface(action.columns, action.neutral)) {
                state.confirmApplied(!action.neutral);
            }
        }
    }

    private boolean applyToSurface(float[] columns, boolean neutral) {
        if (Build.VERSION.SDK_INT < 29 || failed || target == null) return false;
        SurfaceControl sc = target.getSurfaceControl();
        if (sc == null || !sc.isValid()) return false;
        if (sc == appliedControl && Arrays.equals(columns, appliedColumns)) return true;
        try {
            SurfaceControl.Transaction t = new SurfaceControl.Transaction();
            HiddenApiBypass.invoke(SurfaceControl.Transaction.class, t, "setColorTransform", sc, columns,
                    NO_TRANSLATION);
            HiddenApiBypass.invoke(SurfaceControl.Transaction.class, t, "setCornerRadius", sc,
                    neutral ? 0f : 1f);
            t.apply();
            appliedControl = sc;
            appliedColumns = columns;
            return true;
        } catch (Throwable e) {
            failed = true;
            Log.w(TAG, "the layer's colour transform cannot be set", e);
            return false;
        }
    }
}
