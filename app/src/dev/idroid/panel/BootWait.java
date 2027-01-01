// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;

final class BootWait {
    private BootWait() {}

    static boolean panelReady(boolean connected, boolean ready, boolean bootShown,
                              long connectedMs, long timeoutMs) {
        return connected && (ready || bootShown || connectedMs >= timeoutMs);
    }

    static String rebootRequest(File marker) {
        try {
            String word = new String(Files.readAllBytes(marker.toPath()), StandardCharsets.US_ASCII).trim();
            if ("halt".equals(word) || "restart".equals(word)) return word;
        } catch (IOException ignored) {
        }
        return null;
    }

    static final class DisplayRecovery {
        private long retryAt;

        boolean restart(long now) {
            if (now < retryAt) return false;
            retryAt = now + 180_000;
            return true;
        }
    }

    static final class PanelLoss {
        static final long GRACE_MS = 15_000;
        private long missingSince = -1;

        boolean ended(boolean answering, long now, File marker) {
            if (answering) {
                missingSince = -1;
                return false;
            }
            if (missingSince < 0) missingSince = now;
            return now - missingSince >= GRACE_MS || rebootRequest(marker) != null;
        }
    }

    static boolean exited(Process p, int seconds) throws InterruptedException {
        return await(p, seconds, null);
    }

    static boolean awaitProcess(Process p, int timeoutSeconds, int reapSeconds, Runnable onUnreaped)
            throws InterruptedException {
        try {
            if (!exited(p, timeoutSeconds)) {
                if (!stopAndReap(p, reapSeconds) && onUnreaped != null) onUnreaped.run();
                return false;
            }
            return p.exitValue() == 0;
        } catch (InterruptedException e) {
            if (!stopAndReap(p, reapSeconds) && onUnreaped != null) onUnreaped.run();
            throw e;
        } finally {
            closeStreams(p);
        }
    }

    static boolean stopAndReap(Process p, int reapSeconds) {
        p.destroyForcibly();
        boolean interrupted = false;
        boolean reaped = false;
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(reapSeconds);
        long maxStep = TimeUnit.MILLISECONDS.toNanos(100);
        for (;;) {
            long left = deadline - System.nanoTime();
            if (left <= 0) {
                reaped = !p.isAlive();
                break;
            }
            try {
                if (p.waitFor(Math.min(left, maxStep), TimeUnit.NANOSECONDS)) {
                    reaped = true;
                    break;
                }
            } catch (InterruptedException e) {
                interrupted = true;
            }
        }
        if (interrupted) Thread.currentThread().interrupt();
        return reaped;
    }

    static void closeStreams(Process p) {
        try { p.getInputStream().close(); } catch (IOException ignored) { }
        try { p.getOutputStream().close(); } catch (IOException ignored) { }
        try { p.getErrorStream().close(); } catch (IOException ignored) { }
    }

    static BooleanSupplier logMarker(File log, long from, String marker) {
        return new BooleanSupplier() {
            long checked = from;

            public boolean getAsBoolean() {
                long end = log.length();
                if (end <= checked) return false;
                long start = Math.max(from, checked - marker.length() + 1);
                try (RandomAccessFile r = new RandomAccessFile(log, "r")) {
                    r.seek(start);
                    byte[] bytes = new byte[(int) Math.min(end - start, 65536)];
                    r.readFully(bytes);
                    checked = start + bytes.length;
                    return new String(bytes, StandardCharsets.ISO_8859_1).contains(marker);
                } catch (IOException e) {
                    return false;
                }
            }
        };
    }

    static boolean await(Process p, int seconds, BooleanSupplier ready) throws InterruptedException {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(seconds);
        long step = TimeUnit.MILLISECONDS.toNanos(8);
        for (;;) {
            if (ready != null && ready.getAsBoolean()) return p.isAlive();
            long left = deadline - System.nanoTime();
            if (left <= 0) return ready == null && !p.isAlive();
            if (p.waitFor(Math.min(left, step), TimeUnit.NANOSECONDS)) return ready == null;
            step = Math.min(step * 2, TimeUnit.MILLISECONDS.toNanos(100));
        }
    }

    static long retryDelayMs(int attempt, long maxMs) {
        if (maxMs <= 0) return 0;
        int shift = Math.max(0, Math.min(attempt, 10));
        return Math.min(10L << shift, maxMs);
    }

    static void joinUninterruptibly(Thread worker) {
        boolean interrupted = false;
        while (true) {
            try {
                worker.join();
                break;
            } catch (InterruptedException e) {
                interrupted = true;
            }
        }
        if (interrupted) Thread.currentThread().interrupt();
    }
}
