// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class BatteryPrompt {
    static final class LaunchDecision {
        final boolean showPrompt;
        final boolean clearDismissed;

        LaunchDecision(boolean showPrompt, boolean clearDismissed) {
            this.showPrompt = showPrompt;
            this.clearDismissed = clearDismissed;
        }
    }

    private BatteryPrompt() { }

    static boolean confirmSetupSkip(boolean unrestricted) {
        return !unrestricted;
    }

    static boolean showSettingsBanner(boolean unrestricted) {
        return !unrestricted;
    }

    static LaunchDecision onLaunch(boolean unrestricted, boolean dismissed,
            boolean setupByScript, boolean companion) {
        if (unrestricted) {
            return new LaunchDecision(false, dismissed);
        }
        if (setupByScript || companion || dismissed) {
            return new LaunchDecision(false, false);
        }
        return new LaunchDecision(true, false);
    }
}
