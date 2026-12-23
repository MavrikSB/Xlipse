// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class LockScreen {
    static final String LOCK_PREF = "lock_screen";

    static final long SIDE_BUTTON_MS = 150;
    static final long SIDE_BUTTON_RETRY_MS = 3000;
    static final long LOCK_WANT_TIMEOUT_MS = 30_000;

    static final class LockGate {
        private Boolean wanted;
        private Boolean inFlight;
        private long pressedAt;
        private long wantedAt;

        boolean want(boolean lock, boolean panelKnown, boolean panelOn, long now) {
            wanted = lock;
            wantedAt = now;
            return reconcile(panelKnown, panelOn, now, false);
        }

        boolean reconcile(boolean panelKnown, boolean panelOn, long now) {
            return reconcile(panelKnown, panelOn, now, true);
        }

        boolean reconcile(boolean panelKnown, boolean panelOn, long now, boolean freshReport) {
            if (wanted == null) return false;
            if (now - wantedAt > LOCK_WANT_TIMEOUT_MS) {
                cancel();
                return false;
            }
            if (!panelKnown) return false;
            boolean settling = inFlight != null && now - pressedAt < SIDE_BUTTON_RETRY_MS;
            if (panelOn != wanted) {
                if (inFlight != null && inFlight != wanted && (settling || !freshReport))
                    return false;
                wanted = null;
                inFlight = null;
                return false;
            }
            if (settling && inFlight == wanted) return false;
            inFlight = wanted;
            pressedAt = now;
            return true;
        }

        boolean pending() {
            return wanted != null;
        }

        boolean wantsAwake() {
            return wanted != null && !wanted;
        }

        boolean wantsLocked() {
            return wanted != null && wanted;
        }

        void cancel() {
            wanted = null;
            inFlight = null;
        }
    }

    static boolean lockLinkMayRetire(boolean pending, long retiringForMs) {
        return !pending || retiringForMs > LOCK_WANT_TIMEOUT_MS + SIDE_BUTTON_RETRY_MS;
    }

    private LockScreen() {}
}
