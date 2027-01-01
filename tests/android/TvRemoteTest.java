// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.List;

public final class TvRemoteTest {
    private static final class Sample {
        final int phase;
        final float x, y;
        Sample(int phase, float x, float y) { this.phase = phase; this.x = x; this.y = y; }
    }

    private static final class KeyEdge {
        final int key;
        final boolean down;
        KeyEdge(int key, boolean down) { this.key = key; this.down = down; }
    }

    private static void check(int got, int want) {
        if (got != want) throw new AssertionError(got + " instead of " + want);
    }

    private static void checkBool(boolean got, boolean want) {
        if (got != want) throw new AssertionError(got + " instead of " + want);
    }

    private static void checkNear(float got, float want) {
        if (Math.abs(got - want) > 1e-4f) throw new AssertionError(got + " instead of " + want);
    }

    public static void main(String[] args) {
        TvRemote remote = new TvRemote(8, 200f);
        List<Sample> samples = new ArrayList<>();
        List<KeyEdge> keys = new ArrayList<>();
        TvRemote.TouchSink sink = (t, phase, x, y) -> samples.add(new Sample(phase, x, y));
        TvRemote.KeySink keySink = (k, down) -> keys.add(new KeyEdge(k, down));

        check(remote.touch(MotionEvent.ACTION_DOWN, 1, 0, 1, 100, 100, 0, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_SELECT);
        check((int) remote.holdDelayMs(), (int) TvRemote.HOLD_PRESS_MS);
        check(remote.touch(MotionEvent.ACTION_MOVE, 2, 0, 1, 150, 120, 16, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.touch(MotionEvent.ACTION_MOVE, 3, 0, 1, 400, -200, 32, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 4, 0, 1, 400, -200, 48, 500, sink, keySink), 0);
        check(samples.size(), 4);
        check(samples.get(0).phase, TvRemote.DOWN_PHASE);
        checkNear(samples.get(0).x, 0.5f);
        checkNear(samples.get(0).y, 0.5f);
        check(samples.get(1).phase, TvRemote.MOVE_PHASE);
        checkNear(samples.get(1).x, 0.75f);
        checkNear(samples.get(1).y, 0.6f);
        check(samples.get(2).phase, TvRemote.MOVE_PHASE);
        checkNear(samples.get(2).x, 1.0f);
        checkNear(samples.get(2).y, 0.0f);
        check(samples.get(3).phase, TvRemote.UP_PHASE);
        check(keys.size(), 0);

        samples.clear();
        check(remote.touch(MotionEvent.ACTION_DOWN, 10, 0, 1, 50, 50, 0, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_MOVE, 11, 0, 1, 80, 50, 20, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 12, 0, 1, 50, 50, 40, 500, sink, keySink), 0);
        check(samples.get(samples.size() - 1).phase, TvRemote.UP_PHASE);

        samples.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 20, 0, 1, 0, 0, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_CANCEL, 21, 0, 1, 0, 0, 10, 500, sink, keySink);
        check(samples.get(samples.size() - 1).phase, TvRemote.CANCEL_PHASE);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.touch(MotionEvent.ACTION_UP, 22, 0, 1, 0, 0, 50, 500, sink, keySink), 0);
        check(samples.size(), 2);

        samples.clear();
        check(remote.touch(MotionEvent.ACTION_DOWN, 25, 0, 1, 100, 100, 0, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 26, 1, 2, 200, 100, 10, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_ARM_HOME);
        check((int) remote.holdDelayMs(), (int) TvRemote.TWO_FINGER_HOME_MS);
        check(samples.size(), 2);
        check(samples.get(1).phase, TvRemote.CANCEL_PHASE);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 27, 1, 2, 204, 102, 50, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 28, 0, 1, 103, 98, 60, 500, sink, keySink), TvRemote.BACK);

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 29, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 29, 1, 2, 200, 100, 15, 500, sink, keySink);
        check(remote.onHoldTimeout(29, sink, keySink), TvRemote.HOLD_ARM_HOME);
        checkBool(remote.isHoldingKey(), true);
        check(keys.size(), 0);
        check(remote.holdStage(), TvRemote.HOLD_LONG_HOME);
        check((int) remote.holdDelayMs(), (int) TvRemote.HOME_LONG_HOLD_MS);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 29, 1, 2, 200, 100, 600, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.touch(MotionEvent.ACTION_UP, 29, 0, 1, 100, 100, 620, 500, sink, keySink), TvRemote.HOME);
        checkBool(remote.isHoldingKey(), false);
        check(keys.size(), 0);

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 29, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 29, 1, 2, 200, 100, 15, 500, sink, keySink);
        check(remote.onHoldTimeout(29, sink, keySink), TvRemote.HOLD_ARM_HOME);
        check(remote.onHoldTimeout(29, sink, keySink), TvRemote.HOLD_LONG_HOME);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(keys.size(), 1);
        check(keys.get(0).key, TvRemote.HOME);
        checkBool(keys.get(0).down, true);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 29, 1, 2, 200, 100, 1400, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 29, 0, 1, 100, 100, 1420, 500, sink, keySink), 0);
        checkBool(remote.isHoldingKey(), false);
        check(keys.size(), 2);
        check(keys.get(1).key, TvRemote.HOME);
        checkBool(keys.get(1).down, false);

        samples.clear();
        check(remote.touch(MotionEvent.ACTION_DOWN, 30, 0, 1, 100, 100, 0, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 31, 1, 2, 200, 100, 10, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 32, 2, 3, 300, 100, 20, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_LONG_HOME);
        check((int) remote.holdDelayMs(), (int) TvRemote.MULTI_HOME_LONG_MS);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 33, 2, 3, 302, 101, 50, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 34, 1, 2, 202, 99, 60, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 35, 0, 1, 101, 100, 70, 500, sink, keySink), TvRemote.HOME);

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 36, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 37, 1, 2, 200, 100, 10, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 38, 2, 3, 300, 100, 20, 500, sink, keySink);
        check(remote.onHoldTimeout(39, sink, keySink), TvRemote.HOLD_LONG_HOME);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(keys.size(), 1);
        check(keys.get(0).key, TvRemote.HOME);
        checkBool(keys.get(0).down, true);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 40, 2, 3, 300, 100, 1100, 500, sink, keySink), 0);
        check(keys.size(), 1);
        check(remote.touch(MotionEvent.ACTION_UP, 41, 0, 1, 100, 100, 1120, 500, sink, keySink), 0);
        check(keys.size(), 2);
        check(keys.get(1).key, TvRemote.HOME);
        checkBool(keys.get(1).down, false);

        samples.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 42, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 43, 1, 2, 200, 100, 10, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 44, 2, 3, 300, 100, 20, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 45, 3, 4, 400, 100, 30, 500, sink, keySink);
        check(remote.holdStage(), TvRemote.HOLD_LONG_HOME);
        check(remote.touch(MotionEvent.ACTION_UP, 46, 0, 1, 100, 100, 60, 500, sink, keySink), TvRemote.HOME);

        samples.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 47, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 48, 1, 2, 200, 100, 10, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 49, 2, 3, 300, 100, 20, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 49, 3, 4, 400, 100, 25, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 49, 4, 5, 500, 100, 30, 500, sink, keySink);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.touch(MotionEvent.ACTION_UP, 49, 0, 1, 100, 100, 60, 500, sink, keySink), 0);

        for (int end : new int[]{0, 80}) {
            samples.clear();
            remote.touch(MotionEvent.ACTION_DOWN, 50, 0, 1, 0, 0, 0, 500, sink, keySink);
            check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 51, 1, 2, 10, 10, 10, 500, sink, keySink), 0);
            remote.trackPointer(0, 0, 0);
            remote.trackPointer(1, 50, 50);
            check(remote.holdStage(), TvRemote.HOLD_NONE);
            check(remote.touch(MotionEvent.ACTION_POINTER_UP, 52, 1, 2, 50, 50, 100, 500, sink, keySink), 0);
            check(remote.touch(MotionEvent.ACTION_UP, 53, 0, 1, end, 0, 150, 500, sink, keySink), 0);
            check(samples.size(), 2);
            check(samples.get(1).phase, TvRemote.CANCEL_PHASE);
        }

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 60, 0, 1, 12, 12, 0, 500, sink, keySink);
        check(remote.touch(MotionEvent.ACTION_MOVE, 60_500_000L, 0, 1, 12, 6, 50, 500, sink, keySink), 0);
        check(samples.size(), 1);
        check(remote.touch(MotionEvent.ACTION_UP, 61, 0, 1, 12, 4, 120, 500, sink, keySink), TvRemote.SELECT);
        check(samples.size(), 2);
        check(samples.get(1).phase, TvRemote.CANCEL_PHASE);
        checkNear(samples.get(1).x, 0.5f);
        checkNear(samples.get(1).y, 0.5f);
        check(keys.size(), 0);

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 70, 0, 1, 100, 100, 0, 500, sink, keySink);
        check(remote.holdStage(), TvRemote.HOLD_SELECT);
        check(remote.onHoldTimeout(71, sink, keySink), TvRemote.HOLD_SELECT);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(samples.size(), 2);
        check(samples.get(1).phase, TvRemote.CANCEL_PHASE);
        check(keys.size(), 1);
        check(keys.get(0).key, TvRemote.SELECT);
        checkBool(keys.get(0).down, true);
        check(remote.touch(MotionEvent.ACTION_MOVE, 72, 0, 1, 140, 140, 600, 500, sink, keySink), 0);
        check(samples.size(), 2);
        check(remote.touch(MotionEvent.ACTION_UP, 73, 0, 1, 140, 140, 1000, 500, sink, keySink), 0);
        check(keys.size(), 2);
        check(keys.get(1).key, TvRemote.SELECT);
        checkBool(keys.get(1).down, false);

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 80, 0, 1, 100, 100, 0, 500, sink, keySink);
        check(remote.onHoldTimeout(81, sink, keySink), TvRemote.HOLD_SELECT);
        remote.touch(MotionEvent.ACTION_CANCEL, 82, 0, 1, 100, 100, 400, 500, sink, keySink);
        check(keys.size(), 2);
        check(keys.get(1).key, TvRemote.SELECT);
        checkBool(keys.get(1).down, false);

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 90, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 91, 1, 2, 200, 100, 10, 500, sink, keySink);
        check(remote.holdStage(), TvRemote.HOLD_ARM_HOME);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 92, 1, 2, 200, 100, 100, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.onHoldTimeout(93, sink, keySink), TvRemote.HOLD_NONE);
        checkBool(remote.isHoldingKey(), false);
        check(keys.size(), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 94, 0, 1, 100, 100, 1500, 500, sink, keySink), 0);
        check(keys.size(), 0);

        samples.clear();
        keys.clear();
        remote.touch(MotionEvent.ACTION_DOWN, 95, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 96, 1, 2, 200, 100, 10, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 97, 2, 3, 300, 100, 20, 500, sink, keySink);
        check(remote.holdStage(), TvRemote.HOLD_LONG_HOME);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 98, 2, 3, 300, 100, 100, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.onHoldTimeout(99, sink, keySink), TvRemote.HOLD_NONE);
        check(keys.size(), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 100, 0, 1, 100, 100, 1500, 500, sink, keySink), 0);
        check(keys.size(), 0);

        TvRemote.ZoomArbitrator zoomArb = new TvRemote.ZoomArbitrator();
        samples.clear();
        keys.clear();
        float zoomScale = 1f;
        int k;
        k = remote.touch(MotionEvent.ACTION_DOWN, 110, 0, 1, 100, 100, 0, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_DOWN, 1, 100, 100, 0, 0, 110, remote, sink, keySink),
                TvRemote.ZoomArbitrator.IGNORED);
        k = remote.touch(MotionEvent.ACTION_POINTER_DOWN, 111, 1, 2, 200, 100, 10, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_POINTER_DOWN, 2, 100, 100, 200, 100, 111, remote, sink, keySink),
                TvRemote.ZoomArbitrator.PENDING);
        checkBool(zoomArb.tracking, true);
        checkBool(zoomArb.active, false);
        checkNear(zoomArb.downSpan, 100f);
        remote.trackPointer(0, 98, 100);
        remote.trackPointer(1, 202, 100);
        k = remote.touch(MotionEvent.ACTION_MOVE, 112, 0, 2, 98, 100, 25, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_MOVE, 2, 98, 100, 202, 100, 112, remote, sink, keySink),
                TvRemote.ZoomArbitrator.PENDING);
        checkBool(zoomArb.active, false);
        remote.trackPointer(0, 84, 100);
        remote.trackPointer(1, 216, 100);
        k = remote.touch(MotionEvent.ACTION_MOVE, 113, 0, 2, 84, 100, 45, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_MOVE, 2, 84, 100, 216, 100, 113, remote, sink, keySink),
                TvRemote.ZoomArbitrator.ACTIVE);
        checkBool(zoomArb.active, true);
        zoomScale = zoomScale * 132f / zoomArb.downSpan;
        checkNear(zoomScale, 1.32f);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.onHoldTimeout(114, sink, keySink), TvRemote.HOLD_NONE);
        k = remote.touch(MotionEvent.ACTION_POINTER_UP, 115, 1, 2, 216, 100, 80, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_POINTER_UP, 2, 84, 100, 216, 100, 115, remote, sink, keySink),
                TvRemote.ZoomArbitrator.RESET_SPAN);
        k = remote.touch(MotionEvent.ACTION_UP, 116, 0, 1, 84, 100, 100, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_UP, 1, 84, 100, 0, 0, 116, remote, sink, keySink),
                TvRemote.ZoomArbitrator.ACTIVE);
        checkBool(zoomArb.tracking, false);
        checkBool(zoomArb.active, false);
        check(keys.size(), 0);

        k = remote.touch(MotionEvent.ACTION_DOWN, 117, 0, 1, 100, 100, 0, 500, sink, keySink);
        check(k, 0);
        zoomArb.onTouch(MotionEvent.ACTION_DOWN, 1, 100, 100, 0, 0, 117, remote, sink, keySink);
        k = remote.touch(MotionEvent.ACTION_POINTER_DOWN, 118, 1, 2, 200, 100, 10, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_POINTER_DOWN, 2, 100, 100, 200, 100, 118, remote, sink, keySink),
                TvRemote.ZoomArbitrator.PENDING);
        remote.trackPointer(0, 124, 100);
        remote.trackPointer(1, 224, 100);
        k = remote.touch(MotionEvent.ACTION_MOVE, 119, 0, 2, 124, 100, 40, 500, sink, keySink);
        check(k, 0);
        check(zoomArb.onTouch(MotionEvent.ACTION_MOVE, 2, 124, 100, 224, 100, 119, remote, sink, keySink),
                TvRemote.ZoomArbitrator.ACTIVE);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 120, 1, 2, 224, 100, 70, 500, sink, keySink), 0);
        zoomArb.onTouch(MotionEvent.ACTION_POINTER_UP, 2, 124, 100, 224, 100, 120, remote, sink, keySink);
        check(remote.touch(MotionEvent.ACTION_UP, 121, 0, 1, 124, 100, 90, 500, sink, keySink), 0);
        zoomArb.onTouch(MotionEvent.ACTION_UP, 1, 124, 100, 0, 0, 121, remote, sink, keySink);
        check(keys.size(), 0);

        remote.touch(MotionEvent.ACTION_DOWN, 122, 0, 1, 100, 100, 0, 500, sink, keySink);
        zoomArb.onTouch(MotionEvent.ACTION_DOWN, 1, 100, 100, 0, 0, 122, remote, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 123, 1, 2, 200, 100, 10, 500, sink, keySink);
        check(zoomArb.onTouch(MotionEvent.ACTION_POINTER_DOWN, 2, 100, 100, 200, 100, 123, remote, sink, keySink),
                TvRemote.ZoomArbitrator.PENDING);
        remote.touch(MotionEvent.ACTION_POINTER_UP, 124, 1, 2, 200, 100, 50, 500, sink, keySink);
        check(zoomArb.onTouch(MotionEvent.ACTION_POINTER_UP, 2, 100, 100, 200, 100, 124, remote, sink, keySink),
                TvRemote.ZoomArbitrator.IGNORED);
        checkBool(zoomArb.tracking, false);
        check(remote.touch(MotionEvent.ACTION_UP, 125, 0, 1, 100, 100, 70, 500, sink, keySink), TvRemote.BACK);

        remote.touch(MotionEvent.ACTION_DOWN, 126, 0, 1, 100, 100, 0, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 127, 1, 2, 200, 100, 10, 500, sink, keySink);
        check(zoomArb.onTouch(MotionEvent.ACTION_POINTER_DOWN, 2, 100, 100, 200, 100, 127, remote, sink, keySink),
                TvRemote.ZoomArbitrator.PENDING);
        remote.touch(MotionEvent.ACTION_POINTER_DOWN, 128, 2, 3, 300, 100, 20, 500, sink, keySink);
        check(zoomArb.onTouch(MotionEvent.ACTION_POINTER_DOWN, 3, 100, 100, 200, 100, 128, remote, sink, keySink),
                TvRemote.ZoomArbitrator.IGNORED);
        checkBool(zoomArb.tracking, false);
        remote.touch(MotionEvent.ACTION_POINTER_UP, 129, 2, 3, 300, 100, 50, 500, sink, keySink);
        remote.touch(MotionEvent.ACTION_POINTER_UP, 130, 1, 2, 200, 100, 60, 500, sink, keySink);
        check(remote.touch(MotionEvent.ACTION_UP, 131, 0, 1, 100, 100, 80, 500, sink, keySink), TvRemote.HOME);

        check(remote.touch(MotionEvent.ACTION_DOWN, 132, 0, 1, 50, 50, 0, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 133, 0, 1, 50, 50, 50, 500, sink, keySink), TvRemote.SELECT);

        TvRemote.PhysicalKeys phys = new TvRemote.PhysicalKeys();
        keys.clear();
        checkBool(phys.onKey(1, KeyEvent.KEYCODE_ENTER, KeyEvent.ACTION_DOWN, 0, true, keySink), true);
        checkBool(phys.onKey(1, KeyEvent.KEYCODE_ENTER, KeyEvent.ACTION_DOWN, 1, true, keySink), true);
        check(keys.size(), 1);
        check(keys.get(0).key, TvRemote.SELECT);
        checkBool(keys.get(0).down, true);
        checkBool(phys.onKey(1, KeyEvent.KEYCODE_ENTER, KeyEvent.ACTION_UP, 0, false, keySink), true);
        check(keys.size(), 2);
        checkBool(keys.get(1).down, false);

        keys.clear();
        phys.onKey(1, KeyEvent.KEYCODE_DPAD_RIGHT, KeyEvent.ACTION_DOWN, 0, true, keySink);
        phys.onKey(2, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.ACTION_DOWN, 0, true, keySink);
        check(keys.size(), 2);
        phys.releaseDevice(1, keySink);
        check(keys.size(), 3);
        check(keys.get(2).key, 0x7004f);
        checkBool(keys.get(2).down, false);
        phys.releaseAll(keySink);
        check(keys.size(), 4);
        check(keys.get(3).key, 0x70050);
        checkBool(keys.get(3).down, false);
        keys.clear();
        phys.onKey(3, KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.ACTION_DOWN, 0, true, keySink);
        phys.onKey(3, KeyEvent.KEYCODE_ENTER, KeyEvent.ACTION_DOWN, 0, true, keySink);
        check(keys.size(), 1);
        phys.releaseDevice(3, keySink);
        check(keys.size(), 2);
        check(keys.get(1).key, TvRemote.SELECT);
        checkBool(keys.get(1).down, false);
        keys.clear();
        phys.onKey(1, KeyEvent.KEYCODE_MOVE_HOME, KeyEvent.ACTION_DOWN, 0, true, keySink);
        phys.clear();
        phys.releaseAll(keySink);
        check(keys.size(), 1);

        check(TvRemote.key(KeyEvent.KEYCODE_DPAD_RIGHT), 0x7004f);
        check(TvRemote.key(KeyEvent.KEYCODE_DPAD_LEFT), 0x70050);
        check(TvRemote.key(KeyEvent.KEYCODE_DPAD_DOWN), 0x70051);
        check(TvRemote.key(KeyEvent.KEYCODE_DPAD_UP), 0x70052);
        check(TvRemote.key(KeyEvent.KEYCODE_ESCAPE), 0x70029);
        check(TvRemote.key(KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE), 0xc00cd);
        check(TvRemote.key(KeyEvent.KEYCODE_VOLUME_UP), 0);
        samples.clear();
        keys.clear();
        check(remote.touch(MotionEvent.ACTION_DOWN, 200, 0, 1, 100, 100, 0, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_MOVE, 201, 0, 1, 116, 100, 20, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(samples.size(), 2);
        check(samples.get(1).phase, TvRemote.MOVE_PHASE);
        check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 202, 1, 2, 220, 100, 40, 500, sink, keySink), 0);
        check(samples.get(2).phase, TvRemote.CANCEL_PHASE);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 203, 1, 2, 220, 100, 80, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 204, 0, 1, 116, 100, 100, 500, sink, keySink), 0);
        check(keys.size(), 0);

        samples.clear();
        keys.clear();
        check(remote.touch(MotionEvent.ACTION_DOWN, 210, 0, 1, 100, 100, 0, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_MOVE, 211, 0, 1, 130, 100, 20, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 212, 1, 2, 220, 100, 40, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 213, 2, 3, 320, 100, 50, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_NONE);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 214, 2, 3, 320, 100, 80, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 215, 1, 2, 220, 100, 90, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 216, 0, 1, 130, 100, 110, 500, sink, keySink), 0);
        check(keys.size(), 0);

        samples.clear();
        check(remote.touch(MotionEvent.ACTION_DOWN, 220, 0, 1, 100, 100, 0, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_MOVE, 221, 0, 1, 104, 100, 10, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_POINTER_DOWN, 222, 1, 2, 200, 100, 20, 500, sink, keySink), 0);
        check(remote.holdStage(), TvRemote.HOLD_ARM_HOME);
        check(remote.touch(MotionEvent.ACTION_POINTER_UP, 223, 1, 2, 200, 100, 50, 500, sink, keySink), 0);
        check(remote.touch(MotionEvent.ACTION_UP, 224, 0, 1, 104, 100, 70, 500, sink, keySink), TvRemote.BACK);

        System.out.println("TV remote: OK");
    }
}
