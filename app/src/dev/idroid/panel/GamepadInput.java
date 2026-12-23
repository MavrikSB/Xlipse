// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;


final class GamepadInput {


    static boolean paddleCandidate(int vendor, int keyboardType, String name) {
        return keyboardType != InputDevice.KEYBOARD_TYPE_ALPHABETIC && vendor != 0x054c
                && !name.regionMatches(true, 0, "DualSense", 0, 9) && !name.regionMatches(true, 0, "DualShock", 0, 9)
                && !(vendor == 0 && name.equalsIgnoreCase("Wireless Controller"));
    }

    static int paddle(int vendor, int product, int code, int scan) {



        if (vendor == 0x045e && (product == 0x02e3 || product == 0x0b00 || product == 0x0b05 || product == 0x0b22)
                && scan >= 0x2c4 && scan <= 0x2c7) return 1 << (20 + scan - 0x2c4);
        switch (scan) {
            case 0x225: return 1 << 20;
            case 0x227: return 1 << 21;
            case 0x224: return 1 << 22;
            case 0x226: return 1 << 23;
        }
        if ((scan >= 0x110 && scan <= 0x117) || (scan >= 0x2c0 && scan <= 0x2c3)) return 0;
        return code >= KeyEvent.KEYCODE_BUTTON_1 && code <= KeyEvent.KEYCODE_BUTTON_4
                ? 1 << (20 + code - KeyEvent.KEYCODE_BUTTON_1) : 0;
    }

    static boolean nintendo(int vendor, int product, String name) {
        return vendor == GamepadPairing.NINTENDO || GamepadPairing.Device.side(vendor, product, name) != 0;
    }




    static void motionAxes(boolean nintendo, float scale, float[] raw, float[] xyz) {
        xyz[0] = (nintendo ? -raw[1] : raw[0]) * scale;
        xyz[1] = (nintendo ? raw[0] : raw[1]) * scale;
        xyz[2] = raw[2] * scale;
    }

    static final int UP = 1 << 12, DOWN = 1 << 13, LEFT = 1 << 14, RIGHT = 1 << 15;

    static int button(int code, int scan, boolean nintendo) {
        if (nintendo) {

            if (code == KeyEvent.KEYCODE_BUTTON_C || code == KeyEvent.KEYCODE_BUTTON_Z || scan == 0x135)
                return 1 << 19;

            if (scan >= 0x220 && scan <= 0x223) return UP << (scan - 0x220);
        }
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A: return 1;
            case KeyEvent.KEYCODE_BUTTON_B: return 1 << 1;
            case KeyEvent.KEYCODE_BUTTON_X: return 1 << 2;
            case KeyEvent.KEYCODE_BUTTON_Y: return 1 << 3;
            case KeyEvent.KEYCODE_BUTTON_L1: return 1 << 4;
            case KeyEvent.KEYCODE_BUTTON_R1: return 1 << 5;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return 1 << 8;
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return 1 << 9;
            case KeyEvent.KEYCODE_DPAD_UP: return UP;
            case KeyEvent.KEYCODE_DPAD_DOWN: return DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT: return LEFT;
            case KeyEvent.KEYCODE_DPAD_RIGHT: return RIGHT;
            case KeyEvent.KEYCODE_BUTTON_START: return 1 << 16;
            case KeyEvent.KEYCODE_BUTTON_SELECT: return 1 << 17;
            case KeyEvent.KEYCODE_BUTTON_MODE: return 1 << 18;
            case KeyEvent.KEYCODE_MEDIA_RECORD: return 1 << 19;
            default: return 0;
        }
    }



    static final class Controls {
        GamepadInput layout;
        int keys, hat;
        boolean l2, r2;
        float lx, ly, rx, ry, lt, rt;

        void clear() {
            keys = hat = 0;
            l2 = r2 = false;
            lx = ly = rx = ry = lt = rt = 0;
        }
    }

    static final class Report {
        int buttons;
        float lx, ly, rx, ry, lt, rt;

        boolean update(Controls first, Controls right) {
            Controls r = right == null ? first : right;

            int mask = first.keys | first.hat;
            if (right != null) {
                int click = right.keys & (1 << 8);
                mask |= right.hat | (right.keys & ~click) | (click << 1);
            }
            boolean xy = right != null && r.layout != null && r.layout.rx == null;
            boolean single = right != null && r.layout != null && r.layout.digitalRight() && !r.layout.digitalLeft();
            float rightX = xy ? r.lx : r.rx, rightY = xy ? r.ly : r.ry;
            float leftTrigger = first.l2 ? 1 : first.lt, rightTrigger = single ? r.lt : r.r2 ? 1 : r.rt;
            if (buttons == mask && lx == first.lx && ly == first.ly && rx == rightX && ry == rightY
                    && lt == leftTrigger && rt == rightTrigger) return false;
            buttons = mask;
            lx = first.lx;
            ly = first.ly;
            rx = rightX;
            ry = rightY;
            lt = leftTrigger;
            rt = rightTrigger;
            return true;
        }
    }



    static boolean keySource(int source, int keyboardType, int code, int scan) {
        int allowed = InputDevice.SOURCE_KEYBOARD | InputDevice.SOURCE_DPAD
                | InputDevice.SOURCE_GAMEPAD | InputDevice.SOURCE_JOYSTICK;
        if ((source & ~allowed) != 0) return false;
        if (keyboardType != InputDevice.KEYBOARD_TYPE_ALPHABETIC) return true;
        if ((source & InputDevice.SOURCE_KEYBOARD) != InputDevice.SOURCE_KEYBOARD
                && source != InputDevice.SOURCE_UNKNOWN) return true;

        if ((scan >= 0x130 && scan <= 0x13e) || (scan >= 0x220 && scan <= 0x223)) return true;
        return code != KeyEvent.KEYCODE_MEDIA_RECORD
                && (code < KeyEvent.KEYCODE_DPAD_UP || code > KeyEvent.KEYCODE_DPAD_RIGHT);
    }

    static boolean motionSource(int source) {
        return source == InputDevice.SOURCE_JOYSTICK;
    }

    static final class Axis {
        final int id;
        private final float min, max, center, flat;

        private Axis(int id, float min, float max, float flat) {
            this.id = id;
            this.min = min;
            this.max = max;
            this.flat = flat;
            center = bipolar() ? 0 : min + (max - min) * 0.5f;
        }

        private boolean bipolar() { return min < 0 && max > 0; }



        private float magnitude(float distance, float extent) {
            if (distance <= flat || extent <= flat) return 0;
            return Math.min(1, (distance - flat) / (extent - flat));
        }

        float stick(float v) {
            if (!Float.isFinite(v)) return 0;
            return v < center ? -magnitude(center - v, center - min) : magnitude(v - center, max - center);
        }

        float trigger(float v) {
            return Float.isFinite(v) ? magnitude(v - min, max - min) : 0;
        }
    }

    static Axis range(int id, float min, float max, float flat) {
        if (!(max > min) || !Float.isFinite(max - min) || flat >= max - min) return null;
        return new Axis(id, min, max, flat > 0 ? flat : 0);
    }

    interface Ranges { Axis get(int id); }

    final Axis x, y, rx, ry, hatX, hatY, lt, rt, brake, gas;

    private static int pair(Axis a, Axis b) {
        if (a == null || b == null) return 0;
        return a.bipolar() && b.bipolar() ? 2 : 1;
    }

    GamepadInput(Ranges ranges) {
        x = ranges.get(MotionEvent.AXIS_X);
        y = ranges.get(MotionEvent.AXIS_Y);
        hatX = ranges.get(MotionEvent.AXIS_HAT_X);
        hatY = ranges.get(MotionEvent.AXIS_HAT_Y);
        lt = ranges.get(MotionEvent.AXIS_LTRIGGER);
        brake = ranges.get(MotionEvent.AXIS_BRAKE);
        rt = ranges.get(MotionEvent.AXIS_RTRIGGER);
        gas = ranges.get(MotionEvent.AXIS_GAS);



        Axis z = ranges.get(MotionEvent.AXIS_Z), rz = ranges.get(MotionEvent.AXIS_RZ);
        Axis a = ranges.get(MotionEvent.AXIS_RX), b = ranges.get(MotionEvent.AXIS_RY);
        int zPair = pair(z, rz), rPair = pair(a, b);
        rx = zPair == 0 && rPair == 0 ? null : zPair >= rPair ? z : a;
        ry = zPair == 0 && rPair == 0 ? null : zPair >= rPair ? rz : b;
    }



    boolean digitalLeft() { return lt == null && brake == null; }
    boolean digitalRight() { return rt == null && gas == null; }
}
