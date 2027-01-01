// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

public final class AudioReconnectPolicyTest {
    private static void check(boolean ok, String label) {
        if (!ok) throw new AssertionError("FAIL: " + label);
        System.out.println("ok: " + label);
    }

    public static void main(String[] args) {
        check(AudioReconnectPolicy.delayForAttempt(0) == 10L, "attempt 0 waits 10 ms");
        check(AudioReconnectPolicy.delayForAttempt(1) == 20L, "attempt 1 waits 20 ms");
        check(AudioReconnectPolicy.delayForAttempt(5) == 320L, "attempt 5 waits 320 ms");
        check(AudioReconnectPolicy.delayForAttempt(6) == 500L, "attempt 6 caps fast backoff at 500 ms");
        check(AudioReconnectPolicy.delayForAttempt(59) == 500L, "attempt 59 stays in fast boot window");
        check(AudioReconnectPolicy.delayForAttempt(60) == 2500L, "attempt 60 backs off to 2500 ms");

        AudioReconnectPolicy p = new AudioReconnectPolicy();
        p.onSessionReady();
        check(p.nextDelayMs() == 10L, "clean disconnect takes fast 10 ms retry");
        check(p.recordFailure() == AudioReconnectPolicy.LogLevel.FULL,
                "first real failure after clean disconnect still logs FULL");
        check(p.nextDelayMs() == 20L, "second retry advances exponential backoff to 20 ms");

        for (int i = 1; i < AudioReconnectPolicy.LOG_EVERY_FAILURES; i++) {
            if (p.recordFailure() != AudioReconnectPolicy.LogLevel.NONE) {
                throw new AssertionError("FAIL: expected NONE at failure index " + i);
            }
        }
        check(p.recordFailure() == AudioReconnectPolicy.LogLevel.SUMMARY,
                "20th failure logs concise SUMMARY");
        check(p.recordFailure() == AudioReconnectPolicy.LogLevel.NONE,
                "21st failure stays quiet");

        while (p.nextDelayMs() < AudioReconnectPolicy.IDLE_DELAY_MS) {
        }
        check(p.nextDelayMs() == AudioReconnectPolicy.IDLE_DELAY_MS,
                "sustained failures stay at 2500 ms idle backoff");

        p.onSessionReady();
        check(p.failureCount() == 0, "onSessionReady resets failureCount");
        check(p.nextDelayMs() == 10L, "onSessionReady resets retry delay to 10 ms");
        check(p.recordFailure() == AudioReconnectPolicy.LogLevel.FULL,
                "first failure after recovery logs FULL again");

        System.out.println("AudioReconnectPolicyTest passed");
    }
}
