// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.concurrent.LinkedBlockingQueue;

final class PanelLink {
    static final int PORT = 27042;
    private static final int FRAME = 0x42464449;
    static final int POWER = 0x57504449;
    private static final int TOUCH = 0x43544449;
    private static final int POINTER = 0x54504449;
    private static final int KEY = 0x594B4449;
    private static final int WHEEL = 0x52434449;
    private static final int TIME = 0x4D544449;
    private static final int NO_PICTURES = 0x504E4449;
    private static final int SENSOR_RATE = 0x52534449;
    private static final int SENSOR = 0x4E534449;
    private static final int DEVICE_MOTION = 0x4D444449;

    static final int DOWN = 0, MOVE = 1, UP = 2, CANCEL = 3;
    static final int POINTER_ABSOLUTE = 1;
    static final int PAGE_KEYBOARD = 0x07, PAGE_CONSUMER = 0x0C;
    static final int USAGE_POWER = 0x30, USAGE_VOLUME_UP = 0xE9, USAGE_VOLUME_DOWN = 0xEA;
    static final int USAGE_HOME = 0x40;
    static final int USAGE_PLAY = 0xB0, USAGE_PAUSE = 0xB1, USAGE_NEXT = 0xB5, USAGE_PREVIOUS = 0xB6,
            USAGE_PLAY_PAUSE = 0xCD, USAGE_MUTE = 0xE2;

    interface Listener {
        void onFrame(int width, int height, ByteBuffer pixels);
        void onPower(boolean on);
        void onRefreshRate(int hz);
        void onConnection(PanelLink source, boolean connected);
    }

    private final Listener listener;
    private final android.content.Context context;
    private MotionSensors sensors;
    private final LinkedBlockingQueue<byte[]> outgoing = new LinkedBlockingQueue<>();
    private volatile boolean running = true;
    private boolean started;
    private int port = PORT;
    private volatile Socket socket;
    private long touchTime;
    private volatile boolean ringer = true;
    private volatile boolean ringerSet;
    private Thread reader, writer;

    PanelLink(Listener listener, android.content.Context context) {
        this.listener = listener;
        this.context = context;
    }

    synchronized void start(int port) {
        if (!running || started || port <= 0) return;
        this.port = port;
        started = true;
        sensors = new MotionSensors(context, this);
        reader = new Thread(this::readLoop, "panel-link-in");
        writer = new Thread(this::writeLoop, "panel-link-out");
        reader.start();
        writer.start();
    }

    void stop() {
        Socket s;
        Thread r, w;
        MotionSensors ms;
        synchronized (this) {
            running = false;
            s = socket;
            r = reader;
            w = writer;
            ms = sensors;
        }
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        if (r != null) r.interrupt();
        if (w != null) w.interrupt();
        if (ms != null) ms.quit();
    }

    synchronized void touch(long nanos, int finger, int phase, float x, float y) {
        if (nanos != touchTime) {
            touchTime = nanos;
            send(packet(TIME).putLong(nanos).putLong(0));
        }
        send(packet(TOUCH).putInt(finger).putInt(phase).putFloat(x).putFloat(y));
    }

    synchronized void pointer(long nanos, int buttons, int flags, float x, float y) {
        time(nanos);
        send(packet(POINTER).putInt(buttons).putInt(flags).putFloat(x).putFloat(y));
    }

    synchronized void sensor(long nanos, int sensor, float x, float y, float z) {
        if (sensor != MotionSensors.ORIENTATION && outgoing.size() > 8) return;
        time(nanos);
        send(packet(SENSOR).putInt(sensor).putFloat(x).putFloat(y).putFloat(z));
    }

    synchronized void deviceMotion(long nanos, float[] m) {
        if (outgoing.size() > 8) return;
        time(nanos);
        ByteBuffer b = ByteBuffer.allocate(48).order(ByteOrder.LITTLE_ENDIAN).putInt(DEVICE_MOTION);
        for (float v : m) b.putFloat(v);
        send(b.putInt(0));
    }

    private void time(long nanos) {
        if (nanos != touchTime) {
            touchTime = nanos;
            send(packet(TIME).putLong(nanos).putLong(0));
        }
    }

    void key(int usage, boolean down) {
        hidKey(PAGE_CONSUMER, usage, down);
    }

    void hidKey(int page, int usage, boolean down) {
        send(packet(KEY).putInt(page).putInt(usage).putInt(down ? 1 : 0).putInt(0));
    }

    void ringer(boolean ring) {
        if (ringerSet && ringer == ring) return;
        ringer = ring;
        ringerSet = true;
        sendRinger();
    }

    private void sendRinger() {
        send(packet(KEY).putInt(0x0B).putInt(0x2E).putInt(ringer ? 1 : 0).putInt(0));
    }

    void wheel(float turn) {
        wheel(turn, 0f);
    }

    void wheel(float dy, float dx) {
        send(packet(WHEEL).putFloat(dy).putFloat(dx).putInt(0).putInt(0));
    }

    private static ByteBuffer packet(int magic) {
        return ByteBuffer.allocate(20).order(ByteOrder.LITTLE_ENDIAN).putInt(magic);
    }

    private void send(ByteBuffer packet) {
        if (socket != null) outgoing.offer(packet.array());
    }

    private void readLoop() {
        ByteBuffer pixels = null;
        byte[] header = new byte[16];
        while (running) {
            boolean notified = false;
            try (Socket s = new Socket()) {
                s.connect(new InetSocketAddress("127.0.0.1", port), 1000);
                s.setTcpNoDelay(true);
                synchronized (this) {
                    if (!running) break;
                    outgoing.clear();
                    touchTime = 0;
                    socket = s;
                }
                if (DisplayLink.LOADED) send(packet(NO_PICTURES).putInt(1).putInt(0).putInt(0).putInt(0));
                sendRinger();
                listener.onConnection(this, true);
                notified = true;
                DataInputStream in = new DataInputStream(s.getInputStream());
                while (running) {
                    in.readFully(header);
                    ByteBuffer h = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
                    int magic = h.getInt(), a = h.getInt(), b = h.getInt();
                    if (magic == POWER) {
                        if (b > 0) listener.onRefreshRate(b);
                        listener.onPower(a != 0);
                    } else if (magic == SENSOR_RATE) {
                        sensors.rate(a, b);
                    } else if (magic == FRAME && a > 0 && b > 0 && a <= 8192 && b <= 8192) {
                        int size = a * b * 4;
                        if (pixels == null || pixels.capacity() != size) pixels = ByteBuffer.allocate(size);
                        in.readFully(pixels.array(), 0, size);
                        pixels.rewind();
                        listener.onFrame(a, b, pixels);
                    } else {
                        throw new IOException("unexpected message " + Integer.toHexString(magic));
                    }
                }
            } catch (IOException e) {
            } finally {
                sensors.off();
                synchronized (this) {
                    socket = null;
                }
                if (notified) listener.onConnection(this, false);
            }
            try {
                Thread.sleep(500);
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private void writeLoop() {
        while (running) {
            try {
                byte[] packet = outgoing.take();
                Socket s = socket;
                if (s == null) continue;
                OutputStream out = s.getOutputStream();
                out.write(packet);
                out.flush();
            } catch (InterruptedException e) {
                return;
            } catch (IOException e) {
            }
        }
    }
}
