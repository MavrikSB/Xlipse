// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;

final class LogTail {
    private LogTail() { }

    static byte[] read(File log, int tail) throws IOException {
        try (RandomAccessFile f = new RandomAccessFile(log, "r")) {
            long length = f.length();
            long from = Math.max(0, length - tail);
            f.seek(from);
            byte[] bytes = new byte[(int) (length - from)];
            f.readFully(bytes);
            return bytes;
        }
    }
}
