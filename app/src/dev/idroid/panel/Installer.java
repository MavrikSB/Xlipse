// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.StatFs;
import android.provider.OpenableColumns;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import android.widget.Toast;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class Installer {
    private static final String TAG = "iDroid";
    static final String ACTION = "dev.xlipse.panel.INSTALL";
    private static final ExecutorService worker = Executors.newSingleThreadExecutor();

    private Installer() { }

    static String displayName(Context c, Uri u) {
        if ("file".equals(u.getScheme())) return u.getLastPathSegment();
        try (Cursor cur = c.getContentResolver().query(u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cur != null && cur.moveToFirst() && !cur.isNull(0)) return cur.getString(0);
        } catch (RuntimeException e) {
            Log.w(TAG, "no name for " + u, e);
        }
        return null;
    }

    static void recover(Context c) {
        Device device = Device.current(c);
        if (!device.ios()) return;
        File home = device.home(c);
        worker.execute(() -> {
            try { new InstallJobs(home).recover(); }
            catch (IOException e) { Log.w(TAG, "Cannot recover IPA jobs", e); }
        });
    }

    static void handle(Activity activity, Intent intent) {
        if (intent == null || !ACTION.equals(intent.getAction()) || intent.getClipData() == null) return;
        Context app = activity.getApplicationContext();
        Device device = Device.current(app);
        if (!device.ios()) return;
        File home = device.home(app);
        ClipData clip = intent.getClipData();
        worker.execute(() -> {
            try {
                InstallJobs store = new InstallJobs(home);
                try { store.recover(); }
                catch (IOException e) { Log.w(TAG, "Cannot recover earlier IPA jobs", e); }
                Map<InstallJobs.Job, Uri> queue = new LinkedHashMap<>();
                for (int i = 0; i < clip.getItemCount(); i++) {
                    Uri u = clip.getItemAt(i).getUri();
                    if (u == null) continue;
                    String name = displayName(app, u);
                    InstallJobs.Job j = new InstallJobs.Job(InstallJobs.newId(),
                            name != null ? name : String.valueOf(u.getLastPathSegment()));
                    try {
                        store.save(j, "queued", "");
                        queue.put(j, u);
                    } catch (IOException | RuntimeException e) {
                        Log.e(TAG, "Cannot queue IPA", e);
                        toast(app, app.getString(R.string.ipa_status_error));
                    }
                }
                for (Map.Entry<InstallJobs.Job, Uri> item : queue.entrySet()) {
                    try {
                        install(app, store, item.getKey(), item.getValue());
                    } catch (IOException | RuntimeException e) {
                        Log.e(TAG, "Cannot save IPA result", e);
                        toast(app, app.getString(R.string.ipa_status_error));
                    }
                }
                store.recover();
            } catch (IOException | RuntimeException e) {
                Log.e(TAG, "IPA queue unavailable", e);
                toast(app, app.getString(R.string.ipa_status_error));
            }
        });
        InstallHistory.show(activity);
    }

    private static void install(Context c, InstallJobs store, InstallJobs.Job job, Uri uri) throws IOException {
        File inbox = store.inbox, part = new File(inbox, job.id + ".part");
        File staging = null;
        String failure = null;
        try {
            if (!inbox.isDirectory() && !inbox.mkdirs()) throw new IOException("Cannot create inbox");
            long size = size(c, uri), free = new StatFs(inbox.getPath()).getAvailableBytes();
            if (size > free / 2) {
                failure = c.getString(R.string.ipa_no_space,
                        Setup.bytes(size > Long.MAX_VALUE / 2 ? Long.MAX_VALUE : size * 2), Setup.bytes(free));
            } else {
                store.save(job, "unpacking", "");
                if (!part.mkdir()) throw new IOException("Cannot create staging directory");
                staging = part;
                int found = unpack(c, uri, part, store, job);
                if (found != 0) {
                    failure = c.getString(found < 0 ? R.string.ipa_not_zip : R.string.ipa_no_payload, job.name);
                } else {
                    store.save(job, "waiting", "");
                    if (!part.renameTo(new File(inbox, job.id))) throw new IOException("Cannot publish IPA");
                }
            }
        } catch (IOException | RuntimeException e) {
            Log.e(TAG, "Cannot unpack IPA", e);
            failure = c.getString(R.string.ipa_read_failed, job.name) +
                    (e.getMessage() != null ? " " + e.getMessage() : "");
        }
        if (failure != null) store.fail(job, staging, failure);
        else wake(new File(inbox, ".wake"));
    }

    private static int unpack(Context c, Uri uri, File to, InstallJobs store, InstallJobs.Job job) throws IOException {
        try (InputStream raw = c.getContentResolver().openInputStream(uri)) {
            if (raw == null) throw new IOException("no stream");
            ZipInputStream zip = new ZipInputStream(new BufferedInputStream(raw, 1 << 16));
            boolean any = false, payload = false;
            long last = android.os.SystemClock.elapsedRealtime();
            byte[] buf = new byte[1 << 16];
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                any = true;
                File f = InstallJobs.payloadFile(to, e.getName());
                if (f == null) continue;
                payload = true;
                if (e.isDirectory()) {
                    f.mkdirs();
                    continue;
                }
                f.getParentFile().mkdirs();
                try (OutputStream out = new FileOutputStream(f)) {
                    for (int n; (n = zip.read(buf)) > 0; ) {
                        out.write(buf, 0, n);
                        job.bytes += n;
                        long now = android.os.SystemClock.elapsedRealtime();
                        if (now - last >= 350) {
                            store.save(job, "unpacking", "");
                            last = now;
                        }
                    }
                }
            }
            return !any ? -1 : payload ? 0 : 1;
        }
    }

    private static long size(Context c, Uri u) {
        try (Cursor cur = c.getContentResolver().query(u, new String[] {OpenableColumns.SIZE}, null, null, null)) {
            if (cur != null && cur.moveToFirst() && !cur.isNull(0)) return cur.getLong(0);
        } catch (RuntimeException e) {
            Log.w(TAG, "no size for " + u, e);
        }
        return -1;
    }

    private static void wake(File fifo) {
        try {
            FileDescriptor fd = Os.open(fifo.getPath(), OsConstants.O_WRONLY | OsConstants.O_NONBLOCK, 0);
            try {
                Os.write(fd, new byte[] {'\n'}, 0, 1);
            } finally {
                Os.close(fd);
            }
        } catch (ErrnoException | IOException e) {
            Log.i(TAG, "installer not running (" + e.getMessage() + "): it looks when iOS starts");
        }
    }

    private static void toast(Context c, String text) {
        Log.w(TAG, text);
        new Handler(Looper.getMainLooper()).post(() -> Toast.makeText(c, text, Toast.LENGTH_LONG).show());
    }
}
