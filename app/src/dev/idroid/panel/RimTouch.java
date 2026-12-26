// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

abstract class RimTouch implements Runnable {
    static final long HOLD_MS = 150;

    private int finger = -1;
    private long at;
    private float x, y, edge, slop;

    abstract void down(int finger, long nanos, float x, float y);

    abstract void delay(boolean start);

    void begin(int f, long nanos, float x, float y, float rimY, float slop, boolean alone) {
        others();
        if (rimY == y || !alone) {
            down(f, nanos, x, y);
            return;
        }
        finger = f;
        at = nanos;
        this.x = x;
        this.y = y;
        edge = rimY;
        this.slop = slop;
        delay(true);
    }

    boolean move(int f, float x, float y) {
        if (f != finger) return true;
        float dx = x - this.x, dy = y - this.y;
        if (dx * dx + dy * dy <= slop * slop) return false;
        release(edge, true);
        return true;
    }

    void up(int f) {
        if (f == finger) release(y, true);
    }

    boolean cancel(int f) {
        if (f != finger) return false;
        finger = -1;
        delay(false);
        return true;
    }

    void reset() {
        finger = -1;
        delay(false);
    }

    void others() {
        if (finger >= 0) release(y, true);
    }

    @Override public void run() {
        if (finger >= 0) release(y, false);
    }

    private void release(float atY, boolean stopTimer) {
        int f = finger;
        finger = -1;
        if (stopTimer) delay(false);
        down(f, at, x, atY);
    }
}
