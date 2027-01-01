// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

final class SystemDeletion {
    static boolean running;

    private SystemDeletion() { }

    static void resume(Context c) {
        if (!running && Kernel.trash(c).exists()) finish(c.getApplicationContext(), null);
    }

    static void finish(Context app, String failed) {
        running = true;
        final Handler main = new Handler(Looper.getMainLooper());
        new Thread(() -> {
            long before = Setup.freeStorage(app);
            boolean gone = Kernel.finishDeleting(app);
            long freed = Math.max(0, Setup.freeStorage(app) - before);
            main.post(() -> {
                running = false;
                String said = failed != null ? failed
                        : gone ? app.getString(R.string.settings_delete_system_done, Setup.bytes(freed))
                        : app.getString(R.string.settings_delete_system_failed);
                Toast.makeText(app, said, Toast.LENGTH_LONG).show();
            });
        }, "delete system files").start();
    }
}
