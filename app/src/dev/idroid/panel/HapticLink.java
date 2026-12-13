// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructPollfd;
import android.os.SystemClock;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

final class HapticLink implements Closeable {
    private static final String TAG = "iDroidHaptic";
    private static final int RATE = 48000;
    private static final int STOPPED_MS = 100;
    private static final int STARTED_MS = 3000;
    private static final int MOTOR_MS = 10;
    private static final int HEARD_MS = 200;
    private static final int MOST_DELAY_MS = 250;
    private static final int CAPTURE_BYTES = RATE * 2 * 10;
    private static final int CAPTURED_FROM_MS = 2000;
    private static final int LONG_SESSION_MS = 200;
    private static final float LOUDEST = 0.9f;
    private static final float MOST_GAIN = 8;
    private static final float STRONGEST_VIBRATION = 0.6f;

    private final Context app;
    private final LocalSocket bound;
    private final LocalServerSocket listener;
    private final Haptics haptics;
    private final HandlerThread playThread;
    private final Handler player;
    private boolean described;
    private volatile boolean closed;
    private LocalSocket current;

    static HapticLink open(Context c) {
        try {
            return new HapticLink(c);
        } catch (IOException e) {
            Log.w(TAG, "cannot serve haptics", e);
            return null;
        }
    }

    private HapticLink(Context c) throws IOException {
        app = c.getApplicationContext();
        haptics = Haptics.of(c);
        File path = new File(c.getFilesDir(), "haptic.sock");
        path.delete();
        bound = new LocalSocket(LocalSocket.SOCKET_SEQPACKET);
        try {
            bound.bind(new LocalSocketAddress(path.getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
            listener = new LocalServerSocket(bound.getFileDescriptor());
        } catch (IOException e) {
            bound.close();
            throw e;
        }
        playThread = new HandlerThread("haptic-play", Process.THREAD_PRIORITY_URGENT_DISPLAY);
        playThread.start();
        player = new Handler(playThread.getLooper());
        Thread t = new Thread(this::serve, "haptic-link");
        t.setPriority(Thread.MAX_PRIORITY);
        t.start();
    }

    @Override
    public void close() {
        synchronized (this) {
            closed = true;
            shutdown(bound.getFileDescriptor());
            if (current != null) shutdown(current.getFileDescriptor());
        }
    }

    private static void shutdown(FileDescriptor fd) {
        try { Os.shutdown(fd, OsConstants.SHUT_RDWR); } catch (ErrnoException ignored) { }
    }

    private void serve() {
        try {
            while (!closed) {
                LocalSocket accepted = listener.accept();
                try (LocalSocket peer = accepted) {
                    synchronized (this) {
                        if (closed) break;
                        current = peer;
                    }
                    if (peer.getPeerCredentials().getUid() == android.os.Process.myUid())
                        play(peer.getFileDescriptor());
                } catch (ErrnoException | IOException e) {
                    Log.w(TAG, "haptic link", e);
                } finally {
                    synchronized (this) { current = null; }
                }
            }
        } catch (IOException e) {
            if (!closed) Log.w(TAG, "haptic link closed", e);
        } finally {
            try { listener.close(); } catch (IOException ignored) { }
            try { bound.close(); } catch (IOException ignored) { }
            player.removeCallbacksAndMessages(null);
            player.post(haptics::sustainEnd);
            playThread.quitSafely();
        }
    }

    private void play(FileDescriptor fd) throws ErrnoException {
        if (!described) {
            described = true;
            note(haptics.motor());
        }
        Timed timed = new Timed();
        HapticDetector detector = null;
        long deadline = System.currentTimeMillis() + 30_000;
        ByteArrayOutputStream capture = new ByteArrayOutputStream();
        byte[] record = new byte[1 << 14];
        StructPollfd poll = new StructPollfd();
        poll.fd = fd;
        poll.events = (short) OsConstants.POLLIN;
        long began = SystemClock.uptimeMillis(), last = began, gap = 0, records = 0, bytes = 0;
        try {
            while (!closed) {
                if (detector == null) {
                    if (HomeReady.isSince(app, STARTED_MS))
                        detector = new HapticDetector(RATE, timed);
                    else if (System.currentTimeMillis() > deadline) return;
                }
                int timeout = detector != null ? (detector.active() ? STOPPED_MS : -1) : 200;
                if (Os.poll(new StructPollfd[] {poll}, timeout) == 0) {
                    if (detector != null) detector.end();
                    continue;
                }
                int n = Os.read(fd, record, 0, record.length);
                if (n <= 0) return;
                long now = SystemClock.uptimeMillis();
                if (records++ > 0) gap = Math.max(gap, now - last);
                last = now;
                bytes += n;
                if (capture.size() + n <= CAPTURE_BYTES) capture.write(record, 0, n);
                if (detector == null && HomeReady.isSince(app, STARTED_MS))
                    detector = new HapticDetector(RATE, timed);
                if (detector != null) detector.feed(record, n);
            }
        } catch (java.io.InterruptedIOException e) {
        } finally {
            if (detector != null) detector.end();
            if (records > 0) {
                note(String.format(Locale.ROOT, "%.1f s: %d records (%d KiB), longest gap %d ms; %d taps, %d beats, %d vibration words, %d ends; strongest %.2f, gain %.1f; %s; %s",
                        (last - began) / 1000f, records, bytes >> 10, gap, timed.told[0], timed.told[1], timed.told[2],
                        timed.told[3], timed.top, timed.gain, timed.sync(), haptics.what()));
                if (last - began >= CAPTURED_FROM_MS) save(capture);
            }
        }
    }

    private static int soundDelay(long now) {
        if (!AudioLink.sounding || now - AudioLink.heardAt > HEARD_MS) return 0;
        return Math.max(0, Math.min(MOST_DELAY_MS, AudioLink.latencyMs - MOTOR_MS));
    }

    private final class Timed implements HapticDetector.Sink {
        final int[] told = new int[4];
        private final long began = SystemClock.uptimeMillis();
        private long due, delayed, waited, tapEnds;
        float top, gain = 1;

        private float level(float s, float most) {
            top = Math.max(top, s);
            if (SystemClock.uptimeMillis() - began >= LONG_SESSION_MS && top > 0)
                gain = Math.max(1, Math.min(MOST_GAIN, LOUDEST / top));
            return Math.max(s, Math.min(most, s * gain));
        }

        private void at(Runnable r, boolean afterTap) {
            long now = SystemClock.uptimeMillis();
            int d = soundDelay(now);
            if (d > 0) {
                delayed++;
                waited += d;
            }
            due = Math.max(due, now + d);
            if (afterTap) due = Math.max(due, tapEnds);
            player.postAtTime(r, due);
        }

        String sync() {
            return delayed == 0 ? "played as they came"
                    : String.format(Locale.ROOT, "%d played %d ms later, with the sound", delayed, waited / delayed);
        }

        @Override
        public void tap(float s, float hz) {
            told[0]++;
            float l = level(s, 1);
            at(() -> haptics.tap(l, hz), false);
            tapEnds = due + haptics.tapMs();
        }

        @Override
        public void beat(float s, float hz) {
            told[1]++;
            float l = level(s, 1);
            at(() -> haptics.beat(l, hz), true);
        }

        @Override
        public void sustain(float s, float hz) {
            told[2]++;
            float l = level(s, STRONGEST_VIBRATION);
            at(() -> haptics.sustain(l, hz), true);
        }

        @Override
        public void sustainEnd() {
            told[3]++;
            at(haptics::sustainEnd, true);
        }
    }

    private void save(ByteArrayOutputStream pcm) {
        ByteBuffer h = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN);
        h.put("RIFF".getBytes(StandardCharsets.US_ASCII)).putInt(36 + pcm.size())
                .put("WAVEfmt ".getBytes(StandardCharsets.US_ASCII)).putInt(16).putShort((short) 1).putShort((short) 1)
                .putInt(RATE).putInt(RATE * 2).putShort((short) 2).putShort((short) 16)
                .put("data".getBytes(StandardCharsets.US_ASCII)).putInt(pcm.size());
        try (FileOutputStream out = new FileOutputStream(new File(app.getFilesDir(), "haptic-capture.wav"))) {
            out.write(h.array());
            pcm.writeTo(out);
        } catch (IOException e) {
            Log.w(TAG, "haptic-capture.wav", e);
        }
    }

    private void note(String line) {
        File f = new File(app.getFilesDir(), "haptic.log");
        String stamp = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).format(new Date());
        try (FileOutputStream out = new FileOutputStream(f, f.length() < (256 << 10))) {
            out.write((stamp + " " + line + "\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            Log.w(TAG, "haptic.log", e);
        }
    }
}
