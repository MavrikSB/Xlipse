// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.util.Locale;

final class ByteSize {
    private ByteSize() { }

    static String bytes(long n) {
        if (n >= 999_500_000L) return String.format(Locale.ROOT, "%.1f GB", n / 1e9);
        if (n >= 999_500L) return String.format(Locale.ROOT, "%.0f MB", n / 1e6);
        return String.format(Locale.ROOT, "%.0f KB", n / 1e3);
    }
}
