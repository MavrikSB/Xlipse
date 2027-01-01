// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class PenState {
    enum Target { PENCIL, MOUSE, NONE }

    enum Tip { DOWN, MOVE, UP, CANCEL, OTHER_DOWN, OTHER_UP }

    enum Click { PENCIL_TAP, RIGHT_CLICK, NOTHING }

    static final long CLICK_MS = 600;
    static final long TAP_DEBOUNCE_MS = 150;
    static final int LEFT = 1, RIGHT = 2;

    private static final class ButtonPress {
        long downAt = -1;
        boolean touched;

        boolean active() {
            return downAt >= 0;
        }

        void noteTouch() {
            if (downAt >= 0) touched = true;
        }

        void cancel() {
            downAt = -1;
            touched = false;
        }

        boolean sample(long timeMs, boolean down, boolean touching) {
            if (down && downAt < 0) {
                downAt = timeMs;
                touched = touching;
            } else if (down) {
                touched |= touching;
            } else if (downAt >= 0) {
                boolean click = !touched && !touching && timeMs - downAt <= CLICK_MS;
                cancel();
                return click;
            }
            return false;
        }
    }

    final Target target;
    private final ButtonPress motionButton = new ButtonPress();
    private final ButtonPress keyButton = new ButtonPress();
    private final ButtonPress broadcastButton = new ButtonPress();
    private long lastTapAt = -1;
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

    void noteTipContact() {
        motionButton.noteTouch();
        keyButton.noteTouch();
        broadcastButton.noteTouch();
    }

    boolean button(long timeMs, boolean down, boolean touching) {
        if (target == Target.NONE) return false;
        if (touching) {
            keyButton.noteTouch();
            broadcastButton.noteTouch();
        }
        return motionButton.sample(timeMs, down, touching);
    }

    boolean keyButton(long timeMs, boolean down, boolean touching) {
        if (target != Target.PENCIL) return false;
        if (touching) {
            motionButton.noteTouch();
            broadcastButton.noteTouch();
        }
        return keyButton.sample(timeMs, down, touching);
    }

    void cancelKeyButton() {
        keyButton.cancel();
    }

    boolean broadcastClick(long timeMs, boolean doubleClick, String actionExtra, boolean touching) {
        if (target != Target.PENCIL) return false;
        if (touching) noteTipContact();
        if (doubleClick) {
            return !touching;
        }
        if ("down".equalsIgnoreCase(actionExtra)) {
            return broadcastButton.sample(timeMs, true, touching);
        }
        if ("up".equalsIgnoreCase(actionExtra)) {
            if (broadcastButton.active()) {
                return broadcastButton.sample(timeMs, false, touching);
            }
            return !touching;
        }
        return actionExtra == null && !touching;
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

    boolean allowTap(long timeMs) {
        if (target != Target.PENCIL) return false;
        if (lastTapAt >= 0) {
            long delta = timeMs - lastTapAt;
            if (delta < 0 || delta < TAP_DEBOUNCE_MS) return false;
        }
        lastTapAt = timeMs;
        return true;
    }

    void cancelButton() {
        motionButton.cancel();
    }

    boolean cancelStroke() {
        boolean held = rightId >= 0;
        rightId = -1;
        return held;
    }

    boolean reset() {
        boolean held = cancelStroke();
        motionButton.cancel();
        keyButton.cancel();
        broadcastButton.cancel();
        return held;
    }
}
