// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;


abstract class VolumeKeys implements Runnable {
    static final int CHORD_MS = 150;

    static final int POWER = 0x30, VOLUME_UP = 0xE9, VOLUME_DOWN = 0xEA;

    abstract void delay(boolean start);
    abstract void key(int usage, boolean down);
    abstract void pair(int first, boolean firstDown, int second, boolean secondDown);

    private enum State { IDLE, PENDING, VOLUME, SCREENSHOT, DRAIN }
    private State state = State.IDLE;
    private boolean upHeld, downHeld;

    void handle(boolean up, boolean down, boolean canceled, boolean defer) {
        if ((up ? upHeld : downHeld) == down) return;
        if (up) upHeld = down; else downHeld = down;
        if (state == State.DRAIN) {
            if (!upHeld && !downHeld) state = State.IDLE;
            return;
        }
        if (state == State.PENDING) delay(false);
        if (!down) {
            if (state == State.PENDING && !canceled) {
                int usage = up ? VOLUME_UP : VOLUME_DOWN;
                pair(usage, true, usage, false);
            } else {
                release(up);
            }
            state = upHeld || downHeld ? State.DRAIN : State.IDLE;
        } else if (upHeld && downHeld) {


            if (state == State.VOLUME && !up) {
                key(POWER, true);
            } else {
                if (state == State.VOLUME) key(VOLUME_DOWN, false);
                pair(POWER, true, VOLUME_UP, true);
            }
            state = State.SCREENSHOT;
        } else {

            state = State.PENDING;
            if (defer) delay(true); else run();
        }
    }

    @Override public void run() {
        if (state != State.PENDING) return;
        state = State.VOLUME;
        key(upHeld ? VOLUME_UP : VOLUME_DOWN, true);
    }

    private void release(boolean up) {
        if (state == State.SCREENSHOT) pair(VOLUME_UP, false, POWER, false);
        if (state == State.VOLUME) key(up ? VOLUME_UP : VOLUME_DOWN, false);
    }

    void cancel() {
        if (state == State.PENDING) delay(false);
        release(upHeld);
        upHeld = downHeld = false;
        state = State.IDLE;
    }
}
