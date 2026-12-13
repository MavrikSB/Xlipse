// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.os.FileObserver;

import java.io.File;

final class HomeReady {
    private static final String NAME = "home-ready";

    private static File dir(Context c) {
        return new File(Kernel.home(c), "root/private/var/idroid");
    }

    static void forget(Context c) {
        new File(dir(c), NAME).delete();
    }

    static boolean isSince(Context c, long ms) {
        long at = new File(dir(c), NAME).lastModified();
        long age = System.currentTimeMillis() - at;
        return at != 0 && (age >= ms || age < 0);
    }

    private final File dir;
    private final PanelView panel;
    private final android.app.Activity activity;
    private FileObserver observer;

    HomeReady(Context c, PanelView panel) {
        this.dir = dir(c);
        this.panel = panel;
        this.activity = c instanceof android.app.Activity ? (android.app.Activity) c : null;
    }

    @SuppressWarnings("deprecation")
    synchronized void start() {
        stop();
        dir.mkdirs();
        observer = new FileObserver(dir.getPath(), FileObserver.MOVED_TO | FileObserver.CLOSE_WRITE | FileObserver.CREATE) {
            @Override
            public void onEvent(int event, String path) {
                if (NAME.equals(path)) check();
                else if (SafeModeNotice.NAME.equals(path)
                        && (event & (FileObserver.MOVED_TO | FileObserver.CLOSE_WRITE)) != 0)
                    SafeModeNotice.checkAndShow(activity);
            }
        };
        observer.startWatching();
        check();
    }

    synchronized void stop() {
        if (observer != null) observer.stopWatching();
        observer = null;
    }

    private void check() {
        panel.onReady(new File(dir, NAME).exists());
        SafeModeNotice.checkAndShow(activity);
    }
}
