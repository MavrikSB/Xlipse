// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class PenState {
    enum Target { PENCIL, MOUSE, NONE }

    enum Tip { DOWN, MOVE, UP, CANCEL, OTHER_DOWN, OTHER_UP }

    enum Click { PENCIL_TAP, RIGHT_CLICK, NOTHING }

    static final long CLICK_MS = 600;
    static final int LEFT = 1, RIGHT = 2;

    final Target target;
    private long buttonDownAt = -1;
    private boolean buttonTouched;
    private int rightId = -1;

    PenState(Target target) {
        this.target = target;
    }

    boolean pencil() {
        return target == Target.PENCIL;
    }

    boolean mouse() {
        return target == Target.MOUSE;
    }

    boolean button(long timeMs, boolean down, boolean touching) {
        if (target == Target.NONE) return false;
        if (down && buttonDownAt < 0) {
            buttonDownAt = timeMs;
            buttonTouched = touching;
        } else if (down) {
            buttonTouched |= touching;
        } else if (buttonDownAt >= 0) {
            boolean click = !buttonTouched && !touching && timeMs - buttonDownAt <= CLICK_MS;
            buttonDownAt = -1;
            return click;
        }
        return false;
    }

    Click click() {
        switch (target) {
            case PENCIL: return Click.PENCIL_TAP;
            case MOUSE: return Click.RIGHT_CLICK;
            default: return Click.NOTHING;
        }
    }

    boolean strokeBegins(int id, boolean buttonHeld) {
        if (target != Target.MOUSE || !buttonHeld || rightId >= 0) return false;
        rightId = id;
        return true;
    }

    boolean rightStroke(int id) {
        return rightId >= 0 && id == rightId;
    }

    int strokeButtons(int id) {
        return rightStroke(id) ? RIGHT : LEFT;
    }

    boolean strokeEnds(int id) {
        if (!rightStroke(id)) return false;
        rightId = -1;
        return true;
    }

    int tip(Tip tip, int id, boolean buttonHeld) {
        switch (tip) {
            case DOWN:
                strokeBegins(id, buttonHeld);
                return strokeButtons(id);
            case MOVE:
            case OTHER_DOWN:
            case OTHER_UP:
                return strokeButtons(id);
            default:
                strokeEnds(id);
                return 0;
        }
    }

    boolean cancelStroke() {
        boolean held = rightId >= 0;
        rightId = -1;
        return held;
    }

    boolean reset() {
        boolean held = cancelStroke();
        buttonDownAt = -1;
        return held;
    }
}
