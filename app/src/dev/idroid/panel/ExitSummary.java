// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class ExitSummary {
    
    static final int SIGKILL_STATUS = 128 + 9;
    
    static final int PHANTOM_LIMIT = 32;
    




    static final int PHANTOM_SURVIVOR_FLOOR = 16;

    static int category(String line) {
        if (line == null) return 0;
        if (line.contains("guest breakpoint")) return 1;
        if (line.contains("panic")) return 2;
        if (line.contains("abort")) return 3;
        if (line.contains("exits, status")) return 4;
        return 0;
    }

    





    static boolean likelyPhantomKill(int sdkInt, boolean monitorEnabled, int exitCode, String why,
            int survivingChildren) {
        if (sdkInt < 31 || !monitorEnabled || exitCode != SIGKILL_STATUS) return false;
        if (why != null && !why.startsWith("last log: ")) return false;
        return survivingChildren >= PHANTOM_SURVIVOR_FLOOR && survivingChildren <= PHANTOM_LIMIT;
    }
}
