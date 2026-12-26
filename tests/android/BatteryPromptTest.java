// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

public final class BatteryPromptTest {
    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    public static void main(String[] args) {
        check(BatteryPrompt.confirmSetupSkip(false), "restricted setup step asks for confirmation");
        check(!BatteryPrompt.confirmSetupSkip(true), "unrestricted setup step advances without confirmation");

        check(BatteryPrompt.showSettingsBanner(false), "restricted state shows settings banner");
        check(!BatteryPrompt.showSettingsBanner(true), "unrestricted state hides settings banner");

        BatteryPrompt.LaunchDecision d = BatteryPrompt.onLaunch(false, false, false, false);
        check(d.showPrompt && !d.clearDismissed, "restricted normal launch shows prompt");

        d = BatteryPrompt.onLaunch(false, true, false, false);
        check(!d.showPrompt && !d.clearDismissed, "dismissed restricted launch stays quiet");

        d = BatteryPrompt.onLaunch(true, true, false, false);
        check(!d.showPrompt && d.clearDismissed, "unrestricted clears prior dismissal");

        d = BatteryPrompt.onLaunch(true, false, false, false);
        check(!d.showPrompt && !d.clearDismissed, "unrestricted without dismissal is a no-op");

        d = BatteryPrompt.onLaunch(false, false, true, false);
        check(!d.showPrompt && !d.clearDismissed, "setup-by-script suppresses launch prompt");

        d = BatteryPrompt.onLaunch(false, false, false, true);
        check(!d.showPrompt && !d.clearDismissed, "companion watch suppresses launch prompt");

        d = BatteryPrompt.onLaunch(true, true, true, true);
        check(!d.showPrompt && d.clearDismissed, "unrestricted always clears old dismissal");
    }
}
