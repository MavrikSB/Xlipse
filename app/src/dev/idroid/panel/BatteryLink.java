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

import java.io.IOException;
import java.io.OutputStream;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class BatteryLink {
    private static final int MAGIC = 0x54424449;
    private static BatteryLink instance;

    private final Context app;
    private final Object lock = new Object();
    private byte[] last;
    private boolean fresh;
    private LocalSocket socket;
    private boolean started;

    private BatteryLink(Context c) {
        app = c;
    }

    static File socketPath(Context c) {
        return new File(Kernel.home(c), "battery.sock");
    }

    static synchronized void start(Context c) {
        if (instance == null) instance = new BatteryLink(c.getApplicationContext());
        instance.begin();
    }

    private void begin() {
        if (started) return;
        started = true;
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
        Intent now = app.registerReceiver(null, filter);
        if (now != null) publish(now);
        new Thread(this::run, "battery-link").start();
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
            if (instance != null && instance.lastIntent != null) instance.publish(instance.lastIntent);
        }
    }

    private volatile Intent lastIntent;

    private void publish(Intent i) {
        lastIntent = i;
        int level = i.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
        int scale = i.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
        if (level < 0 || scale <= 0) return;
        int percent = Math.max(0, Math.min(100, level * 100 / scale));
        int status = i.getIntExtra(BatteryManager.EXTRA_STATUS, BatteryManager.BATTERY_STATUS_UNKNOWN);
        int plugged = i.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0);
        if (Device.current(app) == Device.WATCH && !watchOnCharger(app)) {
            status = BatteryManager.BATTERY_STATUS_DISCHARGING;
            plugged = 0;
        }
        BatteryManager bm = app.getSystemService(BatteryManager.class);
        int microamps = bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
        int current = microamps == Integer.MIN_VALUE ? 0 : Math.abs(microamps / 1000);
        if (status != BatteryManager.BATTERY_STATUS_CHARGING) current = -current;
        int microampHours = bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CHARGE_COUNTER);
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
        synchronized (lock) {
            last = b.array();
            fresh = true;
            lock.notifyAll();
        }
    }

    private void run() {
        while (true) {
            byte[] report;
            LocalSocket s;
            synchronized (lock) {
                while (!fresh) {
                    try {
                        lock.wait();
                    } catch (InterruptedException e) {
                        return;
                    }
                }
                report = last;
                fresh = false;
                s = socket;
            }
            try {
                if (s == null) s = connect();
                OutputStream out = s.getOutputStream();
                out.write(report);
                out.flush();
            } catch (IOException e) {
                lost(s);
                try {
                    Thread.sleep(1000);
                } catch (InterruptedException x) {
                    return;
                }
            }
        }
    }

    private LocalSocket connect() throws IOException {
        LocalSocket s = new LocalSocket();
        try {
            s.connect(new LocalSocketAddress(socketPath(app).getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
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
                while (s.getInputStream().read() >= 0) {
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
            fresh = true;
            lock.notifyAll();
        }
        if (s != null) {
            try {
                s.close();
            } catch (IOException ignored) {
            }
        }
    }
}
