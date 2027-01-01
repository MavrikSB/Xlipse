// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class WifiScanGate {
    static final long DENIED_BACKOFF_MS = 30_000L;

    private final long backoffMs;
    private boolean hasBackoff;
    private long deniedUntilMs;

    WifiScanGate() {
        this(DENIED_BACKOFF_MS);
    }

    WifiScanGate(long backoffMs) {
        this.backoffMs = backoffMs > 0L ? backoffMs : DENIED_BACKOFF_MS;
    }

    synchronized boolean canQuery(boolean identityAllowed, long nowMs) {
        if (!identityAllowed) return false;
        return !hasBackoff || (nowMs - deniedUntilMs) >= 0L;
    }

    synchronized void onDenied(long nowMs) {
        hasBackoff = true;
        deniedUntilMs = nowMs + backoffMs;
    }

    synchronized void onAllowed() {
        hasBackoff = false;
        deniedUntilMs = 0L;
    }
}
