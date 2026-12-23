// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;







final class FirmwareConnections {

    static final String KEY = "firmware-connections";
    static final int DEFAULT = 6;
    static final int[] CHOICES = {1, 2, 4, 6, 8};

    private FirmwareConnections() { }


    static int sanitize(int value) {
        for (int choice : CHOICES) if (choice == value) return value;
        return DEFAULT;
    }
}
