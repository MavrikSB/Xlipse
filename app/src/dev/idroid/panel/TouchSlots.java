// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.util.Arrays;

abstract class TouchSlots implements Runnable {
    static final int MAX_FINGERS = 5;
    static final int DOWN = 0, MOVE = 1, UP = 2, CANCEL = 3;
    static final float BACK_COMMIT_X = 0.6f;
    static final int BACK_END_STEPS = 4;
    static final long BACK_END_STEP_MS = 12;

    static final float HOME_CENTER_X = 0.5f;
    static final float HOME_START_LIFT = 0.025f;
    static final float HOME_MAX_DRAG_LIFT = 0.65f;
    static final float HOME_COMMIT_MIN_TRAVEL = 0.15f;
    static final float HOME_COMMIT_Y = 0.65f;
    static final int HOME_END_STEPS = 3;
    static final long HOME_END_STEP_MS = 10;
    static final float HOME_SWIPE_GAIN = 1.4f;
    static final float HOME_PROGRESS_LIFT = 0.35f;

    private static final int SYNTHETIC = -2;
    private static final int FIRST_SWITCHER_ID = 32;
    private static final int MODE_NONE = 0, MODE_BACK_LEFT = 1, MODE_BACK_RIGHT = 2, MODE_HOME = 3;

    private final int[] pointerOfFinger = new int[MAX_FINGERS];
    final float[] fingerX = new float[MAX_FINGERS];
    final float[] fingerY = new float[MAX_FINGERS];

    private int backFinger = -1;
    private int backStep;
    private int backMode = MODE_NONE;
    private float backX, backY, backFromX, backToX, backFromY, backToY;
    private int switcherPointer = FIRST_SWITCHER_ID;

    TouchSlots() {
        Arrays.fill(pointerOfFinger, -1);
    }

    abstract void backTouch(int finger, int phase, float u, float v);

    abstract void cancelFinger(long nanos, int finger, float x, float y);

    abstract void scheduleBackStep(long delayMs);

    static float homeLift(float touchX, int viewWidth, float panelHeight, float progress) {
        float lift;
        if (viewWidth > 0 && panelHeight > 0f && Float.isFinite(touchX)) {
            float dx = Math.max(0f, viewWidth - touchX);
            lift = (dx / panelHeight) * HOME_SWIPE_GAIN;
        } else {
            lift = Float.isFinite(progress) ? Math.max(0f, progress) * HOME_PROGRESS_LIFT : 0f;
        }
        return Math.max(0f, Math.min(HOME_MAX_DRAG_LIFT, lift));
    }

    int fingerOf(int pointerId, boolean assign) {
        for (int f = 0; f < MAX_FINGERS; ++f) {
            if (pointerOfFinger[f] == pointerId) return f;
        }
        if (assign) {
            for (int f = 0; f < MAX_FINGERS; ++f) {
                if (pointerOfFinger[f] == -1) {
                    pointerOfFinger[f] = pointerId;
                    return f;
                }
            }
        }
        return -1;
    }

    boolean active(int finger) {
        return finger >= 0 && finger < MAX_FINGERS && pointerOfFinger[finger] >= 0;
    }

    boolean matches(int finger, int pointerId) {
        return finger >= 0 && finger < MAX_FINGERS && pointerOfFinger[finger] == pointerId;
    }

    void release(int finger) {
        if (finger >= 0 && finger < MAX_FINGERS) pointerOfFinger[finger] = -1;
    }

    boolean alone(int finger) {
        for (int o = 0; o < MAX_FINGERS; ++o) {
            if (o != finger && pointerOfFinger[o] != -1) return false;
        }
        return true;
    }

    boolean isEmpty() {
        for (int p : pointerOfFinger) {
            if (p != -1) return false;
        }
        return true;
    }

    int nextSwitcherId() {
        switcherPointer = switcherPointer >= 0x7ffffffe ? FIRST_SWITCHER_ID : switcherPointer + 1;
        return switcherPointer;
    }

    void onPrimaryDown(long nanos) {
        cancelPhysical(nanos);
        if (backHeld()) {
            if (backStep > 0) {
                finishBackNow();
            } else {
                cancelActiveBack();
            }
        }
    }

    void cancelPhysical(long nanos) {
        for (int f = 0; f < MAX_FINGERS; ++f) {
            int p = pointerOfFinger[f];
            if (p >= 0 && p < FIRST_SWITCHER_ID) {
                cancelFinger(nanos, f, fingerX[f], fingerY[f]);
                pointerOfFinger[f] = -1;
            }
        }
    }

    void cancelAll(long nanos, boolean flushEndingBack) {
        for (int f = 0; f < MAX_FINGERS; ++f) {
            if (pointerOfFinger[f] < 0) continue;
            cancelFinger(nanos, f, fingerX[f], fingerY[f]);
            pointerOfFinger[f] = -1;
        }
        if (backHeld()) {
            if (backStep == 0) {
                cancelActiveBack();
            } else if (flushEndingBack) {
                finishBackNow();
            }
        }
    }

    void reset() {
        scheduleBackStep(0);
        Arrays.fill(pointerOfFinger, -1);
        backFinger = -1;
        backStep = 0;
        backMode = MODE_NONE;
    }

    boolean backStart(long nanos, float moveX, float y, boolean fromRight) {
        onPrimaryDown(nanos);
        int f = fingerOf(SYNTHETIC, true);
        if (f < 0) return true;
        backFinger = f;
        backStep = 0;
        backMode = fromRight ? MODE_BACK_RIGHT : MODE_BACK_LEFT;
        backX = fromRight ? 1f : 0f;
        backY = clamp01(y);
        backTouch(f, DOWN, backX, backY);
        backMove(moveX, y);
        return true;
    }

    void backMove(float x, float y) {
        if (!backHeld() || backStep != 0 || backMode == MODE_HOME) return;
        backX = clamp01(x);
        backY = clamp01(y);
        backTouch(backFinger, MOVE, backX, backY);
    }

    boolean homeStart(long nanos, float lift) {
        onPrimaryDown(nanos);
        int f = fingerOf(SYNTHETIC, true);
        if (f < 0) return true;
        backFinger = f;
        backStep = 0;
        backMode = MODE_HOME;
        backX = HOME_CENTER_X;
        backY = 1f;
        backTouch(f, DOWN, backX, backY);
        homeMove(Math.max(HOME_START_LIFT, lift));
        return true;
    }

    void homeMove(float lift) {
        if (!backHeld() || backStep != 0 || backMode != MODE_HOME) return;
        float clamped = Math.max(0f, Math.min(HOME_MAX_DRAG_LIFT, lift));
        backX = HOME_CENTER_X;
        backY = 1f - clamped;
        backTouch(backFinger, MOVE, backX, backY);
    }

    void backEnd(boolean commit) {
        if (!backHeld() || backStep != 0) return;
        if (backMode == MODE_HOME) {
            backFromX = backToX = HOME_CENTER_X;
            backFromY = backY;
            if (commit) {
                backToY = Math.max(0.05f, Math.min(backY - HOME_COMMIT_MIN_TRAVEL, HOME_COMMIT_Y));
            } else {
                backToY = 1f;
                if (backFromY >= 0.98f) {
                    completeBack(HOME_CENTER_X, 1f);
                    return;
                }
            }
            backStep = 1;
            scheduleBackStep(HOME_END_STEP_MS);
            return;
        }
        backFromX = backX;
        backToX = backMode == MODE_BACK_RIGHT
                ? (commit ? Math.min(backX, 1f - BACK_COMMIT_X) : 1f)
                : (commit ? Math.max(backX, BACK_COMMIT_X) : 0f);
        backFromY = backToY = backY;
        backStep = 1;
        scheduleBackStep(BACK_END_STEP_MS);
    }

    @Override
    public void run() {
        if (!backHeld() || backStep <= 0) {
            backStep = 0;
            return;
        }
        int steps = backMode == MODE_HOME ? HOME_END_STEPS : BACK_END_STEPS;
        long delay = backMode == MODE_HOME ? HOME_END_STEP_MS : BACK_END_STEP_MS;
        int f = backFinger;
        int step = backStep;
        backX = backFromX + (backToX - backFromX) * step / steps;
        backY = backFromY + (backToY - backFromY) * step / steps;
        if (step >= steps) {
            completeBack(backToX, backToY);
        } else {
            backTouch(f, MOVE, backX, backY);
            backStep = step + 1;
            scheduleBackStep(delay);
        }
    }

    private void cancelActiveBack() {
        scheduleBackStep(0);
        int f = backFinger;
        backFinger = -1;
        backStep = 0;
        backMode = MODE_NONE;
        if (f >= 0 && f < MAX_FINGERS && pointerOfFinger[f] == SYNTHETIC) {
            pointerOfFinger[f] = -1;
            backTouch(f, CANCEL, backX, backY);
        }
    }

    private void finishBackNow() {
        scheduleBackStep(0);
        if (!backHeld() || backStep <= 0) {
            backStep = 0;
            return;
        }
        completeBack(backToX, backToY);
    }

    private void completeBack(float x, float y) {
        scheduleBackStep(0);
        int f = backFinger;
        backStep = 0;
        backFinger = -1;
        backMode = MODE_NONE;
        if (f >= 0 && f < MAX_FINGERS && pointerOfFinger[f] == SYNTHETIC) {
            pointerOfFinger[f] = -1;
            backX = x;
            backY = y;
            backTouch(f, MOVE, backX, backY);
            backTouch(f, UP, backX, backY);
        }
    }

    private boolean backHeld() {
        if (backFinger >= 0 && pointerOfFinger[backFinger] != SYNTHETIC) {
            backFinger = -1;
            backStep = 0;
            backMode = MODE_NONE;
        }
        return backFinger >= 0;
    }

    private static float clamp01(float v) {
        return v < 0f ? 0f : (v > 1f ? 1f : v);
    }
}
