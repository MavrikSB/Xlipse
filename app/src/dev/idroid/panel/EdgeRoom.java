// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class EdgeRoom {
    private EdgeRoom() {}

    static int top(int statusBar, int slop) {
        if (statusBar <= 0) return 0;
        return statusBar + Math.max(0, slop);
    }

    static int bottom(int mandatory, int system, int fallback) {
        if (mandatory > 0) return mandatory;
        if (system > 0) return system;
        return Math.max(0, fallback);
    }
}
