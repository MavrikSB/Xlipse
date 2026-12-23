// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.DataInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class AudioCatchUp {
    private final int sample, frame;
    private final ByteBuffer start, end;

    AudioCatchUp(int rate, int channels, int bits, byte[] buffer) {
        sample = bits / 8;
        frame = channels * sample;
        start = ByteBuffer.allocate(rate / 500 * frame).order(ByteOrder.LITTLE_ENDIAN);
        end = ByteBuffer.wrap(buffer).order(ByteOrder.LITTLE_ENDIAN);
    }

    int readJoin(DataInputStream in, int available, long excess) throws IOException {
        int frames = available / frame;
        int overlap = Math.min(start.capacity() / frame, frames / 2);
        int skip = (int) Math.min(excess / frame, frames - overlap);
        overlap = Math.min(overlap, skip);
        int bytes = overlap * frame;
        in.readFully(start.array(), 0, bytes);
        for (int left = skip * frame - bytes; left > 0;) {
            int drop = Math.min(left, end.capacity());
            in.readFully(end.array(), 0, drop);
            left -= drop;
        }
        in.readFully(end.array(), 0, bytes);
        return bytes;
    }

    void blend(int bytes, boolean fromSilence) {
        int overlap = bytes / frame;
        for (int i = 0; i < overlap; i++) {
            float weight = (i + 1f) / (overlap + 1);
            for (int offset = i * frame; offset < (i + 1) * frame; offset += sample) {
                if (sample == 4) {
                    float a = fromSilence ? 0 : start.getFloat(offset), b = end.getFloat(offset);
                    end.putFloat(offset, a * (1 - weight) + b * weight);
                } else {
                    int a = fromSilence ? 0 : start.getShort(offset), b = end.getShort(offset);
                    end.putShort(offset, (short) Math.round(a + (b - a) * weight));
                }
            }
        }
    }
}
