// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;

final class NetworkSummary {
    private NetworkSummary() { }

    static String ipv4(File file) {
        try {
            if (!file.isFile()) return "unavailable";
            try (RandomAccessFile in = new RandomAccessFile(file, "r")) {
                long bytes = in.length();
                if (bytes == 0) return "no IPv4 records";
                if (bytes % 16 != 0) return "invalid record";
                in.seek(8);
                int gateway = in.readInt();
                int hasDefault = in.readInt();
                if (hasDefault == 0 && gateway == 0) return "none";
                if (hasDefault != 1) return "invalid record";
                return gateway == 0 ? "direct" : "via gateway";
            }
        } catch (IOException | SecurityException e) {
            return "unavailable";
        }
    }
}
