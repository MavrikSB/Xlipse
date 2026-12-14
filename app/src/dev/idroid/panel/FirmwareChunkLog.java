// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;

final class FirmwareChunkLog {
    static FileOutputStream append(File list) throws IOException {
        try (RandomAccessFile log = new RandomAccessFile(list, "rw")) {
            long end = log.length();
            while (end > 0) {
                log.seek(end - 1);
                if (log.read() == '\n') break;
                end--;
            }
            if (end != log.length()) {
                log.setLength(end);
                log.getFD().sync();
            }
        }
        return new FileOutputStream(list, true);
    }
}
