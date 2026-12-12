// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.media.AudioAttributes;
import android.os.Build;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.util.Log;

import java.util.Locale;

@SuppressWarnings("deprecation")
class Haptics implements HapticDetector.Sink {
    static final String TAG = "iDroidHaptic";
    private static final float SHARP_HZ = 180;
    private static final int[] TAP_EFFECTS = {
        VibrationEffect.EFFECT_TICK, VibrationEffect.EFFECT_CLICK, VibrationEffect.EFFECT_HEAVY_CLICK
    };
    private static final int LONG_MS = 10_000;
    private static final int BEAT_MS = 32;
    private static final int BUMP = 64;
    private static final int TAP_MS = 20;
    private static final AudioAttributes ATTRIBUTES = new AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_GAME)
            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build();

    private final Vibrator vibrator;
    private final boolean amplitude, primitives, lowTick;
    private final int[] tapSupport;
    private final int tapMs;
    private long until;
    private int amplitudeNow;

    static Haptics of(Context c) {
        Haptics h = new Haptics(c);
        if (h.vibrator.hasVibrator() && !h.primitives) {
            Haptics makers = LinearMotorHaptics.create(c);
            if (makers == null) makers = RichTapHaptics.create(c);
            if (makers != null) h = makers;
        }
        Log.i(TAG, "played by " + h.getClass().getSimpleName());
        return h;
    }

    Haptics(Context c) {
        vibrator = (Vibrator) c.getSystemService(Context.VIBRATOR_SERVICE);
        amplitude = vibrator.hasAmplitudeControl();
        primitives = Build.VERSION.SDK_INT >= 30 && vibrator.areAllPrimitivesSupported(
                VibrationEffect.Composition.PRIMITIVE_CLICK, VibrationEffect.Composition.PRIMITIVE_TICK);
        lowTick = primitives && Build.VERSION.SDK_INT >= 31
                && vibrator.areAllPrimitivesSupported(VibrationEffect.Composition.PRIMITIVE_LOW_TICK);
        tapSupport = Build.VERSION.SDK_INT >= 30 && amplitude && !primitives
                ? vibrator.areEffectsSupported(TAP_EFFECTS) : null;
        int ms = TAP_MS;
        if (primitives && Build.VERSION.SDK_INT >= 31) {
            try {
                int[] d = vibrator.getPrimitiveDurations(VibrationEffect.Composition.PRIMITIVE_CLICK);
                if (d.length == 1 && d[0] > 0) ms = Math.min(60, d[0]);
            } catch (RuntimeException ignored) {
            }
        }
        tapMs = ms;
    }

    int tapMs() {
        return tapMs;
    }

    String what() {
        return getClass().getSimpleName() + (primitives ? ", primitives" : "") + (amplitude ? ", amplitude" : "");
    }

    String motor() {
        StringBuilder s = new StringBuilder("motor: ").append(what());
        if (Build.VERSION.SDK_INT < 31) return s.toString();
        s.append(String.format(Locale.ROOT, ", %.0f Hz, Q %.1f", vibrator.getResonantFrequency(), vibrator.getQFactor()));
        int[] ids = {
            VibrationEffect.Composition.PRIMITIVE_CLICK, VibrationEffect.Composition.PRIMITIVE_TICK,
            VibrationEffect.Composition.PRIMITIVE_LOW_TICK, VibrationEffect.Composition.PRIMITIVE_THUD,
            VibrationEffect.Composition.PRIMITIVE_SPIN, VibrationEffect.Composition.PRIMITIVE_QUICK_RISE,
            VibrationEffect.Composition.PRIMITIVE_SLOW_RISE, VibrationEffect.Composition.PRIMITIVE_QUICK_FALL
        };
        String[] names = {"click", "tick", "low tick", "thud", "spin", "quick rise", "slow rise", "quick fall"};
        try {
            boolean[] has = vibrator.arePrimitivesSupported(ids);
            int[] ms = vibrator.getPrimitiveDurations(ids);
            for (int i = 0; i < ids.length; i++)
                s.append(", ").append(names[i]).append(has[i] ? " " + ms[i] + " ms" : " no");
        } catch (RuntimeException e) {
            s.append(", primitives unknown");
        }
        return s.toString();
    }

    private void play(VibrationEffect e) {
        try {
            vibrator.vibrate(e, ATTRIBUTES);
        } catch (RuntimeException x) {
            Log.w(TAG, "vibrate", x);
        }
    }

    private static int amplitude(float strength) {
        return Math.max(1, Math.min(255, Math.round(255 * felt(strength))));
    }

    static float felt(float strength) {
        float s = Math.max(0, Math.min(1, strength));
        return 0.3f + 0.7f * (float) Math.sqrt(s);
    }

    @Override
    public void tap(float strength, float hz) {
        boolean sharp = hz >= SHARP_HZ;
        if (primitives) {
            float scale = felt(strength);
            VibrationEffect.Composition tap = VibrationEffect.startComposition();
            if (sharp) {
                tap.addPrimitive(strength < 0.5f ? VibrationEffect.Composition.PRIMITIVE_TICK
                        : VibrationEffect.Composition.PRIMITIVE_CLICK, scale);
            } else if (lowTick && strength < 0.5f) {
                tap.addPrimitive(VibrationEffect.Composition.PRIMITIVE_LOW_TICK, scale);
            } else {
                tap.addPrimitive(VibrationEffect.Composition.PRIMITIVE_CLICK, scale);
                if (lowTick && strength >= 0.75f)
                    tap.addPrimitive(VibrationEffect.Composition.PRIMITIVE_LOW_TICK, 0.8f * scale);
            }
            play(tap.compose());
            return;
        }
        if (Build.VERSION.SDK_INT >= 29) {
            int tap = strength < 0.45f ? 0 : strength < 0.85f ? 1 : 2;
            if (!amplitude || (tapSupport != null && tapSupport[tap] == Vibrator.VIBRATION_EFFECT_SUPPORT_YES)) {
                play(VibrationEffect.createPredefined(TAP_EFFECTS[tap]));
                return;
            }
        }
        if (amplitude) {
            play(VibrationEffect.createOneShot(sharp ? 8 : 12, amplitude(strength)));
        } else {
            play(VibrationEffect.createOneShot(Math.round(8 + 14 * strength), VibrationEffect.DEFAULT_AMPLITUDE));
        }
    }

    @Override
    public void sustain(float strength, float hz) {
        long now = SystemClock.uptimeMillis();
        int a = amplitude ? amplitude(strength) : VibrationEffect.DEFAULT_AMPLITUDE;
        if (Math.abs(a - amplitudeNow) < 16 && until - now > 2 * HapticDetector.AGAIN_MS) return;
        play(VibrationEffect.createOneShot(LONG_MS, a));
        amplitudeNow = a;
        until = now + LONG_MS;
    }

    @Override
    public void beat(float strength, float hz) {
        long now = SystemClock.uptimeMillis();
        if (!amplitude || until - now <= BEAT_MS) {
            sustainEnd();
            tap(strength, hz);
            return;
        }
        int hold = amplitudeNow;
        int bump = Math.min(255, Math.max(hold + BUMP, amplitude(strength)));
        long ms = Math.max(20, Math.min(BEAT_MS, Math.round(2000 / Math.max(60f, hz))));
        play(VibrationEffect.createWaveform(new long[] {ms, LONG_MS}, new int[] {bump, hold}, -1));
        until = now + ms + LONG_MS;
    }

    @Override
    public void sustainEnd() {
        if (until != 0) vibrator.cancel();
        until = 0;
    }
}
