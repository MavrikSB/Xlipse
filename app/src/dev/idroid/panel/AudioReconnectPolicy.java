// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class AudioReconnectPolicy {
    static final int FAST_ATTEMPTS = 60;
    static final long FAST_MAX_DELAY_MS = 500L;
    static final long IDLE_DELAY_MS = 2500L;
    static final int LOG_EVERY_FAILURES = 20;

    enum LogLevel {
        NONE,
        SUMMARY,
        FULL
    }

    private int retryAttempt;
    private int failureCount;

    void onSessionReady() {
        retryAttempt = 0;
        failureCount = 0;
    }

    LogLevel recordFailure() {
        int current = failureCount++;
        if (current == 0) return LogLevel.FULL;
        return current % LOG_EVERY_FAILURES == 0 ? LogLevel.SUMMARY : LogLevel.NONE;
    }

    int failureCount() {
        return failureCount;
    }

    long nextDelayMs() {
        int current = retryAttempt++;
        return delayForAttempt(current);
    }

    static long delayForAttempt(int attempt) {
        if (attempt < FAST_ATTEMPTS) return BootWait.retryDelayMs(attempt, FAST_MAX_DELAY_MS);
        return IDLE_DELAY_MS;
    }
}
