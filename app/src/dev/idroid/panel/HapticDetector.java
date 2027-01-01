// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class HapticDetector {
    interface Sink {
        default boolean separateAttacks() { return false; }

        void tap(float strength, float hz);

        void sustain(float strength, float hz);

        void sustainEnd();
    }

    static final int AGAIN_MS = 1000;

    private static final int FLOOR = 250;
    private static final float FULL = 24000;
    private static final int FAINT = 1500;
    private static final int LEAD_MS = 12;
    private static final int RATTLE_MS = 4;
    private static final int QUIET_MS = 8;
    private static final int STEADY_MS = 24;
    private static final int SETTLE_MS = 30;
    private static final int ATTACK_MS = 15;
    private static final int UPDATE_MS = 30;
    private static final float STEADY = 0.7f;
    private static final int SWING_MS = 2;
    private static final float LOWEST_HZ = 60, HIGHEST_HZ = 400;

    private final Sink sink;
    private final int rate;
    private long now;
    private long started = -1;
    private long lastLoud;
    private long lastTap;
    private long lobeStart, lobeTop;
    private int lobePeak, lobeSign;
    private int previousPeak;
    private int tapPeak;
    private boolean sustained;
    private int windowPeak;
    private long windowStart, toldAt;
    private float told, pitch;
    private boolean pendingAttack;
    private int attackPeak;
    private float attackHz;

    HapticDetector(int rate, Sink sink) {
        this.rate = rate;
        this.sink = sink;
    }

    void feed(byte[] pcm, int length) {
        for (int i = 0; i + 1 < length; i += 2) sample((short) (pcm[i] & 0xff | pcm[i + 1] << 8));
    }

    boolean active() { return started >= 0; }

    boolean awaitingAttack() { return pendingAttack; }

    void end() {
        if (started < 0) return;
        if (lobeSign != 0 && tapPeak == 0 && (pendingAttack ? attackHz == 0 : previousPeak == 0)) {
            endLobe(now);
            lobeSign = 0;
        }
        if (pendingAttack) finishAttack();
        else if (tapPeak == 0 && previousPeak > FAINT / 2) tap(previousPeak, pitch);
        if (sustained) sink.sustainEnd();
        started = -1;
    }

    private long ms(int n) { return (long) n * rate / 1000; }

    private void sample(int v) {
        long t = now++;
        int level = Math.abs(v);
        if (level >= FLOOR) lastLoud = t;
        if (started < 0) {
            if (level < FLOOR) return;
            started = lobeStart = lastTap = windowStart = t;
            lobePeak = previousPeak = tapPeak = windowPeak = 0;
            lobeSign = v < 0 ? -1 : 1;
            sustained = false;
            pendingAttack = sink.separateAttacks();
            attackPeak = 0;
            attackHz = 0;
            pitch = 0;
        } else if (t - lastLoud > ms(QUIET_MS)) {
            end();
            return;
        }
        if (!pendingAttack && tapPeak == 0 && previousPeak >= FAINT && t - started >= ms(RATTLE_MS)) tap(previousPeak, pitch);
        int sign = level < FLOOR ? 0 : v < 0 ? -1 : 1;
        if (sign != lobeSign && lobeSign != 0) endLobe(t);
        if (sign != lobeSign) {
            lobeSign = sign;
            lobeStart = t;
            lobePeak = 0;
        }
        if (level > lobePeak) {
            lobePeak = level;
            lobeTop = t;
        }
        windowPeak = Math.max(windowPeak, level);
        if (pendingAttack) {
            if (t - lastLoud > ms(SWING_MS)) {
                finishAttack();
            } else if (t - started >= ms(SETTLE_MS)) {
                if (windowPeak > FAINT / 2 && Math.max(previousPeak, lobePeak) >= STEADY * windowPeak) {
                    pendingAttack = false;
                    tapPeak = windowPeak;
                    sustain(t, windowPeak);
                } else {
                    finishAttack();
                }
            }
            return;
        }
        if (tapPeak != 0 && t - windowStart >= ms(UPDATE_MS)) {
            int latest = Math.max(previousPeak, lobePeak);
            if (sustained) {
                sustain(t, windowPeak);
            } else if (t - lastLoud <= ms(SWING_MS) && latest >= STEADY * windowPeak) {
                sustain(t, latest);
            } else {
                windowPeak = 0;
                windowStart = t;
            }
        }
    }

    private void finishAttack() {
        pendingAttack = false;
        if (windowPeak > FAINT / 2) tap(windowPeak, attackHz);
    }

    private void tap(int peak, float hz) {
        sink.tap(Math.min(1, peak / FULL), hz);
        lastTap = lobeStart;
        tapPeak = peak;
        windowPeak = 0;
        windowStart = now;
    }

    private void sustain(long t, int peak) {
        float strength = Math.min(1, peak / FULL);
        if (!sustained || Math.abs(strength - told) > 0.08f || t - toldAt >= ms(AGAIN_MS)) {
            sink.sustain(strength, pitch);
            told = strength;
            toldAt = t;
        }
        sustained = true;
        windowPeak = 0;
        windowStart = t;
    }

    private void endLobe(long t) {
        float hz = Math.max(LOWEST_HZ, Math.min(HIGHEST_HZ, rate / 4f / Math.max(1, t - lobeTop)));
        pitch = pitch == 0 ? hz : pitch + (hz - pitch) / 8;
        if (pendingAttack) {
            if (lobePeak > attackPeak) {
                attackPeak = lobePeak;
                attackHz = hz;
            }
            previousPeak = lobePeak;
            return;
        }
        boolean first = tapPeak == 0;
        int highest = first ? Math.max(lobePeak, previousPeak) : lobePeak;
        if (first && (highest < FAINT && t - started < ms(LEAD_MS)
                || hz >= HIGHEST_HZ && t - started < ms(RATTLE_MS))) {
            previousPeak = highest;
            return;
        }
        if (first || t - lastTap >= ms(ATTACK_MS) && lobePeak > 2 * previousPeak && !sustained) {
            tap(highest, hz);
        } else if (!sustained && t - lastTap >= ms(STEADY_MS) && lobePeak >= 0.75f * Math.max(tapPeak, previousPeak)) {
            sustain(t, lobePeak);
        }
        previousPeak = lobePeak;
    }
}
