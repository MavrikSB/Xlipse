// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class ExternalTouch {
    static final int MAX_FINGERS = 5;
    static final int DOWN = 0, MOVE = 1, UP = 2, CANCEL = 3;

    interface Sink {
        void touch(long timeNs, int finger, int phase, float x, float y);
    }

    private final int[] pointerOfFinger = new int[MAX_FINGERS];
    private final float[] fingerX = new float[MAX_FINGERS];
    private final float[] fingerY = new float[MAX_FINGERS];

    ExternalTouch() {
        for (int f = 0; f < MAX_FINGERS; ++f) pointerOfFinger[f] = -1;
    }

    void primaryDown(long timeNs, int pointerId, float x, float y, Sink sink) {
        cancelAll(timeNs, sink);
        down(timeNs, pointerId, x, y, sink);
    }

    void down(long timeNs, int pointerId, float x, float y, Sink sink) {
        if (!Float.isFinite(x) || !Float.isFinite(y)) return;
        if (pointerOfFingerFor(pointerId) >= 0) return;
        int f = freeFinger();
        if (f < 0) return;
        pointerOfFinger[f] = pointerId;
        fingerX[f] = clamp01(x);
        fingerY[f] = clamp01(y);
        sink.touch(timeNs, f, DOWN, fingerX[f], fingerY[f]);
    }

    void move(long timeNs, int pointerId, float x, float y, Sink sink) {
        int f = pointerOfFingerFor(pointerId);
        if (f < 0) return;
        if (!Float.isFinite(x) || !Float.isFinite(y)) return;
        fingerX[f] = clamp01(x);
        fingerY[f] = clamp01(y);
        sink.touch(timeNs, f, MOVE, fingerX[f], fingerY[f]);
    }

    void up(long timeNs, int pointerId, float x, float y, boolean canceled, Sink sink) {
        int f = pointerOfFingerFor(pointerId);
        if (f < 0) return;
        if (Float.isFinite(x) && Float.isFinite(y)) {
            fingerX[f] = clamp01(x);
            fingerY[f] = clamp01(y);
        }
        sink.touch(timeNs, f, canceled ? CANCEL : UP, fingerX[f], fingerY[f]);
        pointerOfFinger[f] = -1;
    }

    void cancelAll(long timeNs, Sink sink) {
        for (int f = 0; f < MAX_FINGERS; ++f) {
            if (pointerOfFinger[f] < 0) continue;
            sink.touch(timeNs, f, CANCEL, fingerX[f], fingerY[f]);
            pointerOfFinger[f] = -1;
        }
    }

    void reset() {
        for (int f = 0; f < MAX_FINGERS; ++f) pointerOfFinger[f] = -1;
    }

    boolean isEmpty() {
        for (int p : pointerOfFinger) {
            if (p >= 0) return false;
        }
        return true;
    }

    boolean active(int pointerId) {
        return pointerOfFingerFor(pointerId) >= 0;
    }

    int fingerOf(int pointerId) {
        return pointerOfFingerFor(pointerId);
    }

    private int pointerOfFingerFor(int pointerId) {
        for (int f = 0; f < MAX_FINGERS; ++f) {
            if (pointerOfFinger[f] == pointerId) return f;
        }
        return -1;
    }

    private int freeFinger() {
        for (int f = 0; f < MAX_FINGERS; ++f) {
            if (pointerOfFinger[f] < 0) return f;
        }
        return -1;
    }

    private static float clamp01(float value) {
        return value < 0f ? 0f : value > 1f ? 1f : value;
    }
}
