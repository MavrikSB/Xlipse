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
    interface Applier {
        boolean apply(SurfaceControl sc, float[] columns, boolean neutral) throws Throwable;
    }

    private static final String TAG = "iDroidColor";
    private static final float[] NO_TRANSLATION = {0, 0, 0};
    private static final float[] IDENTITY_COLUMNS =
            ColorTransformState.toColumns(ColorTransformState.IDENTITY);

    private final Applier applier;
    private final ColorTransformState state = new ColorTransformState();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private SurfaceView target;
    private SurfaceControl appliedControl;
    private float[] appliedColumns;
    private boolean appliedNonNeutral;
    private Runnable idleTask;
    private long scheduledToken;
    private boolean failed;

    ColorTransform() {
        this(ColorTransform::applyLayer);
    }

    ColorTransform(Applier applier) {
        this.applier = applier;
    }

    synchronized void set(float[] m) {
        execute(state.setTarget(m));
    }

    synchronized void setGpuBaked(float[] baked) {
        execute(state.setGpuBaked(baked));
    }

    synchronized void target(SurfaceView view) {
        boolean changed = target != view;
        if (changed) {
            SurfaceControl prevControl = appliedControl;
            boolean needReset = appliedNonNeutral && !failed && prevControl != null;
            appliedControl = null;
            appliedColumns = null;
            appliedNonNeutral = false;
            if (needReset && Build.VERSION.SDK_INT >= 29 && prevControl.isValid()) {
                SurfaceControl nextControl = view != null ? view.getSurfaceControl() : null;
                if (prevControl != nextControl) {
                    try {
                        applier.apply(prevControl, IDENTITY_COLUMNS, true);
                    } catch (Throwable e) {
                        Log.w(TAG, "the previous layer's colour transform cannot be reset", e);
                    }
                }
            }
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
            appliedNonNeutral = !action.neutral;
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
            if (!applier.apply(sc, columns, neutral)) return false;
            appliedControl = sc;
            appliedColumns = columns;
            appliedNonNeutral = !neutral;
            return true;
        } catch (Throwable e) {
            failed = true;
            Log.w(TAG, "the layer's colour transform cannot be set", e);
            return false;
        }
    }

    private static boolean applyLayer(SurfaceControl sc, float[] columns, boolean neutral) throws Throwable {
        if (Build.VERSION.SDK_INT < 29 || sc == null || !sc.isValid()) return false;
        SurfaceControl.Transaction t = new SurfaceControl.Transaction();
        try {
            HiddenApiBypass.invoke(SurfaceControl.Transaction.class, t, "setColorTransform", sc, columns,
                    NO_TRANSLATION);
            HiddenApiBypass.invoke(SurfaceControl.Transaction.class, t, "setCornerRadius", sc,
                    neutral ? 0f : 1f);
            t.apply();
            return true;
        } finally {
            t.close();
        }
    }
}
