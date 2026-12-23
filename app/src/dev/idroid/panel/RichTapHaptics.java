// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.content.Context;
import android.os.Build;
import android.util.Log;

import org.lsposed.hiddenapibypass.HiddenApiBypass;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Locale;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;





final class RichTapHaptics extends Haptics {
    private static final int HE_1_MIN_MAJOR = 0x16;

    private final Method create, start, stop;
    private final Constructor<?> player;
    private final ExecutorService worker;
    private final RichTapWorker guard;
    private Object tapPlayer;
    private boolean failed;


    static RichTapHaptics create(Context c) {



        if (Build.VERSION.SDK_INT == 37 && "duchamp".equals(Build.DEVICE)
                && "Xiaomi".equalsIgnoreCase(Build.MANUFACTURER)) return null;
        try {
            return new RichTapHaptics(c);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            return null;
        }
    }

    private RichTapHaptics(Context c) throws ReflectiveOperationException {
        super(c);
        Class<?> effect = Class.forName("android.os.DynamicEffect");
        Class<?> p = Class.forName("android.os.HapticPlayer");
        if (!Boolean.TRUE.equals(p.getMethod("isAvailable").invoke(null)) || !supportsHe1(p))
            throw new ReflectiveOperationException("HE 1 not available");
        create = effect.getMethod("create", String.class);
        player = p.getConstructor(effect);
        start = p.getMethod("start", int.class, int.class, int.class);
        stop = p.getMethod("stop");
        worker = workerOf(p);
        guard = new RichTapWorker(worker, e -> Log.w(TAG, "RichTap worker call", e));
    }


    private static ExecutorService workerOf(Class<?> player) {
        if (Build.VERSION.SDK_INT < 28) return null;
        try {

            for (Field f : HiddenApiBypass.getStaticFields(player)) {
                if (!f.getName().equals("mExcutor")) continue;
                f.setAccessible(true);
                return (ExecutorService) f.get(null);
            }
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "RichTap worker", e);
        }
        return null;
    }

    private static boolean supportsHe1(Class<?> player) throws ReflectiveOperationException {
        try {

            int major = (int) player.getMethod("getMajorVersion").invoke(null);
            return major >= HE_1_MIN_MAJOR && major <= 0xff;
        } catch (NoSuchMethodException e) {

            if (!"Xiaomi".equalsIgnoreCase(Build.MANUFACTURER)) return false;
            Object version = player.getMethod("getVersion").invoke(null);
            return "1.0".equals(version) || "2.0".equals(version);
        }
    }






    private static int frequency(float hz) {
        return Math.round(Math.max(40, Math.min(53, 40 + (hz - 80) * 13 / 120)));
    }

    @Override
    public boolean separateAttacks() { return true; }

    private Object newPlayer(String event) throws ReflectiveOperationException {
        return player.newInstance(create.invoke(null,
                "{\"Metadata\":{\"Version\":1},\"Pattern\":[{\"Event\":" + event + "}]}"));
    }

    @Override
    public void tap(float strength, float hz) {
        if (failed || guard.failed()) {
            super.tap(strength, hz);
            return;
        }
        try {
            tapPlayer = newPlayer(String.format(Locale.ROOT, "{\"Type\":\"transient\",\"RelativeTime\":0,"
                    + "\"Parameters\":{\"Intensity\":%d,\"Frequency\":%d}}",
                    Math.max(1, Math.round(100 * (float) Math.sqrt(strength))), frequency(hz)));
            guard.arm();
            start.invoke(tapPlayer, 1, 0, 255);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            Log.w(TAG, "RichTap tap", e);
            failed = true;
            stopTap();
            super.tap(strength, hz);
        }
    }

    @Override
    public void sustain(float strength, float hz) {




        if (stopTap() && worker != null) {
            try {
                worker.submit(() -> { }).get();
            } catch (InterruptedException | ExecutionException e) {
                Log.w(TAG, "RichTap stop wait", e);
            }
        }
        super.sustain(strength, hz);
    }


    private boolean stopTap() {
        if (tapPlayer == null) return false;
        try {
            guard.arm();
            stop.invoke(tapPlayer);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
            Log.w(TAG, "RichTap stop tap", e);
            failed = true;
        } finally {
            tapPlayer = null;
        }
        return true;
    }
}
