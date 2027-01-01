// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.nio.charset.StandardCharsets;
import java.util.Arrays;

final class CellularMapping {
    static final int CARRIER_BYTES = 61;
    static final int STATUS_NONE = 0;
    private static final int STATUS_NO_SERVICE = 2, STATUS_CONNECTED = 5;

    private CellularMapping() {}

    static int status(boolean radioOff, boolean callsInService, int type) {
        if (radioOff) return STATUS_NONE;
        return callsInService || type != 0 ? STATUS_CONNECTED : STATUS_NO_SERVICE;
    }

    static int type(int network, int override) {
        if (network == 18) return 0;
        switch (override) {
            case 1: return 6;
            case 2: return 7;
            case 3: return 10;
            case 4: case 5: return 11;
        }
        switch (network) {
            case 1: case 16: return 2;
            case 2: return 3;
            case 4: case 7: return 1;
            case 3: case 5: case 6: case 8: case 9: case 10: case 12: case 14: case 15: case 17:
                return 4;
            case 13: return 6;
            case 20: return 10;
            default: return 0;
        }
    }

    static byte[] carrier(String name) {
        byte[] utf8 = name.trim().getBytes(StandardCharsets.UTF_8);
        int end = Math.min(utf8.length, CARRIER_BYTES - 1);
        while (end < utf8.length && end > 0 && (utf8[end] & 0xc0) == 0x80) end--;
        return Arrays.copyOf(Arrays.copyOf(utf8, end), CARRIER_BYTES);
    }
}
