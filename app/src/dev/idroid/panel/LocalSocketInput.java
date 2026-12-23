// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Objects;

final class LocalSocketInput extends FilterInputStream {
    LocalSocketInput(InputStream in) {
        super(Objects.requireNonNull(in));
    }

    @Override
    public int read() throws IOException {
        byte[] one = new byte[1];
        while (true) {
            int n = in.read(one, 0, 1);
            if (n < 0) return -1;
            if (n > 0) return one[0] & 0xff;
        }
    }
}
