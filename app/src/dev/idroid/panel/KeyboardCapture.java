// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.BitSet;
import java.util.concurrent.CopyOnWriteArraySet;
import java.util.concurrent.atomic.AtomicBoolean;

import moe.shizuku.server.IRemoteProcess;
import moe.shizuku.server.IShizukuService;
import rikka.shizuku.Shizuku;

final class KeyboardCapture {
    private static final String TAG = "iDroid";
    static final String PREF = "capture-keys";

    interface Sink {
        void rawKey(int code, boolean down);
    }

    enum Backend { NONE, SHIZUKU, ROOT }

    enum Status { OFF, WAITING, SHIZUKU, ROOT }

    private static final String PREF_ROOT_OK = "capture-root-ok";
    private static final String PREF_ROOT_REFUSED = "capture-root-refused";
    private static final CopyOnWriteArraySet<KeyboardCapture> live = new CopyOnWriteArraySet<>();
    private static final CopyOnWriteArraySet<Runnable> statusListeners = new CopyOnWriteArraySet<>();

    private final Context context;
    private final Sink sink;
    private final Handler main = new Handler(Looper.getMainLooper());
    private boolean focused;
    private boolean wanted;
    private boolean stopped;
    private Helper helper;
    private boolean launching;
    private int launch;
    private int sessions;
    private volatile int active;
    private final BitSet pressed = new BitSet();

    private final HostPrivilege.Listener privilege = tier -> main.post(this::reconcile);

    KeyboardCapture(Context context, Sink sink) {
        this.context = context.getApplicationContext();
        this.sink = sink;
        HostPrivilege.addListener(privilege);
        live.add(this);
    }

    static boolean enabled(Context c) {
        return prefs(c).getBoolean(PREF, false);
    }

    static void setEnabled(Context c, boolean on) {
        SharedPreferences.Editor e = prefs(c).edit().putBoolean(PREF, on);
        if (on) e.remove(PREF_ROOT_REFUSED);
        e.apply();
        for (KeyboardCapture k : live) k.focus(k.focused);
    }

    static void bridgeChosen(Context c) {
        prefs(c).edit().remove(PREF_ROOT_REFUSED).apply();
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(MacControls.PREFS, Context.MODE_PRIVATE);
    }

    static void addStatusListener(Runnable l) { statusListeners.add(l); }

    static void removeStatusListener(Runnable l) { statusListeners.remove(l); }

    private static void rootAnswer(Context c, boolean granted) {
        prefs(c).edit().putBoolean(PREF_ROOT_OK, granted).putBoolean(PREF_ROOT_REFUSED, !granted).apply();
        new Handler(Looper.getMainLooper()).post(() -> {
            for (Runnable l : statusListeners) l.run();
        });
    }

    static Backend backend(Context c) {
        HostPrivilege.init(c);
        HostPrivilege.Mode mode = HostPrivilege.getMode(c);
        boolean shizuku = mode == HostPrivilege.Mode.SHIZUKU || mode == HostPrivilege.Mode.AUTO;
        if (shizuku && HostPrivilege.isShizukuGranted()) return Backend.SHIZUKU;
        boolean root = mode == HostPrivilege.Mode.ROOT || (mode == HostPrivilege.Mode.AUTO
                && (HostPrivilege.isAutoRootAuthorized() || prefs(c).getBoolean(PREF_ROOT_OK, false)));
        if (root && !prefs(c).getBoolean(PREF_ROOT_REFUSED, false) && HostPrivilege.hasSuBinary()) return Backend.ROOT;
        return Backend.NONE;
    }

    static Status status(Context c) {
        if (HostPrivilege.getMode(c) == HostPrivilege.Mode.OFF) return Status.OFF;
        switch (backend(c)) {
            case SHIZUKU: return Status.SHIZUKU;
            case ROOT: return prefs(c).getBoolean(PREF_ROOT_OK, false) ? Status.ROOT : Status.WAITING;
            default: return Status.WAITING;
        }
    }

    static boolean ready(Context c) {
        Status s = status(c);
        return s == Status.SHIZUKU || s == Status.ROOT;
    }

    void focus(boolean focused) {
        this.focused = focused;
        boolean want = focused && enabled(context);
        if (want != wanted) {
            wanted = want;
            endSession();
        }
        reconcile();
    }

    void stop() {
        stopped = true;
        wanted = false;
        ++launch;
        HostPrivilege.removeListener(privilege);
        live.remove(this);
        closeHelper();
    }

    private void reconcile() {
        if (stopped) return;
        Backend selected = enabled(context) ? backend(context) : Backend.NONE;
        if (helper != null && helper.backend != selected) closeHelper();
        if (helper != null) {
            if (!helper.session(active)) closeHelper(false);
        } else if (wanted && selected != Backend.NONE && !launching) start(selected);
    }

    private void endSession() {
        active = wanted ? ++sessions : 0;
        for (int code = pressed.nextSetBit(0); code >= 0; code = pressed.nextSetBit(code + 1))
            sink.rawKey(code, false);
        pressed.clear();
    }

    private void closeHelper() {
        closeHelper(true);
    }

    private void closeHelper(boolean userInitiated) {
        if (helper != null) {
            if (userInitiated) helper.markUserClosed();
            helper.close();
            helper = null;
        }
        endSession();
    }

    private void start(Backend backend) {
        launching = true;
        int mine = ++launch;
        String exe = new File(context.getApplicationInfo().nativeLibraryDir, "libidroidkeygrab.so").getPath();
        new Thread(() -> {
            Helper h = null;
            try {
                h = backend == Backend.SHIZUKU ? Helper.shizuku(exe, backend) : Helper.root(exe, backend);
            } catch (Throwable t) {
                Log.w(TAG, "Keyboard capture unavailable (" + backend + ")", t);
            }
            Helper started = h;
            main.post(() -> {
                if (mine == launch) launching = false;
                if (started == null) return;
                if (stopped || mine != launch || helper != null) {
                    started.markUserClosed();
                    started.close();
                    return;
                }
                helper = started;
                new Thread(() -> read(started), "idroid-keygrab").start();
                reconcile();
            });
        }, "idroid-keygrab-start").start();
    }

    private void read(Helper h) {
        try {
            try (BufferedReader r = new BufferedReader(new InputStreamReader(h.in, StandardCharsets.US_ASCII))) {
                for (String line; (line = r.readLine()) != null; ) {
                    if (!h.answered) {
                        h.answered = true;
                        if (h.backend == Backend.ROOT) rootAnswer(context, true);
                    }
                    String[] f = line.split(" ");
                    if (f.length != 4 || !f[0].equals("k")) continue;
                    int n = Integer.parseInt(f[1]);
                    if (n != active) continue;
                    int code = Integer.parseInt(f[2]);
                    boolean down = f[3].equals("1");
                    main.post(() -> deliver(h, n, code, down));
                }
            } catch (IOException | NumberFormatException e) {
                Log.w(TAG, "Keyboard capture ended", e);
            }
        } finally {
            if (h.backend == Backend.ROOT && !h.answered && !h.userClosed) rootAnswer(context, false);
            h.close();
        }
        main.post(() -> {
            if (helper != h) return;
            helper = null;
            endSession();
        });
    }

    private void deliver(Helper h, int n, int code, boolean down) {
        if (helper != h || !wanted || n != active) return;
        if (!down && !pressed.get(code)) return;
        pressed.set(code, down);
        sink.rawKey(code, down);
    }

    private static final class Helper {
        final Backend backend;
        final InputStream in;
        final OutputStream out;
        final Runnable kill;
        volatile boolean answered;
        volatile boolean userClosed;
        private final AtomicBoolean closed = new AtomicBoolean();
        private int sent;

        Helper(Backend backend, InputStream in, OutputStream out, Runnable kill) {
            this.backend = backend;
            this.in = in;
            this.out = out;
            this.kill = kill;
        }

        static Helper shizuku(String exe, Backend backend) throws Exception {
            IShizukuService service = IShizukuService.Stub.asInterface(Shizuku.getBinder());
            IRemoteProcess p = service.newProcess(new String[] {exe}, null, null);
            return new Helper(backend, new ParcelFileDescriptor.AutoCloseInputStream(p.getInputStream()),
                    new ParcelFileDescriptor.AutoCloseOutputStream(p.getOutputStream()), () -> {
                        try { p.destroy(); } catch (Exception ignored) { }
                    });
        }

        static Helper root(String exe, Backend backend) throws IOException {
            Process p = new ProcessBuilder("su", "-c", exe).start();
            return new Helper(backend, p.getInputStream(), p.getOutputStream(), p::destroy);
        }

        boolean session(int n) {
            if (n == sent) return true;
            try {
                out.write((n != 0 ? "g " + n + "\n" : "r\n").getBytes(StandardCharsets.US_ASCII));
                out.flush();
                sent = n;
                return true;
            } catch (IOException e) {
                Log.w(TAG, "Keyboard capture: helper gone", e);
                return false;
            }
        }

        void markUserClosed() {
            userClosed = true;
        }

        void close() {
            if (!closed.compareAndSet(false, true)) return;
            try { out.close(); } catch (IOException ignored) { }
            kill.run();
        }
    }
}
