// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.os.PowerManager;
import android.os.StatFs;
import android.provider.Settings;
import android.system.ErrnoException;
import android.system.Os;

import java.io.BufferedReader;
import java.io.Closeable;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.TimeUnit;

final class Setup {
    private static final String PREFS = "setup";
    private static final String DONE = "done", PHANTOM_ADB = "phantom-adb",
            VISION_WARNING_SEEN = "vision-warning-seen", BATTERY_PROMPT_DISMISSED = "battery-prompt-dismissed";

    static long storageNeededWhole(Context c) {
        return Device.current(c).storageNeeded;
    }

    static long storageNeededLocal(Context c) {
        return storageNeededWhole(c) - FirmwareDownload.total(c);
    }

    private static final String[] CPU_REQUIRED = {"atomics"};
    private static final String[] CPU_EMULATED = {"lrcpc", "jscvt", "paca", "pacg", "sha3"};

    private Setup() { }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    private static File macGuideSeenFile(Context c) {
        return new File(Kernel.home(c), "mac-guide-seen");
    }

    static boolean needsMacGuide(Context c) {
        return Device.current(c) == Device.MAC && Kernel.hasFirmware(c) && !macGuideSeenFile(c).exists();
    }

    static boolean needsVisionGuide(Context c) {
        return Device.current(c) == Device.VISION && Kernel.hasFirmware(c)
                && !prefs(c).getBoolean(VISION_WARNING_SEEN, false);
    }

    static boolean needed(Context c) {
        if (!Kernel.hasFirmware(c)) return true;
        if (new File(Kernel.home(c), "setup-by-script").exists()) return false;
        if (needsMacGuide(c)) return true;
        return !prefs(c).getBoolean(DONE, false) || phantom(c) == Phantom.ON;
    }

    static void markDone(Context c, Device shown) {
        SharedPreferences.Editor edit = prefs(c).edit().putBoolean(DONE, true);
        if (shown == Device.VISION) edit.putBoolean(VISION_WARNING_SEEN, true);
        edit.apply();
        if (Device.current(c) == Device.MAC) {
            try {
                macGuideSeenFile(c).createNewFile();
            } catch (IOException ignored) { }
        }
    }

    static boolean firstBoot(Context c) {
        if (!Device.current(c).ios()) return false;
        return !new File(Kernel.home(c), "root/private/var/mobile/Library/SpringBoard/IconState.plist").exists();
    }

    static final class CpuCheck {
        final String missingRequired;
        final String emulated;
        final Boolean pauth;

        CpuCheck(String missingRequired, String emulated, Boolean pauth) {
            this.missingRequired = missingRequired;
            this.emulated = emulated;
            this.pauth = pauth;
        }
    }

    static CpuCheck checkCpu() {
        boolean arm64 = false;
        for (String abi : Build.SUPPORTED_64_BIT_ABIS) arm64 |= abi.equals("arm64-v8a");
        if (!arm64) return new CpuCheck("", null, true);
        List<String> have = new ArrayList<>();
        try (BufferedReader r = new BufferedReader(new FileReader("/proc/cpuinfo"))) {
            for (String line; (line = r.readLine()) != null; ) {
                if (!line.startsWith("Features")) continue;
                for (String f : line.substring(line.indexOf(':') + 1).trim().split("\\s+")) have.add(f);
                break;
            }
        } catch (IOException e) {
            return new CpuCheck(null, null, null);
        }
        if (have.isEmpty()) return new CpuCheck(null, null, null);
        return new CpuCheck(missingFeatures(have, CPU_REQUIRED), missingFeatures(have, CPU_EMULATED),
                have.contains("paca"));
    }

    private static String missingFeatures(List<String> have, String[] features) {
        StringBuilder missing = new StringBuilder();
        for (String f : features)
            if (!have.contains(f)) missing.append(missing.length() > 0 ? ", " : "").append(f);
        return missing.length() > 0 ? missing.toString() : null;
    }

    static synchronized String xclipse() {
        if (xclipseKnown) return xclipseGpu;
        xclipseKnown = true;
        String soc = Build.VERSION.SDK_INT >= 31 ? Build.SOC_MANUFACTURER : "";
        String hw = Build.HARDWARE == null ? "" : Build.HARDWARE.toLowerCase(Locale.ROOT);
        boolean exynos = "samsung".equalsIgnoreCase(soc) || hw.startsWith("s5e") || hw.startsWith("exynos");
        if (!exynos) return null;
        String gpu = glRenderer();
        xclipseGpu = gpu != null && gpu.toLowerCase(Locale.ROOT).contains("xclipse") ? gpu : null;
        return xclipseGpu;
    }

    private static boolean xclipseKnown;
    private static String xclipseGpu;

    private static String glRenderer() {
        android.opengl.EGLDisplay d = android.opengl.EGL14.eglGetDisplay(android.opengl.EGL14.EGL_DEFAULT_DISPLAY);
        if (d == android.opengl.EGL14.EGL_NO_DISPLAY || !android.opengl.EGL14.eglInitialize(d, null, 0, null, 0)) return null;
        android.opengl.EGLContext ctx = android.opengl.EGL14.EGL_NO_CONTEXT;
        android.opengl.EGLSurface surf = android.opengl.EGL14.EGL_NO_SURFACE;
        try {
            int[] attrs = {android.opengl.EGL14.EGL_RENDERABLE_TYPE, android.opengl.EGL14.EGL_OPENGL_ES2_BIT,
                    android.opengl.EGL14.EGL_SURFACE_TYPE, android.opengl.EGL14.EGL_PBUFFER_BIT, android.opengl.EGL14.EGL_NONE};
            android.opengl.EGLConfig[] cfg = new android.opengl.EGLConfig[1];
            int[] n = new int[1];
            if (!android.opengl.EGL14.eglChooseConfig(d, attrs, 0, cfg, 0, 1, n, 0) || n[0] < 1) return null;
            ctx = android.opengl.EGL14.eglCreateContext(d, cfg[0], android.opengl.EGL14.EGL_NO_CONTEXT,
                    new int[] {android.opengl.EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, android.opengl.EGL14.EGL_NONE}, 0);
            surf = android.opengl.EGL14.eglCreatePbufferSurface(d, cfg[0],
                    new int[] {android.opengl.EGL14.EGL_WIDTH, 1, android.opengl.EGL14.EGL_HEIGHT, 1, android.opengl.EGL14.EGL_NONE}, 0);
            if (ctx == android.opengl.EGL14.EGL_NO_CONTEXT || surf == android.opengl.EGL14.EGL_NO_SURFACE
                    || !android.opengl.EGL14.eglMakeCurrent(d, surf, surf, ctx)) return null;
            return android.opengl.GLES20.glGetString(android.opengl.GLES20.GL_RENDERER);
        } finally {
            android.opengl.EGL14.eglMakeCurrent(d, android.opengl.EGL14.EGL_NO_SURFACE, android.opengl.EGL14.EGL_NO_SURFACE,
                    android.opengl.EGL14.EGL_NO_CONTEXT);
            if (surf != android.opengl.EGL14.EGL_NO_SURFACE) android.opengl.EGL14.eglDestroySurface(d, surf);
            if (ctx != android.opengl.EGL14.EGL_NO_CONTEXT) android.opengl.EGL14.eglDestroyContext(d, ctx);
        }
    }

    static String kernelRelease() {
        return Os.uname().release;
    }

    static String kernelMinVersion(Boolean pauth) {
        return Boolean.FALSE.equals(pauth) ? "4.19" : "5.13";
    }

    static boolean kernelOk(Boolean pauth) {
        if (Boolean.FALSE.equals(pauth)) return kernelVersionOk(kernelRelease(), 4, 19);
        try {
            Os.prctl(60 , 0, 0, 0, 0);
            return true;
        } catch (ErrnoException e) {
            return pauth == null && kernelVersionOk(kernelRelease(), 5, 13);
        }
    }

    static boolean kernelVersionOk(String release, int minMajor, int minMinor) {
        String[] v = release.split("[.-]");
        try {
            int major = Integer.parseInt(v[0]), minor = Integer.parseInt(v[1]);
            return major > minMajor || (major == minMajor && minor >= minMinor);
        } catch (RuntimeException e) {
            return true;
        }
    }

    static long totalMemory(Context c) {
        ActivityManager.MemoryInfo m = new ActivityManager.MemoryInfo();
        c.getSystemService(ActivityManager.class).getMemoryInfo(m);
        return m.totalMem;
    }

    static long freeStorage(Context c) {
        return new StatFs(Kernel.home(c).getPath()).getAvailableBytes();
    }

    static long storageNeeded(Context c) {
        long have = Math.max(0L, Math.min(FirmwareDownload.have(c), FirmwareDownload.total(c)));
        return storageNeededWhole(c) - have;
    }

    static int buttonAfterPause(Context c) {
        return FirmwareDownload.hasDownload(c) ? R.string.firmware_resume : R.string.firmware_download;
    }

    static String waitingForWifi(Context c) {
        return c.getString(R.string.firmware_waiting_wifi, c.getString(buttonAfterPause(c)));
    }

    static boolean storageOk(Context c) {
        return storageOk(c, storageNeeded(c));
    }

    static boolean storageOkLocal(Context c) {
        return storageOk(c, storageNeededLocal(c));
    }

    private static boolean storageOk(Context c, long needed) {
        return Kernel.hasFirmware(c) || freeStorage(c) >= needed
                || new File(Kernel.home(c), "setup-ignore-space").exists();
    }

    enum Phantom {
        NONE,
        OFF,
        ADB,
        ON
    }

    static Phantom phantom(Context c) {
        if (Build.VERSION.SDK_INT < 31) return Phantom.NONE;
        final String flag = "settings_enable_monitor_phantom_procs";
        String v = null;
        try {
            v = Settings.Global.getString(c.getContentResolver(), flag);
        } catch (RuntimeException e) {
        }
        if (v == null || v.isEmpty()) v = property("persist.sys.fflag.override." + flag);
        if (!flagOn(v)) return Phantom.OFF;
        return PhantomGuide.computerOnly(Build.VERSION.SDK_INT) && prefs(c).getBoolean(PHANTOM_ADB, false)
                ? Phantom.ADB : Phantom.ON;
    }

    private static boolean flagOn(String v) {
        return v == null || v.isEmpty() || Boolean.parseBoolean(v);
    }

    static void phantomLiftedWithAdb(Context c) {
        prefs(c).edit().putBoolean(PHANTOM_ADB, true).apply();
    }

    static void clearPhantomAdb(Context c) {
        if (prefs(c).getBoolean(PHANTOM_ADB, false))
            prefs(c).edit().remove(PHANTOM_ADB).apply();
    }

    static String phantomSummary(Context c) {
        return phantomSummary(phantom(c));
    }

    static String phantomSummary(Phantom p) {
        switch (p) {
            case NONE: return "not needed";
            case OFF: return "lifted (monitor off)";
            case ADB: return "ADB confirmed (monitor on)";
            default: return "monitor on";
        }
    }

    static final String PHANTOM_ADB_COMMANDS =
            "adb shell device_config set_sync_disabled_for_tests persistent\n"
            + "adb shell device_config put activity_manager max_phantom_processes 2147483647\n"
            + "adb shell settings put global settings_enable_monitor_phantom_procs false";

    static boolean developerOptions(Context c) {
        return Settings.Global.getInt(c.getContentResolver(), Settings.Global.DEVELOPMENT_SETTINGS_ENABLED, 0) != 0;
    }

    static boolean batteryUnrestricted(Context c) {
        return c.getSystemService(PowerManager.class).isIgnoringBatteryOptimizations(c.getPackageName());
    }

    static void requestBatteryUnrestricted(Activity a) {
        try {
            a.startActivity(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                    Uri.parse("package:" + a.getPackageName())));
            return;
        } catch (RuntimeException ignored) { }
        try {
            a.startActivity(new Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS));
            return;
        } catch (RuntimeException ignored) { }
        try {
            a.startActivity(new Intent(Settings.ACTION_SETTINGS));
        } catch (RuntimeException ignored) { }
    }

    static boolean shouldPromptBatteryOnLaunch(Context c) {
        SharedPreferences p = prefs(c);
        boolean unrestricted = batteryUnrestricted(c);
        boolean dismissed = p.getBoolean(BATTERY_PROMPT_DISMISSED, false);
        boolean setupByScript = new File(Kernel.home(c), "setup-by-script").exists();
        BatteryPrompt.LaunchDecision decision = BatteryPrompt.onLaunch(
                unrestricted, dismissed, setupByScript, WatchActivity.companion);
        if (decision.clearDismissed) {
            p.edit().remove(BATTERY_PROMPT_DISMISSED).apply();
        }
        return decision.showPrompt;
    }

    static void dismissBatteryPrompt(Context c) {
        prefs(c).edit().putBoolean(BATTERY_PROMPT_DISMISSED, true).apply();
    }

    private static final long PROPERTY_GRACE_MS = 100L;
    private static final long PROPERTY_WAIT_MS = 1000L;

    private static String property(String name) {
        try {
            Process p = new ProcessBuilder("/system/bin/getprop", name).redirectErrorStream(true).start();
            return readProperty(p, PROPERTY_WAIT_MS);
        } catch (IOException e) {
            return null;
        }
    }

    static String readProperty(Process p, long waitMs) {
        boolean failed = false;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
            String line = r.readLine();
            return line == null ? null : line.trim();
        } catch (IOException e) {
            failed = true;
            return null;
        } finally {
            closeQuietly(p.getOutputStream());
            closeQuietly(p.getInputStream());
            closeQuietly(p.getErrorStream());
            if (failed) p.destroyForcibly();
            else p.destroy();
            try {
                long graceMs = Math.min(waitMs, PROPERTY_GRACE_MS);
                if (!p.waitFor(graceMs, TimeUnit.MILLISECONDS)) {
                    p.destroyForcibly();
                    p.waitFor(waitMs, TimeUnit.MILLISECONDS);
                }
            } catch (InterruptedException e) {
                p.destroyForcibly();
                try {
                    p.waitFor(waitMs, TimeUnit.MILLISECONDS);
                } catch (InterruptedException ignored) {
                }
                Thread.currentThread().interrupt();
            }
        }
    }

    private static void closeQuietly(Closeable c) {
        if (c == null) return;
        try {
            c.close();
        } catch (IOException ignored) {
        }
    }

    static String bytes(long n) {
        return ByteSize.bytes(n);
    }

    static String duration(Context c, long seconds) {
        long minutes = Math.max(1, (seconds + 59) / 60);
        if (minutes < 60) return c.getString(R.string.minutes, (int) minutes);
        return c.getString(R.string.hours_minutes, (int) (minutes / 60), (int) (minutes % 60));
    }
}
