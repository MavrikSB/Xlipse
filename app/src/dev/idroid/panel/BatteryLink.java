// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.BatteryManager;
import android.os.Build;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class BatteryLink {
    private static final int MAGIC = 0x54424449;
    private static BatteryLink instance;

    private final Context app;
    private final Object lock = new Object();
    private final java.util.LinkedHashMap<Integer, byte[]> last = new java.util.LinkedHashMap<>();
    private final java.util.LinkedHashSet<Integer> fresh = new java.util.LinkedHashSet<>();
    private LocalSocket socket;
    private boolean started;
    private int pokeGen;

    private BatteryLink(Context c) {
        app = c;
    }

    static File socketPath(Context c) {
        return socketPath(c, Device.current(c));
    }

    private static File socketPath(Context c, Device device) {
        return new File(device.home(c), "battery.sock");
    }

    static synchronized void start(Context c) {
        if (instance == null) instance = new BatteryLink(c.getApplicationContext());
        instance.begin();
    }

    static void poke() {
        BatteryLink link;
        synchronized (BatteryLink.class) {
            link = instance;
        }
        if (link == null) return;
        synchronized (link.lock) {
            link.pokeGen++;
            link.lock.notifyAll();
        }
    }

    static void post(Context c, byte[] record) {
        BatteryLink link;
        synchronized (BatteryLink.class) {
            if (instance == null) instance = new BatteryLink(c.getApplicationContext());
            link = instance;
        }
        link.put(record);
    }

    private void put(byte[] record) {
        int magic = ByteBuffer.wrap(record).order(ByteOrder.LITTLE_ENDIAN).getInt(0);
        synchronized (lock) {
            byte[] was = last.get(magic);
            if (was != null && java.util.Arrays.equals(was, record)) return;
            last.put(magic, record);
            fresh.add(magic);
            lock.notifyAll();
        }
    }

    private void begin() {
        if (started) return;
        BroadcastReceiver receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                publish(intent);
            }
        };
        IntentFilter filter = new IntentFilter(Intent.ACTION_BATTERY_CHANGED);
        if (Build.VERSION.SDK_INT >= 33)
            app.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
        else
            app.registerReceiver(receiver, filter);
        boolean ok = false;
        try {
            Intent now = app.registerReceiver(null, filter);
            if (now != null) publish(now);
            new Thread(this::run, "battery-link").start();
            started = true;
            ok = true;
        } finally {
            if (!ok) {
                try {
                    app.unregisterReceiver(receiver);
                } catch (IllegalArgumentException ignored) {
                }
            }
        }
    }

    static boolean watchOnCharger(Context c) {
        return new File(c.getFilesDir(), "watch-on-charger").exists();
    }

    static void setWatchOnCharger(Context c, boolean on) {
        File f = new File(c.getFilesDir(), "watch-on-charger");
        try {
            if (on) f.createNewFile(); else f.delete();
        } catch (java.io.IOException e) {
            android.util.Log.w("iDroid", "cannot keep the watch's charger setting", e);
        }
        synchronized (BatteryLink.class) {
            if (instance != null) instance.refreshBattery();
        }
    }

    private void refreshBattery() {
        synchronized (lock) {
            if (last.containsKey(MAGIC)) {
                fresh.add(MAGIC);
                lock.notifyAll();
            }
        }
    }

    private void publish(Intent i) {
        int level = i.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
        int scale = i.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
        if (level < 0 || scale <= 0) return;
        int percent = Math.max(0, Math.min(100, level * 100 / scale));
        int status = i.getIntExtra(BatteryManager.EXTRA_STATUS, BatteryManager.BATTERY_STATUS_UNKNOWN);
        int plugged = i.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0);
        BatteryManager bm = app.getSystemService(BatteryManager.class);
        int microamps = bm != null ? bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW) : Integer.MIN_VALUE;
        int current = microamps == Integer.MIN_VALUE ? 0 : Math.abs(microamps / 1000);
        if (status != BatteryManager.BATTERY_STATUS_CHARGING) current = -current;
        int microampHours = bm != null ? bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CHARGE_COUNTER) : Integer.MIN_VALUE;
        int charge = microampHours == Integer.MIN_VALUE || microampHours <= 0 ? -1 : microampHours / 1000;
        int cycles = Build.VERSION.SDK_INT >= 34 ? i.getIntExtra(BatteryManager.EXTRA_CYCLE_COUNT, -1) : -1;
        ByteBuffer b = ByteBuffer.allocate(40).order(ByteOrder.LITTLE_ENDIAN);
        b.putInt(MAGIC);
        b.putInt(percent);
        b.putInt(status);
        b.putInt(plugged);
        b.putInt(i.getBooleanExtra(BatteryManager.EXTRA_PRESENT, true) ? 1 : 0);
        b.putInt(i.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0));
        b.putInt(i.getIntExtra(BatteryManager.EXTRA_VOLTAGE, 0));
        b.putInt(current);
        b.putInt(charge);
        b.putInt(cycles);
        put(b.array());
    }

    private void run() {
        Device device = null;
        int attempt = 0;
        while (true) {
            java.io.ByteArrayOutputStream reports = new java.io.ByteArrayOutputStream();
            LocalSocket s;
            int seenPoke;
            synchronized (lock) {
                while (fresh.isEmpty()) {
                    try {
                        lock.wait();
                    } catch (InterruptedException e) {
                        return;
                    }
                }
                seenPoke = pokeGen;
                s = socket;
                if (s == null) device = Device.current(app);
                Device current = Device.current(app);
                boolean ios = device.ios() && current.ios();
                boolean locationOk = ios || (device == Device.MAC && current == Device.MAC);
                byte[] battery = fresh.contains(MAGIC) ? last.get(MAGIC) : null;
                if (battery != null) {
                    if (device == Device.WATCH && !watchOnCharger(app)) {
                        battery = battery.clone();
                        ByteBuffer b = ByteBuffer.wrap(battery).order(ByteOrder.LITTLE_ENDIAN);
                        b.putInt(8, BatteryManager.BATTERY_STATUS_DISCHARGING);
                        b.putInt(12, 0);
                        b.putInt(28, -Math.abs(b.getInt(28)));
                    }
                    reports.write(battery, 0, battery.length);
                }
                for (java.util.Map.Entry<Integer, byte[]> e : last.entrySet()) {
                    int key = e.getKey();
                    if (key == MAGIC || !fresh.contains(key)) continue;
                    if (key == LocationLink.MAGIC) {
                        if (!locationOk) continue;
                    } else if (!ios) {
                        continue;
                    }
                    byte[] record = e.getValue();
                    reports.write(record, 0, record.length);
                }
                fresh.clear();
                if (reports.size() == 0) continue;
            }
            try {
                if (s == null) s = connect(device);
                OutputStream out = s.getOutputStream();
                reports.writeTo(out);
                out.flush();
                attempt = 0;
            } catch (IOException e) {
                lost(s);
                long delayMs = BootWait.retryDelayMs(attempt++, 1000);
                long deadline = System.nanoTime() + delayMs * 1_000_000L;
                synchronized (lock) {
                    while (pokeGen == seenPoke) {
                        long leftNs = deadline - System.nanoTime();
                        if (leftNs <= 0) break;
                        try {
                            lock.wait(leftNs / 1_000_000L, (int) (leftNs % 1_000_000L));
                        } catch (InterruptedException x) {
                            return;
                        }
                    }
                    if (pokeGen != seenPoke) attempt = 0;
                }
            }
        }
    }

    private LocalSocket connect(Device device) throws IOException {
        LocalSocket s = new LocalSocket();
        try {
            s.connect(new LocalSocketAddress(socketPath(app, device).getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
            if (s.getPeerCredentials().getUid() != android.os.Process.myUid())
                throw new IOException("unexpected battery socket peer");
        } catch (IOException e) {
            s.close();
            throw e;
        }
        synchronized (lock) {
            socket = s;
        }
        new Thread(() -> {
            try {
                InputStream in = new LocalSocketInput(s.getInputStream());
                while (in.read() >= 0) {
                }
            } catch (IOException ignored) {
            }
            lost(s);
        }, "battery-link-watch").start();
        return s;
    }

    private void lost(LocalSocket s) {
        synchronized (lock) {
            if (socket != s) return;
            socket = null;
            fresh.addAll(last.keySet());
            lock.notifyAll();
        }
        if (s != null) {
            try { s.shutdownInput(); } catch (IOException ignored) { }
            try { s.shutdownOutput(); } catch (IOException ignored) { }
            try {
                s.close();
            } catch (IOException ignored) {
            }
        }
    }
}
