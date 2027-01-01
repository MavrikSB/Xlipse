// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class OrientationLockSyncState {
    static final int MODE_FOLLOW_ANDROID = 0;
    static final int MODE_UNLOCKED_OVERRIDE = 1;
    static final int MODE_LOCKED_PORTRAIT = 2;
    static final int MODE_LOCKED_CURRENT = 3;

    static final long PUSH_ECHO_WINDOW_MS = 3000L;
    static final long IPAD_ORIENTATION_SETTLE_MS = 1000L;
    static final long IPAD_ORIENTATION_FALLBACK_MS = 8000L;
    static final long BOOT_RESTORE_WINDOW_MS = 5000L;

    static final class Decision {
        final int activityMode;
        final boolean shouldPush;
        final boolean pushLocked;
        final long pushDelayMs;
        final boolean unlockFirst;
        final boolean resyncFirst;

        Decision(int activityMode, boolean shouldPush, boolean pushLocked, long pushDelayMs, boolean unlockFirst) {
            this(activityMode, shouldPush, pushLocked, pushDelayMs, unlockFirst, false);
        }

        Decision(int activityMode, boolean shouldPush, boolean pushLocked, long pushDelayMs,
                 boolean unlockFirst, boolean resyncFirst) {
            this.activityMode = activityMode;
            this.shouldPush = shouldPush;
            this.pushLocked = pushLocked;
            this.pushDelayMs = pushDelayMs;
            this.unlockFirst = unlockFirst;
            this.resyncFirst = resyncFirst;
        }
    }

    private final boolean isPad;
    private boolean androidLocked;
    private boolean effectiveLocked;
    private boolean guestReady;
    private boolean hasPendingPush;
    private boolean pendingPushLocked;
    private boolean pushSent;
    private boolean awaitingOrientation;
    private boolean awaitingLift;
    private boolean resyncedWhileLocked;
    private boolean restoringLock;
    private long pendingPushDeadlineMs;
    private boolean homePush;
    private long bootRestoreUntilMs;
    private boolean bootHomeAhead;

    OrientationLockSyncState(boolean isPad, boolean initialAndroidLocked) {
        this.isPad = isPad;
        onFreshBoot(initialAndroidLocked);
    }

    static int parseReport(String text) {
        if (text == null) return -1;
        String trimmed = text.trim();
        if ("1".equals(trimmed)) return 1;
        if ("0".equals(trimmed)) return 0;
        return -1;
    }

    int activityMode() {
        if (!effectiveLocked) {
            return androidLocked ? MODE_UNLOCKED_OVERRIDE : MODE_FOLLOW_ANDROID;
        }
        if (!isPad) {
            return MODE_LOCKED_PORTRAIT;
        }
        return hasPendingPush && !restoringLock ? MODE_FOLLOW_ANDROID : MODE_LOCKED_CURRENT;
    }

    boolean androidLocked() {
        return androidLocked;
    }

    boolean effectiveLocked() {
        return effectiveLocked;
    }

    boolean hasPendingPush() {
        return hasPendingPush;
    }

    long pendingDeadlineMs() {
        return hasPendingPush ? pendingPushDeadlineMs : 0L;
    }

    int syncedAndroid() {
        return hasPendingPush && !restoringLock ? -1 : (androidLocked ? 1 : 0);
    }

    Decision onFreshBoot(boolean currentAndroidLocked) {
        guestReady = false;
        androidLocked = currentAndroidLocked;
        setPending(currentAndroidLocked);
        bootHomeAhead = true;
        return noPush();
    }

    Decision onReattach(boolean currentAndroidLocked, int syncedAndroid, int guestReport) {
        if (syncedAndroid == -1 || guestReport == -1) {
            return onFreshBoot(currentAndroidLocked);
        }
        if ((syncedAndroid == 1) != currentAndroidLocked) {
            onFreshBoot(currentAndroidLocked);
            bootHomeAhead = false;
            return noPush();
        }
        bootHomeAhead = false;
        guestReady = false;
        androidLocked = currentAndroidLocked;
        clearPending();
        effectiveLocked = guestReport == 1;
        if (isPad && effectiveLocked) setRestore();
        return noPush();
    }

    Decision onResumeRunning(boolean currentAndroidLocked, int currentGuestReport,
                             boolean orientationSettled, long nowMs) {
        if (currentAndroidLocked != androidLocked) {
            return onAndroidChanged(currentAndroidLocked, orientationSettled, nowMs);
        }
        if (hasPendingPush) {
            if (pushSent) {
                if (currentGuestReport != -1 && currentGuestReport == (pendingPushLocked ? 1 : 0)) {
                    confirm(nowMs);
                    return noPush();
                }
                if (nowMs < pendingPushDeadlineMs) return noPush();
                if (currentGuestReport != -1) return settleSent(currentGuestReport, nowMs);
            }
            return guestReady ? push(nowMs, orientationSettled) : noPush();
        }
        if (currentGuestReport != -1) return onGuestReport(currentGuestReport == 1, nowMs);
        return noPush();
    }

    Decision onAndroidChanged(boolean currentAndroidLocked, boolean orientationSettled, long nowMs) {
        if (currentAndroidLocked == androidLocked) {
            return noPush();
        }
        androidLocked = currentAndroidLocked;
        setPending(currentAndroidLocked);
        return guestReady ? push(nowMs, orientationSettled) : noPush();
    }

    Decision onHomeReady(boolean orientationSettled, long nowMs) {
        guestReady = true;
        bootRestoreUntilMs = 0L;
        boolean bootHome = bootHomeAhead;
        bootHomeAhead = false;
        if (!hasPendingPush) {
            if (!isPad || !effectiveLocked || orientationSettled) return noPush();
            setRestore();
        }
        homePush = bootHome;
        return push(nowMs, orientationSettled);
    }

    Decision onOrientationSettled(long nowMs) {
        if (!hasPendingPush || !awaitingOrientation) {
            return noPush();
        }
        awaitingOrientation = false;
        if (awaitingLift) {
            resyncedWhileLocked = true;
            return noPush();
        }
        return lockAfterSettle(nowMs, false);
    }

    Decision onGuestReport(boolean guestLocked, long nowMs) {
        if (hasPendingPush && !pushSent && awaitingLift && !guestLocked) {
            awaitingLift = false;
            if (awaitingOrientation) return noPush();
            boolean resync = resyncedWhileLocked;
            resyncedWhileLocked = false;
            return lockAfterSettle(nowMs, resync);
        }
        if (hasPendingPush) {
            if (pushSent && guestLocked == pendingPushLocked) {
                confirm(nowMs);
                return noPush();
            }
            if (!pushSent || nowMs < pendingPushDeadlineMs) {
                return noPush();
            }
            clearPending();
        } else if (nowMs < bootRestoreUntilMs && guestLocked != effectiveLocked) {
            bootRestoreUntilMs = 0L;
            setPending(effectiveLocked);
            return push(nowMs, true);
        }
        if (guestLocked != effectiveLocked) bootRestoreUntilMs = 0L;
        effectiveLocked = guestLocked;
        return noPush();
    }

    Decision onEchoWindowExpired(int guestReport, long nowMs) {
        if (!hasPendingPush || pendingPushDeadlineMs == 0L || nowMs < pendingPushDeadlineMs) {
            return noPush();
        }
        if (!pushSent) {
            onPushFailed();
            return noPush();
        }
        if (guestReport == -1) {
            pendingPushDeadlineMs = 0L;
            return noPush();
        }
        return settleSent(guestReport, nowMs);
    }

    private Decision settleSent(int guestReport, long nowMs) {
        if (guestReport == (pendingPushLocked ? 1 : 0)) {
            confirm(nowMs);
        } else {
            clearPending();
            effectiveLocked = guestReport == 1;
        }
        return noPush();
    }

    void onPushSent(long nowMs) {
        pushSent = true;
        clearWaits();
        pendingPushDeadlineMs = nowMs + PUSH_ECHO_WINDOW_MS;
    }

    void onPushFailed() {
        if (!hasPendingPush) return;
        pushSent = false;
        clearWaits();
        pendingPushDeadlineMs = 0L;
    }

    private Decision push(long nowMs, boolean orientationSettled) {
        pushSent = false;
        clearWaits();
        if (isPad && pendingPushLocked) {
            awaitingLift = true;
            awaitingOrientation = !orientationSettled;
            pendingPushDeadlineMs = nowMs + IPAD_ORIENTATION_FALLBACK_MS + PUSH_ECHO_WINDOW_MS;
            return new Decision(activityMode(), true, true, IPAD_ORIENTATION_FALLBACK_MS, true);
        }
        pendingPushDeadlineMs = nowMs + PUSH_ECHO_WINDOW_MS;
        return new Decision(activityMode(), true, pendingPushLocked, 0L, false);
    }

    private Decision lockAfterSettle(long nowMs, boolean resyncFirst) {
        pendingPushDeadlineMs = nowMs + IPAD_ORIENTATION_SETTLE_MS + PUSH_ECHO_WINDOW_MS;
        return new Decision(activityMode(), true, pendingPushLocked, IPAD_ORIENTATION_SETTLE_MS, false, resyncFirst);
    }

    private void clearWaits() {
        awaitingOrientation = false;
        awaitingLift = false;
        resyncedWhileLocked = false;
    }

    void onUserPress() {
        homePush = false;
        bootRestoreUntilMs = 0L;
    }

    private void setPending(boolean locked) {
        homePush = false;
        bootRestoreUntilMs = 0L;
        effectiveLocked = locked;
        hasPendingPush = true;
        pendingPushLocked = locked;
        pushSent = false;
        clearWaits();
        restoringLock = false;
        pendingPushDeadlineMs = 0L;
    }

    private void setRestore() {
        hasPendingPush = true;
        pendingPushLocked = true;
        pushSent = false;
        clearWaits();
        restoringLock = true;
        pendingPushDeadlineMs = 0L;
    }

    private void confirm(long nowMs) {
        effectiveLocked = pendingPushLocked;
        boolean home = homePush && !restoringLock;
        clearPending();
        bootRestoreUntilMs = home ? nowMs + BOOT_RESTORE_WINDOW_MS : 0L;
    }

    private void clearPending() {
        hasPendingPush = false;
        homePush = false;
        pushSent = false;
        clearWaits();
        restoringLock = false;
        pendingPushDeadlineMs = 0L;
    }

    private Decision noPush() {
        return new Decision(activityMode(), false, false, 0L, false);
    }
}
