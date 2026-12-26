// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

enum PhantomGuide {
    NOTHING,
    BOTH_STEPS,
    TURN_SWITCH_ON,
    COMPUTER;

    private static final int FIRST_WITH_SWITCH = 33;

    static PhantomGuide of(boolean limited, boolean developerOptions, int sdk) {
        if (!limited) return NOTHING;
        if (computerOnly(sdk)) return COMPUTER;
        return developerOptions ? TURN_SWITCH_ON : BOTH_STEPS;
    }

    static boolean computerOnly(int sdk) {
        return sdk < FIRST_WITH_SWITCH;
    }

    boolean takesWord() {
        return this == COMPUTER;
    }

    boolean steps() {
        return this == BOTH_STEPS || this == TURN_SWITCH_ON;
    }

    boolean showStep1() {
        return this == BOTH_STEPS;
    }

    boolean showStep2() {
        return steps();
    }

    boolean commands(boolean asked) {
        return this == COMPUTER || steps() && asked;
    }
}
