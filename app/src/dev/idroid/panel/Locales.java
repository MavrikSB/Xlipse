// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.UiModeManager;
import android.content.Context;
import android.content.res.Configuration;
import android.os.LocaleList;
import android.text.format.DateFormat;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.TimeUnit;

final class Locales {
    private static final String TAG = "iDroid";

    private Locales() { }

    static void apply(Context c, File root) {
        File fwprep = new File(c.getApplicationInfo().nativeLibraryDir, "libfwprep.so");
        if (!fwprep.exists()) return;
        Context host = host(c);
        List<String> cmd = new ArrayList<>();
        cmd.add(fwprep.getPath());
        cmd.add("locale");
        cmd.add("-root");
        cmd.add(root.getPath());
        LocaleList all = AppLanguage.guestLocales(c);
        Locale l = all.isEmpty() ? Locale.getDefault() : all.get(0);
        cmd.add("-locale");
        cmd.add(iosLocale(l));
        StringBuilder langs = new StringBuilder();
        for (int i = 0; i < all.size(); i++) {
            if (i > 0) langs.append(',');
            langs.append(all.get(i).toLanguageTag());
        }
        if (langs.length() > 0) {
            cmd.add("-languages");
            cmd.add(langs.toString());
        }
        {
            StringBuilder kbs = new StringBuilder();
            for (int i = 0; i < all.size(); i++) {
                Locale k = all.get(i);
                String lang = iosLang(k), region = k.getCountry();
                if (!lang.matches("[a-z]{2,3}") || !region.matches("[A-Z]{2}") || !SIMPLE_KEYBOARDS.contains(lang)) continue;
                if (kbs.length() > 0) kbs.append(',');
                kbs.append(lang).append('_').append(region);
            }
            if (kbs.length() > 0) {
                cmd.add("-keyboards");
                cmd.add(kbs.toString());
            }
        }
        cmd.add("-hour24");
        cmd.add(DateFormat.is24HourFormat(host) ? "yes" : "no");
        cmd.add("-dark");
        switch (host.getSystemService(UiModeManager.class).getNightMode()) {
            case UiModeManager.MODE_NIGHT_YES: cmd.add("yes"); break;
            case UiModeManager.MODE_NIGHT_NO: cmd.add("no"); break;
            default: cmd.add("auto"); break;
        }
        accessibility(host, cmd);
        run(cmd, ProcessBuilder.Redirect.to(new File(root.getParentFile(), "fwprep-locale.log")));
    }

    static void reduceTransparency(Context c, File root, boolean cpu) {
        File fwprep = new File(c.getApplicationInfo().nativeLibraryDir, "libfwprep.so");
        if (!fwprep.exists()) return;
        String last = "";
        try {
            byte[] raw = java.nio.file.Files.readAllBytes(new File(root, "private/var/idroid/locale.json").toPath());
            last = new org.json.JSONObject(new String(raw, java.nio.charset.StandardCharsets.UTF_8))
                    .optString("reducetransparency", "");
        } catch (IOException | org.json.JSONException e) {
        }
        String want = cpu ? "yes" : "no";
        if (want.equals(last) || !cpu && !"yes".equals(last)) return;
        List<String> cmd = new ArrayList<>();
        java.util.Collections.addAll(cmd, fwprep.getPath(), "locale", "-root", root.getPath(),
                "-reducetransparency", want);
        run(cmd, ProcessBuilder.Redirect.appendTo(new File(root.getParentFile(), "fwprep-locale.log")));
    }

    private static final int TIMEOUT_SECONDS = 15;
    private static final int REAP_SECONDS = 5;

    private static void run(List<String> cmd, ProcessBuilder.Redirect log) {
        run(cmd, log, TIMEOUT_SECONDS, REAP_SECONDS);
    }

    static void run(List<String> cmd, ProcessBuilder.Redirect log, int timeoutSeconds, int reapSeconds) {
        Process p = null;
        try {
            Pin.wrap(cmd);
            p = new ProcessBuilder(cmd)
                    .redirectErrorStream(true)
                    .redirectOutput(log)
                    .start();
            if (awaitHelper(p, timeoutSeconds, reapSeconds) && p.exitValue() != 0)
                Log.w(TAG, "fwprep locale failed (files/fwprep-locale.log)");
        } catch (IOException e) {
            Log.w(TAG, "cannot hand Android's locale to iOS", e);
        } finally {
            if (p != null) closeStreams(p);
        }
    }

    static boolean awaitHelper(Process p, int timeoutSeconds, int reapSeconds) {
        boolean interrupted = false;
        boolean exited = false;
        try {
            exited = BootWait.exited(p, timeoutSeconds);
        } catch (InterruptedException e) {
            interrupted = true;
        }
        if (!exited) {
            if (!interrupted) Log.w(TAG, "fwprep locale timed out");
            if (!stopAndReap(p, reapSeconds))
                Log.w(TAG, "fwprep locale did not exit after forced termination");
        }
        if (interrupted) Thread.currentThread().interrupt();
        return exited;
    }

    private static boolean stopAndReap(Process p, int reapSeconds) {
        p.destroyForcibly();
        boolean interrupted = false;
        boolean reaped = false;
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(reapSeconds);
        long maxStep = TimeUnit.MILLISECONDS.toNanos(100);
        for (;;) {
            long left = deadline - System.nanoTime();
            if (left <= 0) {
                reaped = !p.isAlive();
                break;
            }
            try {
                if (p.waitFor(Math.min(left, maxStep), TimeUnit.NANOSECONDS)) {
                    reaped = true;
                    break;
                }
            } catch (InterruptedException e) {
                interrupted = true;
            }
        }
        if (interrupted) Thread.currentThread().interrupt();
        return reaped;
    }

    private static void closeStreams(Process p) {
        try { p.getInputStream().close(); } catch (IOException ignored) { }
        try { p.getOutputStream().close(); } catch (IOException ignored) { }
        try { p.getErrorStream().close(); } catch (IOException ignored) { }
    }

    private static Context host(Context c) {
        Context app = c.getApplicationContext();
        if (app instanceof android.content.ContextWrapper)
            return ((android.content.ContextWrapper) app).getBaseContext();
        return app != null ? app : c;
    }

    private static void accessibility(Context c, List<String> cmd) {
        cmd.add("-textsize");
        cmd.add(textSize(c.getResources().getConfiguration().fontScale));
        android.content.ContentResolver cr = c.getContentResolver();
        float animations = android.provider.Settings.Global.getFloat(cr, android.provider.Settings.Global.ANIMATOR_DURATION_SCALE, 1f);
        cmd.add("-reducemotion");
        cmd.add(animations == 0f ? "yes" : "no");
        if (android.os.Build.VERSION.SDK_INT >= 31) {
            int weight = c.getResources().getConfiguration().fontWeightAdjustment;
            if (weight != Configuration.FONT_WEIGHT_ADJUSTMENT_UNDEFINED) {
                cmd.add("-boldtext");
                cmd.add(weight > 0 ? "yes" : "no");
            }
        }
    }

    static String textSize(float scale) {
        String size;
        if (scale < 0.9f) size = "S";
        else if (scale < 1.07f) size = "L";
        else if (scale < 1.22f) size = "XL";
        else if (scale < 1.4f) size = "XXL";
        else if (scale < 1.65f) size = "XXXL";
        else if (scale < 1.9f) size = "AccessibilityM";
        else size = "AccessibilityL";
        return "UICTContentSizeCategory" + size;
    }

    private static final java.util.Set<String> SIMPLE_KEYBOARDS = new java.util.HashSet<>(java.util.Arrays.asList(
            "en", "de", "fr", "es", "it", "pt", "nl", "sv", "da", "nb", "fi", "pl", "cs", "sk", "hu", "ro",
            "tr", "ru", "uk", "el", "hr", "ca", "id", "ms", "vi"));

    private static String iosLang(Locale l) {
        String lang = l.getLanguage();
        switch (lang) {
            case "in": return "id";
            case "iw": return "he";
            case "ji": return "yi";
            default: return lang;
        }
    }

    static String iosLocale(Locale l) {
        String s = iosLang(l);
        if (s.isEmpty()) s = "en";
        if (!l.getScript().isEmpty()) s += "-" + l.getScript();
        if (!l.getCountry().isEmpty()) s += "_" + l.getCountry();
        return s;
    }
}
