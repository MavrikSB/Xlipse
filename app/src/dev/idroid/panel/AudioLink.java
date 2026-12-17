// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTimestamp;
import android.media.AudioTrack;
import android.os.Process;
import android.os.SystemClock;

import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class AudioLink {
    private static final int FORMAT = 0x55414449;
    private static final int LOUD = 256;
    private static final int LATENCY_EVERY_MS = 250;

    static volatile int latencyMs;
    static volatile boolean sounding;
    static volatile long heardAt;

    private volatile boolean running = true;
    private boolean started;
    private File path;
    private volatile HostSocket socket;
    private Thread thread;

    
    static File socketPath(android.content.Context c) {
        return new File(Kernel.home(c), "audio.sock");
    }

    synchronized void start(File path) {
        if (!running || started || path == null) return;
        this.path = path;
        started = true;
        thread = new Thread(this::run, "audio-link");
        thread.start();
    }

    void stop() {
        HostSocket s;
        Thread t;
        synchronized (this) {
            running = false;
            s = socket;
            t = thread;
        }
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        if (t != null) t.interrupt();
    }

    private static void raiseAudioPriority() {
        try {
            Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO);
        } catch (SecurityException | IllegalArgumentException e) {
            try {
                Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
            } catch (SecurityException | IllegalArgumentException ignored) {
            }
        }
    }

    private void run() {
        raiseAudioPriority();
        byte[] header = new byte[16];
        while (running) {
            AudioTrack track = null;
            try (HostSocket s = HostSocket.connect(path)) {
                synchronized (this) {
                    if (!running) break;
                    socket = s;
                }
                DataInputStream in = new DataInputStream(s.getInputStream());
                in.readFully(header);
                ByteBuffer h = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
                int magic = h.getInt(), rate = h.getInt(), channels = h.getInt(), bits = h.getInt();
                if (magic != FORMAT || bits != 16 || channels < 1 || channels > 2 || rate < 8000 || rate > 192000)
                    throw new IOException("unexpected format");
                int frame = channels * 2;
                int mask = channels == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
                int tenth = rate / 10 * frame;
                track = new AudioTrack.Builder()
                        .setAudioAttributes(new AudioAttributes.Builder()
                                .setUsage(AudioAttributes.USAGE_MEDIA)
                                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                        .setAudioFormat(new AudioFormat.Builder()
                                .setSampleRate(rate).setChannelMask(mask)
                                .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                        .setBufferSizeInBytes(Math.max(2 * tenth,
                                AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT)))
                        .setTransferMode(AudioTrack.MODE_STREAM)
                        .build();
                track.play();
                byte[] samples = new byte[tenth / 10];
                final int target = rate * 8 / 100;
                byte[] cushion = new byte[target * frame];
                float level = 0;
                int written = 0;
                int playing = rate;
                AudioTimestamp stamp = new AudioTimestamp();
                long measured = 0;
                float density = 0;
                while (running) {
                    in.readFully(samples);
                    int ahead = written - track.getPlaybackHeadPosition();
                    long at = SystemClock.uptimeMillis();
                    boolean loud = loud(samples);
                    if (loud) heardAt = at;
                    density += ((loud ? 1 : 0) - density) / 20;
                    if (density >= 0.6f) sounding = true;
                    else if (density < 0.3f) sounding = false;
                    if (at - measured >= LATENCY_EVERY_MS) {
                        latencyMs = latency(track, stamp, written, ahead, rate, playing);
                        measured = at;
                    }
                    if (ahead <= 0) {
                        written += Math.max(0, track.write(cushion, 0, cushion.length)) / frame;
                        level = target;
                    } else if (ahead * frame + in.available() > 3 * tenth) {
                        int skip = Math.min(in.available(), ahead * frame + in.available() - tenth);
                        skip -= skip % frame;
                        while (skip > 0) skip -= in.skipBytes(Math.min(skip, samples.length));
                    }
                    level += (ahead - level) / 50;
                    float off = Math.max(-1, Math.min(1, (level - target) / target));
                    int now = rate + Math.round(off * 10) * rate / 2000;
                    if (now != playing) {
                        track.setPlaybackRate(now);
                        playing = now;
                    }
                    int w = track.write(samples, 0, samples.length);
                    if (w < 0) throw new IOException("AudioTrack: " + w);
                    written += w / frame;
                }
            } catch (IOException | RuntimeException e) {
            } finally {
                sounding = false;
                synchronized (this) {
                    socket = null;
                }
                if (track != null) track.release();
            }
            try {
                Thread.sleep(500);
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private static boolean loud(byte[] pcm) {
        for (int i = 0; i + 1 < pcm.length; i += 2) {
            int v = (short) (pcm[i] & 0xff | pcm[i + 1] << 8);
            if (v >= LOUD || v <= -LOUD) return true;
        }
        return false;
    }

    private static int latency(AudioTrack track, AudioTimestamp stamp, int written, int ahead, int rate, int playing) {
        long queued = -1;
        if (track.getTimestamp(stamp)) {
            long presented = stamp.framePosition + (System.nanoTime() - stamp.nanoTime) * playing / 1_000_000_000L;
            queued = written - (int) presented;
        }
        long ms = queued >= 0 ? queued * 1000 / rate : Math.max(0, ahead) * 1000L / rate + 30;
        return (int) Math.max(0, Math.min(500, ms));
    }
}
