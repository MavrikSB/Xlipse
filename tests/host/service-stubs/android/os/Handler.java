// SPDX-License-Identifier: GPL-3.0-or-later

package android.os;

import java.util.ArrayList;
import java.util.List;

public class Handler {
    private static final List<Runnable> QUEUE = new ArrayList<>();

    public Handler(Looper looper) {}

    public boolean post(Runnable r) {
        synchronized (QUEUE) { QUEUE.add(r); }
        return true;
    }

    public boolean postDelayed(Runnable r, long delayMillis) { return true; }

    public void removeCallbacks(Runnable r) {
        synchronized (QUEUE) { QUEUE.remove(r); }
    }

    public static void drain() {
        List<Runnable> batch;
        synchronized (QUEUE) {
            batch = new ArrayList<>(QUEUE);
            QUEUE.clear();
        }
        for (Runnable r : batch) r.run();
    }

    public static int queued() {
        synchronized (QUEUE) { return QUEUE.size(); }
    }
}
