// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class NetworkReport {
    static boolean complete(byte[] codes, int n) {
        return n == 3 || (n == 2 && codes[1] != '+') || (n == 1 && codes[0] == 'B');
    }

    static String stages(String codes) {
        if (!codes.matches("[+-](?:[-T]|\\+[+HTS-]?)?")) return null;
        if (codes.length() == 1) return codes + "T?";
        if (codes.length() == 2) return codes + (codes.charAt(1) == '+' ? "T" : "?");
        return codes;
    }
}
