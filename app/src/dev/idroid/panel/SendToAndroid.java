// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.FileObserver;
import android.os.Handler;
import android.os.HandlerThread;
import android.provider.MediaStore;
import android.util.Log;
import android.webkit.MimeTypeMap;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;











final class SendToAndroid {
    private static final String TAG = "iDroid";
    static final String FOLDER = "Send to Android";
    private static final long PERIOD_MS = 3000;
    private static final String CHANNEL = "ios-files";
    private static SendToAndroid instance;

    private final Context context;
    private final Map<String, String> sizes = new HashMap<>();  
    private Handler handler;
    private String roots;  

    private SendToAndroid(Context c) {
        context = c.getApplicationContext();
    }

    static synchronized void start(Context c) {
        if (instance != null) return;
        instance = new SendToAndroid(c);
        HandlerThread t = new HandlerThread("send-to-android");
        t.start();
        instance.handler = new Handler(t.getLooper());
        instance.handler.post(instance::look);
    }

    private static String version(File f) {
        return f.length() + " " + f.lastModified();
    }

    
    private boolean settled(File f) {
        String now = version(f);
        String before = sizes.put(f.getPath(), now);
        return now.equals(before);
    }

    






    private static final long QUIET_MS = 5 * 60_000L;
    private final Set<String> closed = java.util.Collections.synchronizedSet(new HashSet<>());
    private FileObserver watch;
    private String watched;  
    private long watchedSince;

    @SuppressWarnings("deprecation")  
    private void watch(File dir) {
        if (dir.getPath().equals(watched)) return;
        if (watch != null) watch.stopWatching();
        closed.clear();
        watched = dir.getPath();
        watchedSince = System.currentTimeMillis();
        watch = new FileObserver(watched, FileObserver.CLOSE_WRITE | FileObserver.MOVED_TO | FileObserver.MODIFY
                | FileObserver.CREATE | FileObserver.MOVED_FROM | FileObserver.DELETE
                | FileObserver.DELETE_SELF | FileObserver.MOVE_SELF) {
            @Override
            public void onEvent(int event, String name) {
                if ((event & (FileObserver.DELETE_SELF | FileObserver.MOVE_SELF)) != 0) {
                    
                    
                    handler.post(() -> unwatch());
                    return;
                }
                if (name == null) return;
                if ((event & (FileObserver.CLOSE_WRITE | FileObserver.MOVED_TO)) != 0) closed.add(name);
                else closed.remove(name);  
            }
        };
        watch.startWatching();
    }

    private void unwatch() {
        if (watch != null) watch.stopWatching();
        watch = null;
        watched = null;
        closed.clear();
    }

    private boolean done(File f) {
        
        
        if (IosFiles.writing(f)) return false;
        
        
        if (f.length() == 0 && IosFiles.placeholder(f)) return false;
        if (closed.contains(f.getName())) return true;
        return f.lastModified() < watchedSince && System.currentTimeMillis() - f.lastModified() >= QUIET_MS;
    }

    private void look() {
        try {
            String state = IosFiles.rootsState(context);
            if (!state.equals(roots)) {
                roots = state;
                IosFiles.rootsChanged(context);
            }
            
            if (android.os.Build.VERSION.SDK_INT >= 29) {
                Device device = Device.current(context);  
                File storage = IosFiles.localStorage(context, device);
                if (storage != null) sendFolder(new File(storage, FOLDER));
                copyDownloads(device, storage != null ? new File(storage, "Downloads") : null);
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "send to Android: look failed", e);
        }
        handler.postDelayed(this::look, PERIOD_MS);
    }

    private void sendFolder(File dir) {
        if (!dir.isDirectory() && dir.mkdirs()) {
            dir.setReadable(true, false);
            dir.setWritable(true, false);
            dir.setExecutable(true, false);
        }
        if (!dir.isDirectory()) return;
        watch(dir);
        File[] files = dir.listFiles(File::isFile);
        if (files == null) return;
        for (File f : files) {
            if (f.getName().startsWith(".")) continue;
            if (!settled(f) || !done(f)) continue;  
            String v = version(f);
            Uri u = export(f);
            if (u == null) continue;  
            if (!v.equals(version(f)) || !done(f)) {
                
                context.getContentResolver().delete(u, null, null);
                continue;
            }
            sizes.remove(f.getPath());
            closed.remove(f.getName());
            if (!f.delete()) Log.w(TAG, "send to Android: cannot remove " + f);
            announce(f.getName(), u);
        }
    }

    








    private void copyDownloads(Device d, File dir) {
        android.content.SharedPreferences prefs = context.getSharedPreferences("send-to-android", Context.MODE_PRIVATE);
        String device = d.name();
        String sinceKey = "downloads-since:" + device, doneKey = "downloads-done:" + device;
        long since = prefs.getLong(sinceKey, 0);
        if (since == 0) {
            prefs.edit().putLong(sinceKey, System.currentTimeMillis()).apply();
            return;
        }
        File[] files = dir != null ? dir.listFiles(File::isFile) : null;
        if (files == null) return;
        Set<String> done = new HashSet<>(prefs.getStringSet(doneKey, new HashSet<>()));
        long newest = since, waiting = Long.MAX_VALUE;  
        for (File f : files) {
            long m = f.lastModified();
            if (f.getName().startsWith(".") || m <= since) continue;
            String key = f.getName() + "\n" + version(f);
            if (done.contains(key)) {
                newest = Math.max(newest, m);
                continue;
            }
            if (f.length() == 0 || !settled(f)) {
                waiting = Math.min(waiting, m);
                continue;
            }
            Uri u = export(f);
            if (u == null || !key.equals(f.getName() + "\n" + version(f))) {
                if (u != null) context.getContentResolver().delete(u, null, null);
                waiting = Math.min(waiting, m);  
                continue;
            }
            sizes.remove(f.getPath());
            announce(f.getName(), u);
            done.add(key);
            newest = Math.max(newest, m);
        }
        long mark = waiting == Long.MAX_VALUE ? newest : Math.max(since, Math.min(newest, waiting - 1));
        
        Set<String> kept = new HashSet<>();
        for (String k : done) {
            String[] parts = k.substring(k.indexOf('\n') + 1).split(" ");
            if (parts.length == 2 && Long.parseLong(parts[1]) > mark) kept.add(k);
        }
        prefs.edit().putLong(sinceKey, mark).putStringSet(doneKey, kept).apply();
    }

    static String mime(String name) {
        int dot = name.lastIndexOf('.');
        String m = dot < 0 ? null
                : MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substring(dot + 1).toLowerCase(Locale.ROOT));
        return m != null ? m : "application/octet-stream";
    }

    private Uri export(File f) {
        ContentResolver cr = context.getContentResolver();
        ContentValues v = new ContentValues();
        v.put(MediaStore.MediaColumns.DISPLAY_NAME, f.getName());
        v.put(MediaStore.MediaColumns.MIME_TYPE, mime(f.getName()));
        v.put(MediaStore.MediaColumns.RELATIVE_PATH, "Download/iOS");
        v.put(MediaStore.MediaColumns.IS_PENDING, 1);
        Uri item = null;
        try {
            item = cr.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v);
            if (item == null) return null;
            try (InputStream in = new FileInputStream(f); OutputStream out = cr.openOutputStream(item)) {
                if (out == null) throw new IOException("no stream");
                byte[] buf = new byte[1 << 16];
                for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
            }
            ContentValues done = new ContentValues();
            done.put(MediaStore.MediaColumns.IS_PENDING, 0);
            cr.update(item, done, null, null);
            Log.i(TAG, "send to Android: " + f.getName());
            return item;
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "send to Android: cannot copy " + f, e);
            if (item != null) cr.delete(item, null, null);
            return null;
        }
    }

    private void announce(String name, Uri u) {
        NotificationManager nm = context.getSystemService(NotificationManager.class);
        if (nm == null) return;
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, context.getString(R.string.send_to_android_channel),
                NotificationManager.IMPORTANCE_DEFAULT));
        Intent view = new Intent(Intent.ACTION_VIEW).setDataAndType(u, mime(name))
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        PendingIntent open = PendingIntent.getActivity(context, name.hashCode(), Intent.createChooser(view, name)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK), PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification n = new Notification.Builder(context, CHANNEL)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(context.getString(R.string.send_to_android_received))
                .setContentText(name)
                .setContentIntent(open)
                .setAutoCancel(true)
                .build();
        try {
            nm.notify(("ios-file:" + name).hashCode(), n);
        } catch (SecurityException e) {
            Log.w(TAG, "send to Android: cannot notify", e);
        }
    }
}
