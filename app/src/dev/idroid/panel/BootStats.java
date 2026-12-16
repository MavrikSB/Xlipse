

package dev.idroid.panel;

final class BootStats {
    final long start;
    long launched = -1, connected = -1, ready = -1, first = -1, last = -1;
    long sampled = -1, fps = -1;
    int displayHz;
    boolean failed, gpu, serviceGpu;
    Process child;

    static boolean requestsGpu(java.util.List<String> command) {
        for (int i = 1; i + 1 < command.size() && command.get(i).startsWith("-"); ) {
            String option = command.get(i++);
            if ("--android-bluetooth".equals(option) || "--usb-bluetooth".equals(option)
                    || "--ble-bridge".equals(option) || "--no-qos-nice".equals(option)) continue;
            String value = command.get(i++);
            if ("--gpu".equals(option) && !value.isEmpty()) return true;
        }
        return false;
    }

    enum Waiting { PREPARATION, PANEL, FRAME, HOME }
    private long offerAt = -1;
    private boolean restarting;

    synchronized void watchPhone(boolean firstBoot) {
        offerAt = start + (firstBoot ? 180_000 : 60_000);
    }

    synchronized void dismissHelp() {
        offerAt = -1;
    }

    synchronized Waiting waiting(long now) {
        if (offerAt < 0 || now < offerAt || ready >= 0 || ended()) return null;
        if (launched < 0) return Waiting.PREPARATION;
        if (connected < 0) return Waiting.PANEL;
        return first < 0 ? Waiting.FRAME : Waiting.HOME;
    }


    synchronized Waiting help(long now) {
        return restarting ? null : waiting(now);
    }

    synchronized boolean beginRestart(long now) {
        Waiting stage = help(now);
        if (stage == null || stage == Waiting.PREPARATION) return false;
        restarting = true;
        return true;
    }

    synchronized void endRestart() { restarting = false; }


    static int optionWidth(String arg) {
        return ("--no-qos-nice".equals(arg)
                || "--pacga-trap".equals(arg)
                || "--avc-decoder".equals(arg)
                || "--hevc-decoder".equals(arg)) ? 1 : 2;
    }



    static boolean requestsGpu(java.util.List<String> command) {
        boolean gpu = false;
        for (int i = 1; i + 1 < command.size(); ) {
            String option = command.get(i++);
            if (!option.startsWith("-")) break;
            if (optionWidth(option) == 1) continue;
            String value = command.get(i++);
            if ("--gpu".equals(option)) gpu = !value.isEmpty();
        }
        return gpu;
    }

    synchronized boolean ended() {
        return failed || (child != null && !child.isAlive());
    }
    private long frames, since;

    BootStats(long now, long baseline) {
        start = since = now;
        frames = baseline;
    }

    synchronized void sample(long now, long count, int hz) {
        if (now <= since) return;
        if (count > frames) {
            if (first < 0) first = now;
            last = now;
        }
        if (now - since >= 500 && count >= frames) {
            fps = Math.round((count - frames) * 1000.0 / (now - since));
            sampled = now;
            displayHz = hz;
        }
        frames = count;
        since = now;
    }

    synchronized void resume(long now, long count) {

        sampled = fps = -1;
        displayHz = 0;
        since = now;
        frames = count;
    }

    synchronized void connection(long now) {
        if (connected < 0) connected = now;
    }

    synchronized void home(long now) {
        if (ready < 0) ready = now;
    }
}
