// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.net.LocalSocket;
import android.net.LocalSocketAddress;

import java.io.DataInputStream;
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
    private volatile LocalSocket socket;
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
        thread = new Thread(this::run, "volume-link");
        thread.start();
    }

    void stop() {
        running = false;
        LocalSocket s = socket;
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        Thread w = writer;
        if (w != null) w.interrupt();
        if (thread != null) thread.interrupt();
    }

    private void run() {
        byte[] record = new byte[8];
        int attempt = 0;
        while (running) {
            LocalSocket s = new LocalSocket();
            Thread w = null;
            try {
                s.connect(new LocalSocketAddress(path, LocalSocketAddress.Namespace.FILESYSTEM));
                attempt = 0;
                socket = s;
                outgoing.clear();
                if (onConnected != null) onConnected.run();
                w = new Thread(() -> write(s), "volume-link-out");
                writer = w;
                w.start();
                DataInputStream in = new DataInputStream(new LocalSocketInput(s.getInputStream()));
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
                socket = null;
                if (w != null) {
                    if (writer == w) writer = null;
                    w.interrupt();
                }
                try { s.close(); } catch (IOException ignored) { }
            }
            try {
                Thread.sleep(BootWait.retryDelayMs(attempt++, 500));
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private void write(LocalSocket s) {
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
