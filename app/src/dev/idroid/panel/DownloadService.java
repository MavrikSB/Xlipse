// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.drawable.Icon;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import android.net.Uri;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;
import android.widget.Toast;

import java.io.IOException;

public final class DownloadService extends Service {
    static final String START = "dev.xlipse.panel.download.START", PAUSE = "dev.xlipse.panel.download.PAUSE";
    static final String CLEAN = "dev.xlipse.panel.download.CLEAN", ANY_NETWORK = "anyNetwork";
    private static final String CHANNEL = "download";
    private static final int NOTIFICATION = 1;

    private static FirmwareDownload running;
    private static volatile FirmwareInstall installing;
    private static volatile boolean localRun;
    private static volatile boolean cancelled;
    private static boolean cleaning;
    private volatile Device device;
    private static long cleanupRequestedUntil;
    static boolean cleaning() {
        return cleaning || android.os.SystemClock.uptimeMillis() < cleanupRequestedUntil;
    }
    static void clean(Context c, Device device) {
        if (running != null || cleaning()) return;
        cleanupRequestedUntil = android.os.SystemClock.uptimeMillis() + 2000;
        try {
            if (c.startService(new Intent(c, DownloadService.class).setAction(CLEAN)
                    .putExtra("model", device.key())) != null) return;
        } catch (RuntimeException e) {
            Log.w("iDroid", "Could not request unfinished install cleanup", e);
        }
        cleanupRequestedUntil = 0;
        Toast.makeText(c, R.string.staging_failed, Toast.LENGTH_LONG).show();
    }
    static boolean localRunning() { return localRun; }
    static void startLocal(Context c, Uri uri) {
        c.startService(new Intent(c, DownloadService.class).setAction(START).setData(uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
    }
    private final Handler main = new Handler(Looper.getMainLooper());
    private PowerManager.WakeLock wake;
    private WifiManager.WifiLock wifi;

    static void start(Context c, boolean anyNetwork) {
        c.startService(new Intent(c, DownloadService.class).setAction(START).putExtra(ANY_NETWORK, anyNetwork));
    }

    static void pause(Context c) {
        c.startService(new Intent(c, DownloadService.class).setAction(PAUSE));
    }

    static boolean running() {
        return running != null;
    }

    static boolean installing() {
        return installing != null;
    }

    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(AppLanguage.wrap(base));
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? null : intent.getAction();
        if (PAUSE.equals(action)) {
            if (cleaning) return START_NOT_STICKY;
            if (localRun) { cancelled = true; if (installing != null) installing.stop(); return START_NOT_STICKY; }
            if (installing != null) return START_NOT_STICKY;
            if (running != null) running.stop();
            else stopSelf();
            return START_NOT_STICKY;
        }
        final Uri local = intent == null ? null : intent.getData();
        final boolean cleanup = CLEAN.equals(action);
        if (cleanup) cleanupRequestedUntil = 0;
        final Device pinned = device = Device.current(this);
        if (running == null) {
            cleaning = cleanup;
            localRun = !cleanup && local != null;
        }
        if (running == null && !cleanup && local == null)
            FirmwareDownload.status.total = pinned.downloadTotal();
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q)
                startForeground(NOTIFICATION, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
            else
                startForeground(NOTIFICATION, notification());
        } catch (RuntimeException e) {
            Log.w("iDroid", "firmware download: not let into the foreground", e);
        }
        if (running != null) return START_NOT_STICKY;
        final FirmwareDownload d = new FirmwareDownload(this,
                intent != null && intent.getBooleanExtra(ANY_NETWORK, false));
        running = d;
        cancelled = false;
        wake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "iDroid:download");
        wake.acquire();
        wifi = getSystemService(WifiManager.class).createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "iDroid:download");
        if (local == null && !cleanup) wifi.acquire();
        new Thread(() -> {
            try {
                if (cleanup) {
                    int notice = clearStaging(intent.getStringExtra("model"));
                    main.post(() -> Toast.makeText(this, notice, Toast.LENGTH_LONG).show());
                } else if (local != null) {
                    installing = new FirmwareInstall(this, local, pinned);
                    if (!cancelled && !Kernel.hasFirmware(this)) installing.run();
                } else {
                    if (!FirmwareDownload.downloaded(this, pinned)) d.run();
                    else FirmwareDownload.status.phase = FirmwareDownload.Phase.DONE;
                    if (!cancelled && FirmwareDownload.status.phase == FirmwareDownload.Phase.DONE
                            && !Kernel.hasFirmware(this, pinned)) {
                        installing = new FirmwareInstall(this, pinned);
                        if (!cancelled) installing.run();
                    }
                }
            } finally {
                main.post(() -> {
                    main.removeCallbacks(update);
                    if (running == d) running = null;
                    localRun = false;
                    cleaning = false;
                    if (wake.isHeld()) wake.release();
                    if (wifi.isHeld()) wifi.release();
                    stopForeground(STOP_FOREGROUND_REMOVE);
                    getSystemService(NotificationManager.class).cancel(NOTIFICATION);
                    stopSelf();
                });
            }
        }, "firmware download").start();
        if (!cleanup) main.postDelayed(update, 1000);
        return START_NOT_STICKY;
    }

    @Override
    public void onTimeout(int startId, int fgsType) {
        cancelled = true;
        FirmwareDownload download = running;
        FirmwareInstall install = installing;
        running = null;
        installing = null;
        main.removeCallbacks(update);
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
        if (install != null) install.stop();
        if (download != null) download.stop();
    }

    private int clearStaging(String model) {
        synchronized (Kernel.class) {
            Device device = Device.current(this);
            if (!device.key().equals(model) || Kernel.hasFirmware(this)) return R.string.staging_changed;
            try {
                FirmwareStaging.clear(device.home(this));
                return R.string.staging_cleared;
            } catch (IOException | RuntimeException e) {
                Log.w("iDroid", "Could not clean unfinished install", e);
                return R.string.staging_failed;
            }
        }
    }
    private final Runnable update = new Runnable() {
        @Override
        public void run() {
            if (running == null) return;
            if (Device.current(DownloadService.this) != device) {
                Log.w("iDroid", "firmware work stopped: the app became another device");
                FirmwareDownload download = running;
                FirmwareInstall install = installing;
                if (download != null) download.stop();
                if (install != null) install.stop();
                return;
            }
            getSystemService(NotificationManager.class).notify(NOTIFICATION, notification());
            main.postDelayed(this, 1000);
        }
    };

    private Notification notification() {
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.notification_channel),
                NotificationManager.IMPORTANCE_LOW));
        FirmwareDownload.Status s = FirmwareDownload.status;
        boolean install = installing != null;
        String text;
        int permille;
        if (cleaning) {
            text = getString(R.string.staging_working);
            permille = 0;
        } else if (install) {
            FirmwareInstall.Status i = FirmwareInstall.status;
            permille = (int) (i.done * 1000 / FirmwareInstall.total());
            text = FirmwareInstall.stepText(this, FirmwareInstall.status.step) + " · " + permille / 10 + " % · " + FirmwareInstall.progressDetail(this);
        } else if (localRun) {
            permille = 0;
            text = Device.current(this).words(getString(R.string.local_install)).toString();
        } else {
            long total = s.total;
            permille = total > 0 ? (int) (s.done * 1000 / total) : 0;
            if (s.phase == FirmwareDownload.Phase.WAITING && s.metered) text = Setup.waitingForWifi(this);
            else text = getString(R.string.firmware_progress, Setup.bytes(s.done), Setup.bytes(total));
            if (s.phase == FirmwareDownload.Phase.DOWNLOADING && s.speed > 0)
                text += " · " + getString(R.string.firmware_speed, Setup.bytes((long) s.speed),
                        Setup.duration(this, (long) ((total - s.done) / s.speed)));
        }
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, SetupActivity.class)
                        .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent pause = PendingIntent.getService(this, 1,
                new Intent(this, DownloadService.class).setAction(PAUSE), PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(Device.current(this).words(getString(cleaning ? R.string.firmware_title
                        : install || localRun ? R.string.notification_title_install : R.string.notification_title)))
                .setContentText(text)
                .setProgress(1000, permille, cleaning)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(open);
        if (!cleaning && (!install || localRun))
            b.addAction(new Notification.Action.Builder(
                    Icon.createWithResource(this, R.drawable.ic_launcher_monochrome),
                    getString(localRun ? R.string.local_cancel : R.string.firmware_pause), pause).build());
        return b.build();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
