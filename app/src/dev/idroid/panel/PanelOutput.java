// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;


final class PanelOutput {
    private static final int TIME = 0x4D544449;
    private static final int MAX_SAMPLE = 80;

    static final class Batch {
        private final ByteBuffer data = ByteBuffer.allocate(1024).order(ByteOrder.LITTLE_ENDIAN);
        private int records;
        private PanelOutbox.Text text = PanelOutbox.Text.NONE;
        private Batch next;

        void writeTo(OutputStream out) throws IOException {
            out.write(data.array(), 0, data.position());
        }
    }

    private Batch first, last;

    private final Batch[] free = new Batch[2];
    private int available;
    private int records;
    private int textPending;
    private long sampleTime;
    private int motion = -1;

    void mouse(long nanos, int magic, int slot, int buttons, float dx, float dy, float sx, float sy) {


        boolean travel = sx == 0 && sy == 0 && (dx != 0 || dy != 0);
        if (travel && records >= 64 && motion >= 0 && last != null) {
            ByteBuffer b = last.data;
            if (b.getInt(motion + 4) == slot && b.getInt(motion + 8) == buttons) {
                b.putLong(motion - 16, nanos);
                b.putFloat(motion + 12, b.getFloat(motion + 12) + dx);
                b.putFloat(motion + 16, b.getFloat(motion + 16) + dy);
                sampleTime = nanos;
                return;
            }
        }
        boolean stamped = nanos != sampleTime;
        ByteBuffer b = sample(nanos, magic);
        if (travel && stamped) motion = b.position() - 4;
        b.putInt(slot).putInt(buttons).putFloat(dx).putFloat(dy).putFloat(sx).putFloat(sy).putInt(0);
    }


    int size() { return records; }


    void requireTime() { sampleTime = Long.MIN_VALUE; }

    void add(byte[] packet) {
        reserve(packet.length).put(packet);
    }





    void text(byte[] payload, boolean chord) {
        Batch batch = append();
        batch.text = chord ? PanelOutbox.Text.CHORD : PanelOutbox.Text.KEY;
        batch.data.put(payload);
        ++batch.records;
        ++records;
        ++textPending;
        motion = -1;
    }

    int textPending() { return textPending; }

    PanelOutbox.Text nextText() { return first == null ? PanelOutbox.Text.NONE : first.text; }


    void cancelText() {
        if (textPending == 0) return;
        Batch kept = null;
        for (Batch b = first; b != null;) {
            Batch next = b.next;
            if (b.text == PanelOutbox.Text.NONE) {
                kept = b;
            } else {
                if (kept == null) first = next;
                else kept.next = next;
                records -= b.records;
                b.next = null;
                recycle(b);
            }
            b = next;
        }
        last = kept;
        textPending = 0;
    }


    ByteBuffer sample(long nanos, int magic) {
        if (nanos != sampleTime) time(nanos);
        return packet(magic);
    }

    ByteBuffer packet(int magic) {
        return reserve(MAX_SAMPLE).putInt(magic);
    }

    private void time(long nanos) {

        reserve(20 + MAX_SAMPLE).putInt(TIME).putLong(nanos).putLong(0);
        sampleTime = nanos;
    }

    private ByteBuffer reserve(int bytes) {
        motion = -1;
        if (last == null || last.text != PanelOutbox.Text.NONE || last.data.remaining() < bytes) append();
        ++records;
        ++last.records;
        return last.data;
    }

    private Batch append() {
        Batch batch;
        if (available == 0) {
            batch = new Batch();
        } else {
            batch = free[--available];
            free[available] = null;
        }
        if (last == null) first = batch;
        else last.next = batch;
        last = batch;
        return batch;
    }

    Batch removeFirst() {
        Batch batch = first;
        first = batch.next;
        if (first == null) last = null;
        batch.next = null;
        records -= batch.records;
        if (batch.text != PanelOutbox.Text.NONE) --textPending;
        return batch;
    }

    void recycle(Batch batch) {
        if (available == free.length) return;
        batch.data.clear();
        batch.records = 0;
        batch.text = PanelOutbox.Text.NONE;
        free[available++] = batch;
    }

    void clear() {
        first = last = null;
        records = 0;
        textPending = 0;
        sampleTime = 0;
    }
}
