// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.os.Process;
import android.os.SystemClock;

import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class PanelLink {
    static final int FRAME = 0x42464449;
    static final int POWER = 0x57504449;
    private static final int TOUCH = 0x43544449;
    private static final int TRACKPAD = 0x50544449;
    private static final int POINTER = 0x54504449;
    static final int KEY = 0x594B4449;
    private static final int KEYBOARD = 0x424B4449;
    private static final int KEYBOARD_KEY = 0x4b4b4449;
    private static final int KEYBOARD_LEDS = 0x4C4B4449;
    private static final int WHEEL = 0x52434449;
    static final int NO_PICTURES = 0x504E4449;
    static final int SENSOR_RATE = 0x52534449;
    private static final int LOCATION_SENSOR = 8;
    private static final int DEVICE_MOTION = 0x4D444449;
    private static final int COMPASS_MOTION = 0x4D434449;
    private static final int CURSOR_OPT_IN = 0x55434449;
    private static final int CURSOR_IMAGE = 0x42434449;
    private static final int CURSOR_POS = 0x50434449;
    private static final int COLOR_OPT_IN = 0x4F434449;
    private static final int COLOR_MATRIX = 0x58434449;
    private static final int STYLUS_ATTR = 0x41504449;
    private static final int STYLUS = 0x4E504449;
    private static final int GAMEPAD_DEVICE = 0x44474449;
    private static final int GAMEPAD = 0x50474449;
    private static final int MOUSE_DEVICE = 0x444D4449;
    private static final int MOUSE_REPORT = 0x524D4449;
    private static final int GAMEPAD_LIGHTS = 0x4c474449;
    private static final int GAMEPAD_MOTOR = 0x56474449;
    private static final int GAMEPAD_SENSOR = 0x53474449;
    private static final int GAMEPAD_TOUCH = 0x54474449;
    private static final int GAMEPAD_COLOR = 0x43474449;
    private static final int GAMEPAD_ENABLE = 0x45474449;

    static final int DOWN = 0, MOVE = 1, UP = 2, CANCEL = 3, HOVER = 4;
    private volatile Runnable onPress;
    static final int STYLUS_HOVER_ENTER = 0, STYLUS_HOVER_MOVE = 1, STYLUS_HOVER_EXIT = 2,
            STYLUS_DOWN = 3, STYLUS_MOVE = 4, STYLUS_UP = 5, STYLUS_CANCEL = 6,
            STYLUS_PENCIL_TAP = 7;
    static final int STYLUS_FLAG_IN_RANGE = 1, STYLUS_FLAG_TOUCH = 2,
            STYLUS_FLAG_ERASER = 4, STYLUS_FLAG_BARREL = 8;
    static final int POINTER_ABSOLUTE = 1;
    static final int PAGE_KEYBOARD = 0x07, PAGE_CONSUMER = 0x0C;
    static final int USAGE_RETURN = 0x28;
    static final int USAGE_POWER = VolumeKeys.POWER;
    static final int USAGE_HOME = 0x40;
    static final int USAGE_PLAY = 0xB0, USAGE_PAUSE = 0xB1, USAGE_NEXT = 0xB5, USAGE_PREVIOUS = 0xB6,
            USAGE_PLAY_PAUSE = 0xCD, USAGE_MUTE = 0xE2;

    interface Listener {
        boolean onFrame(int width, int height, ByteBuffer pixels);
        void onPower(PanelLink source, boolean on, int hz);
        void onBrightness(PanelLink source, int percent);
        void onConnection(PanelLink source, int connection);
        default void onCursorImage(int width, int height, ByteBuffer pixels) {}
        default void onCursorPos(int x, int y, int w, int h, int panelW, int panelH, boolean visible) {}
        default void onColorMatrix(PanelLink source, float[] matrix) {}
    }

    private final Listener listener;
    final Gamepad gamepad;
    private final android.content.Context context;
    private MotionSensors sensors;
    private volatile int displayQuarterTurns;
    private final PanelOutbox outbox = new PanelOutbox();
    private final PanelOutput outgoing = outbox.input;
    private long macTextUntil;
    private int connection;
    private boolean inputReady;
    private volatile boolean running = true;
    private boolean started;
    private File path;
    private volatile HostSocket socket;
    private OutputStream output;
    private boolean firstTouch;
    private boolean ringer = true;
    private boolean ringerSet;
    final Keyboard keyboard = new Keyboard(this);
    private Thread reader, writer;

    PanelLink(Listener listener, android.content.Context context, Gamepad gamepad) {
        this.listener = listener;
        this.context = context;
        this.gamepad = gamepad;
        gamepad.bind(this);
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
            inputReady = false;
            s = socket;
            r = reader;
            w = writer;
            ms = sensors;
        }
        if (s != null && w != null && w.isAlive() && w != Thread.currentThread()) {
            synchronized (this) { notifyAll(); }
            try { w.join(100); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
        }
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        if (r != null) r.interrupt();
        if (w != null) w.interrupt();
        if (ms != null) ms.quit();
    }

    synchronized boolean beginInput(int generation) {
        if (!running || socket == null || generation != connection) return false;
        inputReady = true;
        return true;
    }

    synchronized void touch(long nanos, int finger, int phase, float x, float y, boolean trackpad) {
        if (!inputReady) return;
        if (phase == DOWN) pressed();
        if (!trackpad && firstTouch && phase == DOWN) {
            firstTouch = false;
            sensors.refreshOrientation();
        }
        sample(nanos, trackpad ? TRACKPAD : TOUCH).putInt(finger).putInt(phase).putFloat(x).putFloat(y);
    }

    synchronized void stylus(long nanos, int phase, int flags, float x, float y,
                float pressure, float tiltRad, float azimuthRad) {
        if (!inputReady) return;
        if (phase == STYLUS_DOWN) pressed();
        sample(nanos, STYLUS_ATTR).putFloat(pressure).putFloat(tiltRad).putFloat(azimuthRad).putInt(flags)
                .putInt(STYLUS).putInt(phase).putInt(flags).putFloat(x).putFloat(y);
    }

    void setDisplayQuarterTurns(int quarterTurns) {
        displayQuarterTurns = quarterTurns & 3;
        MotionSensors ms;
        synchronized (this) { ms = sensors; }
        if (ms != null) ms.setDisplayQuarterTurns(displayQuarterTurns);
    }

    void resyncOrientation() {
        resyncOrientation(null);
    }

    void resyncOrientation(Runnable afterDispatch) {
        MotionSensors ms = sensors;
        if (ms != null) {
            ms.resyncOrientation(afterDispatch);
        } else if (afterDispatch != null) {
            afterDispatch.run();
        }
    }
    synchronized void pointer(long nanos, int buttons, int flags, float x, float y) {
        if (!inputReady) return;
        if (buttons != 0) pressed();
        sample(nanos, POINTER).putInt(buttons).putInt(flags).putFloat(x).putFloat(y);
    }

    synchronized void sensor(long nanos, int sensor, float x, float y, float z) {
        if (!running || socket == null) return;
        if (outbox.isEmpty()) notifyAll();
        outbox.reading(nanos, sensor, x, y, z);
    }

    synchronized void compassMotion(long nanos, float[] m, int calFlags) {
        if (!running || socket == null || outbox.full()) return;
        ByteBuffer b = motionSample(nanos, COMPASS_MOTION);
        for (int i = 0; i < 18; ++i) b.putFloat(m[i]);
        b.putInt(calFlags);
    }

    synchronized void deviceMotion(long nanos, float[] m) {
        if (!running || socket == null || outbox.full()) return;
        ByteBuffer b = motionSample(nanos, DEVICE_MOTION);
        for (float v : m) b.putFloat(v);
        b.putInt(0);
    }

    private ByteBuffer motionSample(long nanos, int magic) {
        if (outbox.isEmpty()) notifyAll();
        return outbox.sensor(nanos, magic);
    }

    private ByteBuffer sample(long nanos, int magic) {
        if (outgoing.size() == 0) notifyAll();
        return outgoing.sample(nanos, magic);
    }

    void key(int usage, boolean down) {
        hidKey(PAGE_CONSUMER, usage, down);
    }

    void onPress(Runnable r) {
        onPress = r;
    }

    private void pressed() {
        Runnable r = onPress;
        if (r != null) r.run();
    }

    synchronized void hidKey(int page, int usage, boolean down) {
        if (!running || socket == null) return;
        packet(KEY).putInt(page).putInt(usage).putInt(down ? 1 : 0).putInt(0);
    }

    void consumerChord(int... changes) {
        send(chord(PAGE_CONSUMER, changes));
    }

    void keyboardTap(int usage, boolean shift) {
        if (shift) {
            int modifier = MacKeyMap.HID_LSHIFT;
            send(chord(PAGE_KEYBOARD, new int[]{modifier, usage, -usage, -modifier}));
        } else {
            keyPair(PAGE_KEYBOARD, usage, true, usage, false);
        }
    }

    private static ByteBuffer chord(int page, int[] changes) {
        ByteBuffer packet = ByteBuffer.allocate(changes.length * 20).order(ByteOrder.LITTLE_ENDIAN);
        for (int k : changes)
            packet.putInt(KEY).putInt(page).putInt(Math.abs(k)).putInt(k > 0 ? 1 : 0).putInt(0);
        return packet;
    }

    void keyPair(int page, int first, boolean firstDown, int second, boolean secondDown) {
        send(keys(page, first, firstDown, second, secondDown));
    }

    private static ByteBuffer keys(int page, int first, boolean firstDown, int second, boolean secondDown) {
        ByteBuffer pair = ByteBuffer.allocate(40).order(ByteOrder.LITTLE_ENDIAN);
        pair.putInt(KEY).putInt(page).putInt(first).putInt(firstDown ? 1 : 0).putInt(0);
        pair.putInt(KEY).putInt(page).putInt(second).putInt(secondDown ? 1 : 0).putInt(0);
        return pair;
    }

    static void tap(File path, int usage) throws IOException {
        try (HostSocket s = HostSocket.connect(path)) {
            s.getOutputStream().write(keys(PAGE_CONSUMER, usage, true, usage, false).array());
        }
    }

    void tapReturn() {
        keyPair(PAGE_KEYBOARD, USAGE_RETURN, true, USAGE_RETURN, false);
    }

    synchronized boolean macText(String text) {
        if (text.length() > 512 || !MacKeyMap.canTypeText(text)) return false;
        text = text.replace("\r\n", "\n");
        if (!running || socket == null) return false;
        if (text.length() > 256 - outgoing.textPending()) return false;
        if (outgoing.size() == 0) notifyAll();
        for (int i = 0; i < text.length(); i++) {
            int[] keys = MacKeyMap.textKeys(text.charAt(i));
            outgoing.text(chord(PAGE_KEYBOARD, keys).array(), keys[0] == MacKeyMap.HID_LALT);
        }
        return true;
    }

    synchronized boolean macTextBusy() {
        return outgoing.textPending() != 0 || SystemClock.uptimeMillis() < macTextUntil;
    }

    synchronized void cancelMacText() {
        outgoing.cancelText();
    }

    synchronized void ringer(boolean ring) {
        if (ringerSet && ringer == ring) return;
        ringer = ring;
        ringerSet = true;
        sendRinger();
    }

    private synchronized void sendRinger() {
        hidKey(0x0B, 0x2E, ringer);
    }

    synchronized void keyboardKey(long nanos, int slot, int page, int usage, boolean down) {
        if (!running || socket == null) return;
        sample(nanos, KEYBOARD_KEY).putInt(slot).putInt(page).putInt(usage).putInt(down ? 1 : 0);
    }

    synchronized void gamepadDevice(int slot, int vendor, int product, String name, String uuid, int flags) {
        if (socket != null) send(devicePacket(GAMEPAD_DEVICE, slot, vendor, product, flags, uuid, name));
    }

    synchronized void keyboardDevice(int slot, android.view.InputDevice device, String uuid, int flags) {
        if (socket == null) return;
        send(devicePacket(KEYBOARD, slot, device == null ? 0 : device.getVendorId(),
                device == null ? 0 : device.getProductId(), flags, uuid, device == null ? null : device.getName()));
    }

    synchronized void screenKeyboard(int slot, String uuid) {
        send(devicePacket(KEYBOARD, slot, 0, 0, 1 | (1 << 9), uuid, "Xlipse Keyboard"));
    }

    synchronized void screenKey(int slot, int usage, boolean shifted) {
        if (shifted) keyboardKey(0, slot, PAGE_KEYBOARD, MacKeyMap.HID_LSHIFT, true);
        keyboardKey(0, slot, PAGE_KEYBOARD, usage, true);
        keyboardKey(0, slot, PAGE_KEYBOARD, usage, false);
        if (shifted) keyboardKey(0, slot, PAGE_KEYBOARD, MacKeyMap.HID_LSHIFT, false);
    }

    synchronized void mouseDevice(int slot, MouseState.Device device) {
        if (!inputReady) return;
        send(device == null ? devicePacket(MOUSE_DEVICE, slot, 0, 0, 0, null, null)
                : devicePacket(MOUSE_DEVICE, slot, device.vendor, device.product, device.flags(), device.uuid, device.name));
    }

    static boolean linkMagic(int magic) {
        if ((magic & 0xFF) != 'I') return false;
        for (int shift = 8; shift < 32; shift += 8) {
            int c = (magic >>> shift) & 0xFF;
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
        }
        return true;
    }

    private static ByteBuffer devicePacket(int magic, int slot, int vendor, int product, int flags, String uuid, String name) {
        ByteBuffer b = ByteBuffer.allocate(188).order(ByteOrder.LITTLE_ENDIAN).putInt(magic).putInt(slot);
        if (name != null) {
            b.putInt(vendor).putInt(product).putInt(flags);
            b.put(uuid.getBytes(java.nio.charset.StandardCharsets.US_ASCII));
            b.position(60);
            b.limit(187);
            java.nio.charset.StandardCharsets.UTF_8.newEncoder().encode(java.nio.CharBuffer.wrap(name), b, true);
        }
        return b;
    }

    synchronized void gamepad(long nanos, int slot, int buttons, float lx, float ly, float rx, float ry, float lt, float rt) {
        if (!running || socket == null) return;
        sample(nanos, GAMEPAD).putInt(slot << 24 | buttons)
                .putFloat(lx).putFloat(ly).putFloat(rx).putFloat(ry).putFloat(lt).putFloat(rt);
    }

    synchronized void gamepadSensor(long nanos, int slot, int sensor, float x, float y, float z) {
        if (!running || socket == null || outgoing.size() > 8) return;
        sample(nanos, GAMEPAD_SENSOR).putInt(slot << 24 | sensor).putFloat(x).putFloat(y).putFloat(z);
    }

    synchronized void gamepadTouch(long nanos, int slot, int contacts, float x, float y, float x2, float y2) {
        if (!running || socket == null) return;
        sample(nanos, GAMEPAD_TOUCH).putInt(slot << 24 | contacts).putFloat(x).putFloat(y).putFloat(x2).putFloat(y2);
    }

    void wheel(float turn) {
        wheel(turn, 0f);
    }

    synchronized void wheel(float dy, float dx) {
        if (!running || socket == null) return;
        packet(WHEEL).putFloat(dy).putFloat(dx).putInt(0).putInt(0);
    }

    synchronized void mouseReport(long nanos, int slot, int buttons, float dx, float dy, float sx, float sy) {
        if (!inputReady) return;
        if (buttons != 0) pressed();
        if (outgoing.size() == 0) notifyAll();
        outgoing.mouse(nanos, MOUSE_REPORT, slot, buttons, dx, dy, sx, sy);
    }

    private ByteBuffer packet(int magic) {
        if (outgoing.size() == 0) notifyAll();
        return outgoing.packet(magic);
    }

    private synchronized void send(ByteBuffer packet) {
        if (socket == null || !running) return;
        if (outgoing.size() == 0) notifyAll();
        outgoing.add(packet.array());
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
        int attempt = 0;
        while (running) {
            boolean notified = false;
            try (HostSocket s = HostSocket.connect(path)) {
                OutputStream out = s.getOutputStream();
                attempt = 0;
                synchronized (this) {
                    if (!running) break;
                    connection++;
                    firstTouch = true;
                    socket = s;
                    output = out;
                    if (DisplayLink.LOADED) packet(NO_PICTURES).putInt(1).putInt(0).putInt(0).putInt(0);
                    packet(CURSOR_OPT_IN).putInt(1).putInt(0).putInt(0).putInt(0);
                    packet(COLOR_OPT_IN).putInt(1).putInt(0).putInt(0).putInt(0);
                }
                sendRinger();
                sensors.seedHostOrientation();
                keyboard.connected();
                gamepad.connected(this);
                LocationLink.attach(context, this);
                listener.onConnection(this, connection);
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
                    } else if (magic == KEYBOARD_LEDS) {
                        keyboard.leds(a, b);
                    } else if (magic == GAMEPAD_LIGHTS) {
                        gamepad.playerLights(this, c, a);
                    } else if (magic == GAMEPAD_COLOR) {
                        gamepad.color(this, c, a);
                    } else if (magic == GAMEPAD_ENABLE) {
                        gamepad.motionEnabled(this, c, a != 0);
                    } else if (magic == GAMEPAD_MOTOR) {
                        gamepad.vibrate(this, c, a, b);
                    } else if (magic == SENSOR_RATE) {
                        if (a == LOCATION_SENSOR) LocationLink.setDemand(context, this, b);
                        else sensors.rate(a, b);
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
                    } else if (magic == COLOR_MATRIX) {
                        byte[] body = new byte[36];
                        in.readFully(body);
                        if (!running) return;
                        ByteBuffer mb = ByteBuffer.wrap(body).order(ByteOrder.LITTLE_ENDIAN);
                        float[] m = new float[9];
                        for (int i = 0; i < 9; i++) m[i] = mb.getFloat();
                        listener.onColorMatrix(this, m);
                    } else if (magic == CURSOR_POS) {
                        int x = (short) (a & 0xFFFF);
                        int y = (short) ((a >>> 16) & 0xFFFF);
                        int w = b & 0xFFFF;
                        int hPx = (b >>> 16) & 0xFFFF;
                        int panelW = c & 0xFFFF;
                        int panelH = (c >>> 16) & 0x7FFF;
                        boolean visible = (c & 0x80000000) != 0;
                        listener.onCursorPos(x, y, w, hPx, panelW, panelH, visible);
                    } else if (magic == FRAME || magic == CURSOR_IMAGE || !linkMagic(magic)) {
                        throw new IOException("unexpected message " + Integer.toHexString(magic));
                    }
                }
            } catch (IOException e) {
            } finally {
                releaseFrameBuffer();
                sensors.off();
                LocationLink.setDemand(context, this, 0);
                synchronized (this) {
                    socket = null;
                    output = null;
                    outbox.reset();
                    inputReady = false;
                }
                keyboard.disconnected();
                gamepad.disconnected(this);
                if (notified) listener.onConnection(this, 0);
            }
            try {
                Thread.sleep(BootWait.retryDelayMs(attempt++, 500));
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
        PanelOutput.Batch batch = null;
        PanelOutput source = null;
        long lastInput = 0;
        PanelOutbox.Text previous = PanelOutbox.Text.NONE;
        while (true) {
            boolean input = false;
            PanelOutbox.Text text = PanelOutbox.Text.NONE;
            try {
                OutputStream out;
                synchronized (this) {
                    if (batch != null) {
                        source.recycle(batch);
                        batch = null;
                    }
                    while (running && outbox.isEmpty()) wait();
                    if (outbox.isEmpty()) return;
                    PanelOutbox.Text next = outgoing.nextText();
                    int gap = next.delayFrom(previous);
                    if (outgoing.size() != 0 && gap != 0) {
                        long delay = lastInput + gap - SystemClock.uptimeMillis();
                        if (delay > 0) {
                            wait(delay);
                            continue;
                        }
                    }
                    source = outbox.next();
                    input = source == outgoing;
                    text = next;
                    batch = source.removeFirst();
                    out = output;
                    if (text != PanelOutbox.Text.NONE) macTextUntil = Long.MAX_VALUE;
                }
                batch.writeTo(out);
                if (input) {
                    previous = text;
                    lastInput = SystemClock.uptimeMillis();
                }
            } catch (InterruptedException e) {
                return;
            } catch (IOException e) {
                if (!running) return;
            } finally {
                if (text != PanelOutbox.Text.NONE) {
                    synchronized (this) { macTextUntil = SystemClock.uptimeMillis() + 240; }
                }
            }
        }
    }
}
