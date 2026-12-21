// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;








final class AudioIdlePolicy {
    
    static final int BASE_HOLD_MS = 100;
    
    static final int MAX_HOLD_MS = 400;
    
    static final int CHURN_WINDOW_MS = 2000;
    
    static final int STABLE_PLAY_MS = 5000;
    
    static final int HOLD_CHUNK_MS = 10;
    
    static final int HOLD_KEEP_MS = 20;

    private long holdMs = BASE_HOLD_MS;
    private boolean holding;
    private long holdDeadlineMs;
    private boolean hasStopped;
    private long lastStopMs;
    private boolean activeTiming;
    private long activeSinceMs;

    long currentHoldMs() {
        return holdMs;
    }

    boolean isHolding() {
        return holding;
    }

    



    long beginHold(long nowMs) {
        if (!holding) {
            holding = true;
            holdDeadlineMs = nowMs + holdMs;
            activeTiming = false;
        }
        return holdDeadlineMs;
    }

    boolean shouldKeepHolding(long nowMs) {
        return holding && nowMs < holdDeadlineMs;
    }

    
    int nextWaitMs(long nowMs, int maxWaitMs) {
        int cap = Math.max(1, maxWaitMs);
        if (!holding) return cap;
        long remaining = holdDeadlineMs - nowMs;
        if (remaining <= 0) return 1;
        return (int) Math.min(cap, remaining);
    }

    
    void onRealAudio(long nowMs) {
        if (holding) {
            holding = false;
            holdDeadlineMs = 0;
            holdMs = Math.min(MAX_HOLD_MS, holdMs * 2L);
            activeSinceMs = nowMs;
            activeTiming = true;
            return;
        }
        if (hasStopped) {
            long sinceStop = nowMs - lastStopMs;
            if (sinceStop >= 0 && sinceStop <= CHURN_WINDOW_MS) {
                holdMs = Math.min(MAX_HOLD_MS, holdMs * 2L);
            } else {
                holdMs = BASE_HOLD_MS;
            }
            hasStopped = false;
            activeSinceMs = nowMs;
            activeTiming = true;
            return;
        }
        if (!activeTiming) {
            activeSinceMs = nowMs;
            activeTiming = true;
            return;
        }
        long activeMs = nowMs - activeSinceMs;
        if (activeMs >= STABLE_PLAY_MS && holdMs > BASE_HOLD_MS) {
            holdMs = Math.max(BASE_HOLD_MS, holdMs / 2L);
            activeSinceMs = nowMs;
        }
    }

    
    void onStopped(long nowMs) {
        holding = false;
        holdDeadlineMs = 0;
        activeTiming = false;
        hasStopped = true;
        lastStopMs = nowMs;
    }

    
    void reset() {
        holdMs = BASE_HOLD_MS;
        holding = false;
        holdDeadlineMs = 0;
        hasStopped = false;
        lastStopMs = 0;
        activeTiming = false;
        activeSinceMs = 0;
    }

    



    static int silencePadFrames(long aheadFrames, int keepFrames) {
        if (keepFrames <= 0) return 0;
        long clampedAhead = Math.max(0L, aheadFrames);
        if (clampedAhead >= keepFrames) return 0;
        return (int) Math.min(keepFrames, keepFrames - clampedAhead);
    }

    
    static boolean isRealAudioRemaining(long realEndFrame, long playedFrames) {
        return realEndFrame > playedFrames;
    }
}
