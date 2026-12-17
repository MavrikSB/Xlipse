

package dev.idroid.panel;

import android.os.Process;

import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class PanelLink {
    static final int PORT = 27042;
    private static final int FRAME = 0x42464449;
    static final int POWER = 0x57504449;
    private static final int TOUCH = 0x43544449;
    private static final int TRACKPAD = 0x50544449;
    private static final int POINTER = 0x54504449;
    private static final int KEY = 0x594B4449;
    private static final int WHEEL = 0x52434449;
    private static final int TIME = 0x4D544449;
    private static final int NO_PICTURES = 0x504E4449;
    private static final int SENSOR_RATE = 0x52534449;
    private static final int SENSOR = 0x4E534449;
    private static final int DEVICE_MOTION = 0x4D444449;
    private static final int CURSOR_OPT_IN = 0x55434449;
    private static final int CURSOR_IMAGE = 0x42434449;
    private static final int CURSOR_POS = 0x50434449;
    private static final int STYLUS_ATTR = 0x41504449;
    private static final int STYLUS = 0x4E504449;

    static final int DOWN = 0, MOVE = 1, UP = 2, CANCEL = 3;
    static final int STYLUS_HOVER_ENTER = 0, STYLUS_HOVER_MOVE = 1, STYLUS_HOVER_EXIT = 2,
            STYLUS_DOWN = 3, STYLUS_MOVE = 4, STYLUS_UP = 5, STYLUS_CANCEL = 6;
    static final int STYLUS_FLAG_IN_RANGE = 1, STYLUS_FLAG_TOUCH = 2,
            STYLUS_FLAG_ERASER = 4, STYLUS_FLAG_BARREL = 8;
    static final int POINTER_ABSOLUTE = 1;
    static final int PAGE_KEYBOARD = 0x07, PAGE_CONSUMER = 0x0C;
    static final int USAGE_RETURN = 0x28;
    static final int USAGE_POWER = 0x30, USAGE_VOLUME_UP = 0xE9, USAGE_VOLUME_DOWN = 0xEA;
    static final int USAGE_HOME = 0x40;
    static final int USAGE_PLAY = 0xB0, USAGE_PAUSE = 0xB1, USAGE_NEXT = 0xB5, USAGE_PREVIOUS = 0xB6,
            USAGE_PLAY_PAUSE = 0xCD, USAGE_MUTE = 0xE2;

    interface Listener {

        boolean onFrame(int width, int height, ByteBuffer pixels);

        void onPower(PanelLink source, boolean on, int hz);
        void onBrightness(PanelLink source, int percent);
        void onConnection(PanelLink source, boolean connected);
        default void onCursorImage(int width, int height, ByteBuffer pixels) {}
        default void onCursorPos(int x, int y, int w, int h, int panelW, int panelH, boolean visible) {}
    }

    private final Listener listener;
    private final android.content.Context context;
    private MotionSensors sensors;
    private volatile int displayQuarterTurns;
    private final Object queueLock = new Object();
    private final PanelOutbox outbox = new PanelOutbox();
    private volatile boolean running = true;
    private boolean started;
    private File path;
    private volatile HostSocket socket;
    private boolean firstTouch;
    private volatile boolean ringer = true;
    private volatile boolean ringerSet;
    private Thread reader, writer;

    PanelLink(Listener listener, android.content.Context context) {
        this.listener = listener;
        this.context = context;
    }


    static File socketPath(android.content.Context c) {
        return new File(Kernel.home(c), "panel.sock");
    }

    synchronized void start(File path) {
        if (!running || started || path == null) return;
        this.path = path;
        started = true;
        sensors = new MotionSensors(context, this);
        sensors.setDisplayQuarterTurns(displayQuarterTurns);
        reader = new Thread(this::readLoop, "panel-link-in");
        writer = new Thread(this::writeLoop, "panel-link-out");
        reader.start();
        writer.start();
    }

    void refreshDisplayRotation() {
        MotionSensors ms;
        synchronized (this) { ms = sensors; }
        if (ms != null) ms.refreshDisplayRotation();
    }


    boolean stopped() {
        return !running;
    }

    void stop() {
        HostSocket s;
        Thread r, w;
        MotionSensors ms;
        synchronized (this) {
            running = false;
            s = socket;
            r = reader;
            w = writer;
            ms = sensors;
        }
        synchronized (queueLock) {
            queueLock.notifyAll();
        }
        if (s != null && w != null && w.isAlive() && w != Thread.currentThread()) {
            try { w.join(100); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
        }
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        if (r != null) r.interrupt();
        if (w != null) w.interrupt();
        synchronized (queueLock) {
            queueLock.notifyAll();
        }
        if (ms != null) ms.quit();
    }

    void touch(long nanos, int finger, int phase, float x, float y, boolean trackpad) {
        boolean refresh = false;
        if (!trackpad && phase == DOWN) {
            synchronized (queueLock) {
                if (firstTouch) {
                    firstTouch = false;
                    refresh = true;
                }
            }
        }
        if (refresh) sensors.refreshOrientation();
        synchronized (queueLock) {
            if (!running || socket == null) return;
            outbox.enqueueTouch(nanos, trackpad ? TRACKPAD : TOUCH, finger, phase, x, y);
            queueLock.notify();
        }
    }

    void stylus(long nanos, int phase, int flags, float x, float y,
                float pressure, float tiltRad, float azimuthRad) {
        ByteBuffer b = ByteBuffer.allocate(40).order(ByteOrder.LITTLE_ENDIAN)
                .putInt(STYLUS_ATTR).putFloat(pressure).putFloat(tiltRad).putFloat(azimuthRad).putInt(flags)
                .putInt(STYLUS).putInt(phase).putInt(flags).putFloat(x).putFloat(y);
        sendInput(true, nanos, b);
    }

    void setDisplayQuarterTurns(int quarterTurns) {
        displayQuarterTurns = quarterTurns & 3;
        MotionSensors ms;
        synchronized (this) { ms = sensors; }
        if (ms != null) ms.setDisplayQuarterTurns(displayQuarterTurns);
    }

    void resyncOrientation() {
        MotionSensors ms;
        synchronized (this) { ms = sensors; }
        if (ms != null) ms.resyncOrientation();
    }
    void pointer(long nanos, int buttons, int flags, float x, float y) {
        sendInput(true, nanos, packet(POINTER).putInt(buttons).putInt(flags).putFloat(x).putFloat(y));
    }

    void sensor(long nanos, int sensor, float x, float y, float z) {
        ByteBuffer b = packet(SENSOR).putInt(sensor).putFloat(x).putFloat(y).putFloat(z);
        if (sensor == MotionSensors.ORIENTATION) sendInput(true, nanos, b);
        else sendSensor(nanos, b);
    }

    void deviceMotion(long nanos, float[] m) {
        ByteBuffer b = ByteBuffer.allocate(48).order(ByteOrder.LITTLE_ENDIAN).putInt(DEVICE_MOTION);
        for (float v : m) b.putFloat(v);
        sendSensor(nanos, b.putInt(0));
    }

    void key(int usage, boolean down) {
        hidKey(PAGE_CONSUMER, usage, down);
    }

    void hidKey(int page, int usage, boolean down) {
        send(packet(KEY).putInt(page).putInt(usage).putInt(down ? 1 : 0).putInt(0));
    }


    void tapReturn() {
        ByteBuffer pair = ByteBuffer.allocate(40).order(ByteOrder.LITTLE_ENDIAN);
        pair.putInt(KEY).putInt(PAGE_KEYBOARD).putInt(USAGE_RETURN).putInt(1).putInt(0);
        pair.putInt(KEY).putInt(PAGE_KEYBOARD).putInt(USAGE_RETURN).putInt(0).putInt(0);
        send(pair);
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
        sendInput(false, 0, packet);
    }

    private void sendInput(boolean hasTime, long nanos, ByteBuffer packet) {
        synchronized (queueLock) {
            if (!running || socket == null) return;
            outbox.enqueueInput(hasTime, nanos, packet.array());
            queueLock.notify();
        }
    }

    private void sendSensor(long nanos, ByteBuffer packet) {
        synchronized (queueLock) {
            if (!running || socket == null) return;
            if (outbox.enqueueSensor(nanos, packet.array())) {
                queueLock.notify();
            }
        }
    }



    private volatile ByteBuffer frameBuffer;
    private WeakReference<ByteBuffer> spare = new WeakReference<>(null);

    void releaseFrameBuffer() {
        frameBuffer = null;
    }

    private void readFrame(DataInputStream in, int width, int height) throws IOException {
        int size = width * height * 4;
        ByteBuffer pixels = frameBuffer;
        if (pixels == null) pixels = spare.get();
        if (pixels == null || pixels.capacity() != size) {
            pixels = ByteBuffer.allocate(size);
            spare = new WeakReference<>(pixels);
        }


        frameBuffer = pixels;
        in.readFully(pixels.array(), 0, size);
        if (!running) return;
        pixels.rewind();
        if (!listener.onFrame(width, height, pixels)) releaseFrameBuffer();
    }

    private void readLoop() {
        ByteBuffer cursorPixels = null;
        byte[] header = new byte[16];
        while (running) {
            boolean notified = false;
            try (HostSocket s = HostSocket.connect(path)) {
                synchronized (this) {
                    if (!running) break;
                    synchronized (queueLock) {
                        outbox.reset();
                        firstTouch = true;
                        socket = s;
                    }
                }
                if (DisplayLink.LOADED) send(packet(NO_PICTURES).putInt(1).putInt(0).putInt(0).putInt(0));
                send(packet(CURSOR_OPT_IN).putInt(1).putInt(0).putInt(0).putInt(0));
                sendRinger();
                sensors.seedHostOrientation();
                listener.onConnection(this, true);
                notified = true;
                DataInputStream in = new DataInputStream(s.getInputStream());
                int power = -1, rate = -1, percent = -1;
                while (running) {
                    in.readFully(header);


                    if (!running) return;
                    ByteBuffer h = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
                    int magic = h.getInt(), a = h.getInt(), b = h.getInt(), c = h.getInt();
                    if (magic == POWER) {
                        if (a != power || b != rate) {
                            power = a;
                            rate = b;
                            listener.onPower(this, a != 0, b);
                        }
                        int level = c > 0 && c <= 65537 ? ((c - 1) * 100 + 32768) / 65536 : -1;
                        if (level != percent) {
                            percent = level;
                            listener.onBrightness(this, level);
                        }
                    } else if (magic == SENSOR_RATE) {
                        sensors.rate(a, b);
                    } else if (magic == FRAME && a > 0 && b > 0 && a <= 8192 && b <= 8192) {
                        readFrame(in, a, b);
                    } else if (magic == CURSOR_IMAGE && a > 0 && b > 0 && a <= 1024 && b <= 1024) {
                        int size = a * b * 4;
                        if (cursorPixels == null || cursorPixels.capacity() != size) {
                            cursorPixels = ByteBuffer.allocate(size);
                        }
                        in.readFully(cursorPixels.array(), 0, size);
                        if (!running) return;
                        cursorPixels.rewind();
                        listener.onCursorImage(a, b, cursorPixels);
                    } else if (magic == CURSOR_POS) {
                        int x = (short) (a & 0xFFFF);
                        int y = (short) ((a >>> 16) & 0xFFFF);
                        int w = b & 0xFFFF;
                        int hPx = (b >>> 16) & 0xFFFF;
                        int panelW = c & 0xFFFF;
                        int panelH = (c >>> 16) & 0x7FFF;
                        boolean visible = (c & 0x80000000) != 0;
                        listener.onCursorPos(x, y, w, hPx, panelW, panelH, visible);
                    } else {
                        throw new IOException("unexpected message " + Integer.toHexString(magic));
                    }
                }
            } catch (IOException e) {
            } finally {
                releaseFrameBuffer();
                sensors.off();
                synchronized (this) {
                    synchronized (queueLock) {
                        socket = null;
                        outbox.reset();
                    }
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
        try {
            Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_DISPLAY);
        } catch (SecurityException | IllegalArgumentException ignored) {
        }
        byte[] batch = new byte[1024];
        while (true) {
            int len;
            HostSocket s;
            synchronized (queueLock) {
                while (running && (socket == null || outbox.isEmpty())) {
                    try {
                        queueLock.wait();
                    } catch (InterruptedException e) {
                        return;
                    }
                }
                s = socket;
                if (s == null || outbox.isEmpty()) {
                    if (!running) return;
                    continue;
                }
                len = outbox.drainBatch(batch);
            }
            if (len == 0) continue;
            try {
                OutputStream out = s.getOutputStream();
                out.write(batch, 0, len);
                out.flush();
            } catch (IOException e) {
                if (!running) return;
            }
        }
    }
}
