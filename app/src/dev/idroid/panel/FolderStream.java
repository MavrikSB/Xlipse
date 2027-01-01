// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.function.BooleanSupplier;

final class FolderStream {
    private static final int MAX_EMPTY_READS = 16;

    static void write(InputStream source, DataOutputStream out, BooleanSupplier allowed)
            throws IOException {
        byte[] buffer = new byte[65536];
        int emptyReads = 0;
        for (;;) {
            int n = source.read(buffer);
            if (!allowed.getAsBoolean()) throw new IOException("revoked");
            if (n == -1) {
                out.writeInt(0);
                return;
            }
            if (n == 0) {
                if (++emptyReads >= MAX_EMPTY_READS) throw new IOException("No progress reading shared file");
                continue;
            }
            emptyReads = 0;
            out.writeInt(n);
            out.write(buffer, 0, n);
        }
    }
}
