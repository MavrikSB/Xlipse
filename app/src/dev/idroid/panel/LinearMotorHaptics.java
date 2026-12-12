// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.util.Log;

import java.lang.reflect.Constructor;
import java.lang.reflect.Method;

final class LinearMotorHaptics extends Haptics {
    private static final int CLICK = 1;
    private static final int WEAKEST = 800, STRONGEST = 2400;

    private final Object motor;
    private final Constructor<?> builder;
    private final Method type, strength, setting, async, build, vibrate;
    private boolean failed;

    static LinearMotorHaptics create(Context c) {
        try {
            Class<?> features = Class.forName("com.oplus.content.OplusFeatureConfigManager");
            Object manager = features.getMethod("getInstance").invoke(null);
            if (!Boolean.TRUE.equals(features.getMethod("hasFeature", String.class)
                    .invoke(manager, "oplus.software.vibrator_lmvibrator"))) return null;
            return new LinearMotorHaptics(c);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            return null;
        }
    }

    private LinearMotorHaptics(Context c) throws ReflectiveOperationException {
        super(c);
        motor = c.getSystemService("linearmotor");
        if (motor == null) throw new ReflectiveOperationException("no linear motor");
        Class<?> effect = Class.forName("com.oplus.os.WaveformEffect");
        Class<?> b = Class.forName("com.oplus.os.WaveformEffect$Builder");
        builder = b.getConstructor();
        type = b.getMethod("setEffectType", int.class);
        strength = b.getMethod("setEffectStrength", int.class);
        setting = b.getMethod("setStrengthSettingEnabled", boolean.class);
        async = b.getMethod("setAsynchronous", boolean.class);
        build = b.getMethod("build");
        vibrate = motor.getClass().getMethod("vibrate", effect);
    }

    private static int strength(float s) {
        return Math.round(Math.max(WEAKEST, Math.min(STRONGEST, Math.min(800 + 4000 * s, 1250 + 1250 * s))));
    }

    @Override
    public void tap(float s, float hz) {
        if (failed) {
            super.tap(s, hz);
            return;
        }
        try {
            Object b = builder.newInstance();
            type.invoke(b, CLICK);
            strength.invoke(b, strength(s));
            setting.invoke(b, false);
            async.invoke(b, true);
            vibrate.invoke(motor, build.invoke(b));
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            Log.w(TAG, "linear motor", e);
            failed = true;
            super.tap(s, hz);
        }
    }
}
