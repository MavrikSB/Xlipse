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
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;

public class BackgroundService extends Service {
    static final String STOP_ON_REMOVE = "stopPhoneOnTaskRemoval";
    private static final String CHANNEL = "running";
    private static final int NOTIFICATION = 2;

    static final String BACKGROUND_AUDIO = "background-audio";
    private static final String KEY = "key";
    private static final int CONTROLS_AFTER_MS = 3000;
    private static final int PAUSED_AFTER_MS = 1000;
    private static final int ASKED_MS = 6000;

    private static volatile BackgroundService running;
    private static volatile boolean wanted;

    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable update = this::updateControls;
    private AudioLink audio;
    private MediaSession session;
    private boolean playing;

    static void start(Context c) {
        wanted = true;
        try {
            c.startForegroundService(new Intent(c, WatchActivity.companion ? WatchActivity.KeepAlive.class : BackgroundService.class));
        } catch (RuntimeException e) {
            Log.w("iDroid", "cannot keep iOS running in the background", e);
        }
    }

    static void stop() {
        wanted = false;
        BackgroundService s = running;
        if (s != null) s.stopSelf();
    }

    private static boolean audioWanted(Context c) {
        return Device.current(c).ios()
                && c.getSharedPreferences("panel", MODE_PRIVATE).getBoolean(BACKGROUND_AUDIO, false);
    }

    static boolean keepAudio(AudioLink link, boolean recreated) {
        BackgroundService s = running;
        if (s == null || !audioWanted(s)) return false;
        AudioLink previous = s.audio;
        if (previous != null && previous != link) {
            previous.listen(null);
            previous.stop();
        }
        s.audio = link;
        if (!recreated) link.left();
        link.listen(new AudioLink.Listener() {
            @Override public void onPlaying() {
                s.main.post(() -> {
                    if (s.audio == link) s.audioChanged();
                });
            }
            @Override public void onFocusLost() {
                s.main.post(() -> {
                    if (s.audio == link) s.tap(PanelLink.USAGE_PAUSE);
                });
            }
        });
        s.audioChanged();
        return true;
    }

    static AudioLink takeAudio() {
        BackgroundService s = running;
        AudioLink link = s == null ? null : s.releaseAudio();
        if (link != null) link.returned();
        return link;
    }

    static void audioSettingsChanged() {
        BackgroundService s = running;
        if (s == null) return;
        if (!audioWanted(s)) s.endAudio();
        else if (s.audio != null) s.audio.reconnect();
        s.show();
    }

    private AudioLink releaseAudio() {
        AudioLink link = audio;
        audio = null;
        main.removeCallbacks(update);
        if (link != null) link.listen(null);
        if (session != null) {
            session.release();
            session = null;
            getSystemService(NotificationManager.class).notify(NOTIFICATION, notification());
        }
        return link;
    }

    private void endAudio() {
        AudioLink link = releaseAudio();
        if (link != null) {
            link.listen(null);
            link.stop();
        }
    }

    private void audioChanged() {
        if (audio == null) return;
        main.removeCallbacks(update);
        main.postDelayed(update, session == null ? CONTROLS_AFTER_MS : audio.playing() ? 0 : PAUSED_AFTER_MS);
    }

    private void updateControls() {
        if (audio != null) showControls(audio.playing());
    }

    private void showControls(boolean on) {
        playing = on;
        if (session == null) {
            if (!on) return;
            session = new MediaSession(this, "Xlipse");
            session.setCallback(new MediaSession.Callback() {
                @Override public void onPlay() { tap(PanelLink.USAGE_PLAY); }
                @Override public void onPause() { tap(PanelLink.USAGE_PAUSE); }
                @Override public void onSkipToNext() { tap(PanelLink.USAGE_NEXT); }
                @Override public void onSkipToPrevious() { tap(PanelLink.USAGE_PREVIOUS); }
            }, main);
            session.setActive(true);
        }
        session.setPlaybackState(new PlaybackState.Builder()
                .setActions(PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE
                        | PlaybackState.ACTION_SKIP_TO_NEXT | PlaybackState.ACTION_SKIP_TO_PREVIOUS)
                .setState(playing ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED,
                        PlaybackState.PLAYBACK_POSITION_UNKNOWN, 1f)
                .build());
        getSystemService(NotificationManager.class).notify(NOTIFICATION, notification());
    }

    private void tap(int usage) {
        if (audio == null) return;
        if (session != null && (usage == PanelLink.USAGE_PLAY || usage == PanelLink.USAGE_PAUSE)) {
            main.removeCallbacks(update);
            showControls(usage == PanelLink.USAGE_PLAY);
            main.postDelayed(update, ASKED_MS);
        }
        java.io.File panel = PanelLink.socketPath(this);
        new Thread(() -> {
            try {
                PanelLink.tap(panel, usage);
            } catch (java.io.IOException e) {
                Log.w("iDroid", "media key " + usage + " did not reach iOS", e);
            }
        }, "media-key").start();
    }

    private Notification.Action control(int icon, int label, int usage) {
        return new Notification.Action.Builder(Icon.createWithResource(this, icon), getString(label),
                PendingIntent.getService(this, usage, new Intent(this, BackgroundService.class).putExtra(KEY, usage),
                        PendingIntent.FLAG_IMMUTABLE)).build();
    }

    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(AppLanguage.wrap(base));
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        int key = intent == null ? 0 : intent.getIntExtra(KEY, 0);
        if (key != 0) {
            if (running == this) tap(key);
            else stopSelf(startId);
            return START_NOT_STICKY;
        }
        running = this;
        show();
        if (!wanted) stopSelf();
        return START_NOT_STICKY;
    }

    private void show() {
        if (Build.VERSION.SDK_INT < 34) startForeground(WatchActivity.companion ? 4 : NOTIFICATION, notification());
        else startForeground(WatchActivity.companion ? 4 : NOTIFICATION, notification(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
                | (audioWanted(this) ? ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK : 0));
    }

    private Notification notification() {
        CharSequence title = Device.current(this).words(getString(R.string.running_title));
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL, getString(R.string.running_channel),
                NotificationManager.IMPORTANCE_LOW));
        PendingIntent open = PendingIntent.getActivity(this, 0,
                new Intent(this, WatchActivity.companion ? WatchActivity.class : MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
                PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_launcher_monochrome)
                .setContentTitle(title)
                .setContentText(getString(R.string.running_text))
                .setContentIntent(open)
                .setOngoing(true);
        if (session != null) {
            n.addAction(control(android.R.drawable.ic_media_previous, R.string.media_previous, PanelLink.USAGE_PREVIOUS));
            n.addAction(playing
                    ? control(android.R.drawable.ic_media_pause, R.string.media_pause, PanelLink.USAGE_PAUSE)
                    : control(android.R.drawable.ic_media_play, R.string.media_play, PanelLink.USAGE_PLAY));
            n.addAction(control(android.R.drawable.ic_media_next, R.string.media_next, PanelLink.USAGE_NEXT));
            n.setStyle(new Notification.MediaStyle().setMediaSession(session.getSessionToken())
                    .setShowActionsInCompactView(0, 1, 2));
        }
        return n.build();
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        android.content.Context app = getApplicationContext();
        new Thread(() -> Kernel.shutdown(app), "ios-close").start();
        super.onTaskRemoved(rootIntent);
    }

    @Override
    public void onDestroy() {
        if (running == this) running = null;
        AudioLink link = audio;
        audio = null;
        main.removeCallbacksAndMessages(null);
        if (link != null) {
            link.listen(null);
            link.stop();
        }
        if (session != null) session.release();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
