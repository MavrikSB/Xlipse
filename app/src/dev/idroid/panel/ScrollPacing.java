// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class ScrollPacing {
    static final long STOPPED_MS = 40;

    private float startX, startY;
    private int slop;
    private long lastMoveAt;
    private boolean dragging;

    void down(float x, float y, int touchSlop) {
        startX = x;
        startY = y;
        slop = touchSlop;
        lastMoveAt = -1;
        dragging = false;
    }

    boolean move(float x, float y, long at) {
        lastMoveAt = at;
        if (!dragging) dragging = Math.hypot(x - startX, y - startY) > slop;
        return dragging;
    }

    boolean fling(float x, float y, long at, double speed, int minimumSpeed) {
        return lastMoveAt >= 0 && at - lastMoveAt <= STOPPED_MS && speed >= minimumSpeed
                && Math.hypot(x - startX, y - startY) > slop;
    }

    static long dragWaitNanos(int guestHz, float screenHz) {
        return guestHz >= 90 && Math.abs(screenHz - guestHz) < 1 ? Math.round(1e9 / screenHz) : 0;
    }


    static long retouchPeriodNanos(int guestHz, float screenHz) {
        return guestHz == 120 ? dragWaitNanos(guestHz, screenHz) : 0;
    }
}
