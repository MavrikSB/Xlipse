// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.util.concurrent.LinkedBlockingQueue;

final class VolumeLink {
    private static final int MAGIC = 0x4C564449;
    private static final int REPLAY = 0x52564449;

    interface Listener {
        void onVolume(float volume, boolean replay);
    }

    private final String path;
    private final Listener listener;
    private final Runnable onConnected;
    private final LinkedBlockingQueue<Float> outgoing = new LinkedBlockingQueue<>();
    private volatile boolean running = true;
    private volatile HostSocket socket;
    private volatile Thread writer;
    private Thread thread;

    VolumeLink(String socketPath, Listener listener) {
        this(socketPath, listener, null);
    }

    VolumeLink(String socketPath, Listener listener, Runnable onConnected) {
        this.path = socketPath;
        this.listener = listener;
        this.onConnected = onConnected;
    }

    void set(float volume) {
        outgoing.offer(volume);
    }

    void start() {
        synchronized (this) {
            if (!running || thread != null) return;
            thread = new Thread(this::run, "volume-link");
            thread.start();
        }
    }

    void stop() {
        HostSocket s;
        Thread w;
        Thread t;
        synchronized (this) {
            running = false;
            s = socket;
            w = writer;
            t = thread;
        }
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        if (w != null) w.interrupt();
        if (t != null) t.interrupt();
    }

    private void run() {
        byte[] record = new byte[8];
        int attempt = 0;
        while (running) {
            HostSocket s = null;
            Thread w = null;
            try {
                s = HostSocket.connect(new File(path));
                attempt = 0;
                synchronized (this) {
                    if (!running) break;
                    socket = s;
                }
                outgoing.clear();
                if (onConnected != null) onConnected.run();
                final HostSocket connected = s;
                synchronized (this) {
                    if (!running) break;
                    w = new Thread(() -> write(connected), "volume-link-out");
                    writer = w;
                    w.start();
                }
                DataInputStream in = new DataInputStream(s.getInputStream());
                while (running) {
                    in.readFully(record);
                    java.nio.ByteBuffer b = java.nio.ByteBuffer.wrap(record).order(java.nio.ByteOrder.LITTLE_ENDIAN);
                    int magic = b.getInt();
                    float volume = b.getFloat();
                    if (magic == MAGIC) listener.onVolume(volume, false);
                    else if (magic == REPLAY) listener.onVolume(volume, true);
                }
            } catch (IOException e) {
            } finally {
                synchronized (this) {
                    if (socket == s) socket = null;
                    if (w != null && writer == w) writer = null;
                }
                if (w != null) w.interrupt();
                if (s != null) {
                    try { s.close(); } catch (IOException ignored) { }
                }
            }
            try {
                Thread.sleep(BootWait.retryDelayMs(attempt++, 500));
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private void write(HostSocket s) {
        try {
            OutputStream out = s.getOutputStream();
            while (running && socket == s) {
                Float v = outgoing.take();
                if (!running || socket != s) break;
                java.nio.ByteBuffer b = java.nio.ByteBuffer.allocate(8).order(java.nio.ByteOrder.LITTLE_ENDIAN);
                b.putInt(MAGIC).putFloat(v);
                out.write(b.array());
                out.flush();
            }
        } catch (IOException | InterruptedException e) {
        }
    }
}
