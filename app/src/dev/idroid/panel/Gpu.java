// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.provider.Settings;
import android.util.Log;
import android.view.Display;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

final class Gpu {
    private static final String TAG = "iDroid";
    private static final String SOCKET = "@dev.xlipse.panel.gpu";
    private static final String BUNDLE = "assets/gpu/reims-graphics.bundle/";
    private static final String WATCH_BUNDLE = "assets/gpu-watch/reims-graphics.bundle/";
    private static final String MAC_BUNDLE = "assets/gpu-mac/reims-graphics.bundle/";
    static final String HOST = "libgpuhost.so";
    static final String[] PROGRAMS = {HOST, "libreims_vgpu_compile.so", "libidroidrelay.so"};

    private Gpu() { }

    static final String TURNIP = "libvulkan_freedreno.so";
    private static final String SHIM = "libidroid_vulkan.so";
    private static final String DRIVER = "gpu-driver";

    enum TurnipMode {
        SAFE(R.string.settings_turnip_safe, "TU_DEBUG=noubwc"),
        UBWC_HINT(R.string.settings_turnip_ubwc_hint, "TU_DEBUG=", "FD_DEV_FEATURES=enable_tp_ubwc_flag_hint=1"),
        UBWC(R.string.settings_turnip_ubwc, "TU_DEBUG="),
        SYSMEM(R.string.settings_turnip_sysmem, "TU_DEBUG=sysmem,noubwc");

        private static final String PREF = "turnip_mode";
        final int label;
        private final String[] env;

        TurnipMode(int label, String... env) {
            this.label = label;
            this.env = env;
        }

        static TurnipMode current(Context c) {
            String saved = c.getSharedPreferences("panel", Context.MODE_PRIVATE).getString(PREF, SAFE.name());
            try { return valueOf(saved); }
            catch (IllegalArgumentException e) { return SAFE; }
        }

        void save(Context c) {
            c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit().putString(PREF, name()).apply();
        }
    }

    static List<String> start(Context c, File home, PhoneDisplay display) {
        String libs = c.getApplicationInfo().nativeLibraryDir;
        File host = new File(libs, HOST);
        if (!host.exists() || new File(home, "no-gpu").exists()) return Collections.emptyList();
        File dir = new File(home, "gpu"), log = new File(home, "gpu-host.log");
        new File(dir, "tmp").mkdirs();
        try {
            Device device = Device.current(c);
            File bundleDst = new File(home, "root/System/Library/Extensions/reims-graphics.bundle");
            String bundleAsset = device == Device.WATCH ? WATCH_BUNDLE : device == Device.MAC ? MAC_BUNDLE : BUNDLE;
            if (!installBundle(c, bundleAsset, bundleDst)) {
                boolean hasMacBundle = device == Device.MAC
                        && new File(bundleDst, "Contents/MacOS/reims-graphics").exists();
                if (!hasMacBundle) return Collections.emptyList();
            }
            keepPrevious(log);
            boolean watch = Device.current(c) == Device.WATCH;
            boolean stuck = false;
            for (int pass = 0; pass < (watch ? 2 : 1) && !stuck; pass++)
            for (boolean turnip : drivers(c, home)) {
                boolean small = pass == 1;
                List<String> cmd = new ArrayList<>();
                cmd.add(host.getPath());
                cmd.addAll(driver(c, turnip));
                List<String> flags = Kernel.lines(new File(home, "gpu-host.args"));
                if (flags.isEmpty()) cmd.add("-v"); else cmd.addAll(flags);
                if (device == Device.MAC) {
                    int[] geom = Device.macPanelGeometry(c);
                    Collections.addAll(cmd, "--mode", geom[0] + "x" + geom[1]);
                } else if (display != null) {
                    Collections.addAll(cmd, "--mode", display.mode());
                } else if (device != Device.WATCH) {
                    int[] panel = panel(home);
                    if (panel != null)
                        Collections.addAll(cmd, "--mode", panel[0] + "x" + panel[1]);
                }
                Collections.addAll(cmd, "--display", libs + "/libidroidrelay.so", SOCKET);
                long from = log.length();
                Process p = launch(cmd, dir, log, small);
                if (listens(p, log, from, SOCKET)) {
                    Log.i(TAG, "the GPU's host is up (" + (turnip ? "Turnip" : "the device's driver")
                            + (small ? ", for the apps alone" : "") + ")");
                    remember(c, home, turnip);
                    List<String> o = options(c, home);
                    if (small) Collections.addAll(o, "--gpu-not", "backboardd");
                    return o;
                }
                boolean ended = end(p);
                Log.w(TAG, "the GPU's host did not start with " + (turnip ? "Turnip" : "the device's driver"));
                if (!ended) { stuck = true; break; }
            }
            Log.w(TAG, "no GPU's host (files/gpu-host.log): drawing on the CPU");
        } catch (IOException | InterruptedException e) {
            Log.w(TAG, "no GPU's host: drawing on the CPU", e);
        }
        return Collections.emptyList();
    }

    enum Probe { YES, APPS, NO_HOST, REFUSED }

    static Probe probe(Context c) {
        File host = new File(c.getApplicationInfo().nativeLibraryDir, HOST);
        if (!host.exists()) return Probe.NO_HOST;
        File home = Kernel.home(c);
        File dir = new File(home, "gpu"), log = new File(home, "gpu-probe.log");
        new File(dir, "tmp").mkdirs();
        log.delete();
        try {
            boolean watch = Device.current(c) == Device.WATCH;
            boolean stuck = false;
            for (int pass = 0; pass < (watch ? 2 : 1) && !stuck; pass++)
            for (boolean turnip : drivers(c, null)) {
                List<String> cmd = new ArrayList<>();
                cmd.add(host.getPath());
                cmd.addAll(driver(c, turnip));
                Collections.addAll(cmd, "-v", SOCKET + "-probe");
                long from = log.length();
                Process p = launch(cmd, dir, log, pass == 1);
                boolean up = listens(p, log, from, SOCKET + "-probe");
                boolean ended = end(p);
                if (up) {
                    remember(c, home, turnip);
                    return pass == 1 ? Probe.APPS : Probe.YES;
                }
                if (!ended) { stuck = true; break; }
            }
            Log.w(TAG, "the GPU's host did not start (files/gpu-probe.log)");
        } catch (IOException | InterruptedException e) {
            Log.w(TAG, "the GPU's host did not start", e);
        }
        return Probe.REFUSED;
    }

    private static List<Boolean> drivers(Context c, File home) {
        boolean carried = carriesTurnip(c);
        boolean last = carried && home != null
                && Kernel.lines(new File(home, DRIVER)).equals(java.util.Arrays.asList("turnip", stamp(c)));
        List<Boolean> order = new ArrayList<>();
        order.add(last);
        if (carried) order.add(!last);
        return order;
    }

    static boolean carriesTurnip(Context c) {
        File libs = new File(c.getApplicationInfo().nativeLibraryDir);
        return new File(libs, TURNIP).exists() && new File(libs, SHIM).exists();
    }

    private static List<String> driver(Context c, boolean turnip) {
        List<String> o = new ArrayList<>();
        if (!turnip) return o;
        for (String env : TurnipMode.current(c).env) Collections.addAll(o, "--env", env);
        Collections.addAll(o, "--driver", c.getApplicationInfo().nativeLibraryDir);
        return o;
    }

    private static void remember(Context c, File home, boolean turnip) {
        if (home == null) return;
        String record = (turnip ? "turnip" : "system") + "\n" + stamp(c) + "\n";
        try (OutputStream out = new FileOutputStream(new File(home, DRIVER))) {
            out.write(record.getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (IOException e) {
            Log.w(TAG, "cannot record the GPU's driver", e);
        }
    }

    private static String stamp(Context c) {
        long installed = 0;
        try {
            installed = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).lastUpdateTime;
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            Log.w(TAG, "no package info", e);
        }
        return installed + " " + android.os.Build.FINGERPRINT;
    }

    private static boolean end(Process p) throws InterruptedException {
        p.destroy();
        if (p.waitFor(3, java.util.concurrent.TimeUnit.SECONDS)) return true;
        p.destroyForcibly();
        return p.waitFor(3, java.util.concurrent.TimeUnit.SECONDS);
    }

    private static Process launch(List<String> cmd, File dir, File log, boolean small) throws IOException {
        ProcessBuilder b = new ProcessBuilder(cmd)
                .directory(dir)
                .redirectErrorStream(true)
                .redirectOutput(ProcessBuilder.Redirect.appendTo(log));
        b.environment().put("HOME", dir.getPath());
        if (small) b.environment().put("M2V_SMALL_FLOOR", "1");
        b.environment().put("TMPDIR", new File(dir, "tmp").getPath());
        return b.start();
    }

    private static boolean listens(Process p, File log, long from, String socket)
            throws InterruptedException {
        String ready = "gpu-host: listening on " + socket + "\n";
        for (int i = 0; i < 150; i++) {
            boolean said = says(log, from, ready);
            if (!p.isAlive()) return false;
            if (said) return true;
            Thread.sleep(100);
        }
        return false;
    }

    private static int[] panel(File home) {
        int w = 0, h = 0;
        for (String line : Kernel.lines(new File(home, "root/System/Library/Caches/idroid/identity"))) {
            try {
                if (line.startsWith("panel_width=")) w = Integer.parseInt(line.substring(12).trim());
                else if (line.startsWith("panel_height=")) h = Integer.parseInt(line.substring(13).trim());
            } catch (NumberFormatException ignored) {
                return null;
            }
        }
        return w > 0 && h > 0 ? new int[]{w, h} : null;
    }

    static String probeDetail(Context c, Probe outcome) {
        StringBuilder detail = new StringBuilder();
        if (outcome != Probe.NO_HOST) {
            File log = new File(Kernel.home(c), "gpu-probe.log");
            try (RandomAccessFile r = new RandomAccessFile(log, "r")) {
                byte[] b = new byte[(int) Math.min(r.length(), 65536)];
                r.readFully(b);
                for (String line : new String(b, java.nio.charset.StandardCharsets.UTF_8).split("\n")) {
                    line = line.trim();
                    if (!line.contains("the device is below the runtime floor: it lacks")
                            && !line.contains("the device is below the runtime's floor: it lacks")
                            && !line.startsWith("gpu-host:")) continue;
                    int limit = Math.min(1024, 4096 - detail.length() - (detail.length() > 0 ? 1 : 0));
                    if (limit < 2) break;
                    if (detail.length() > 0) detail.append('\n');
                    detail.append(line.length() > limit ? line.substring(0, limit - 1) + "…" : line);
                    if (detail.length() >= 4096) break;
                }
            } catch (IOException e) {
            }
        }
        return outcome.name() + "\n" + (detail.length() == 0
                ? c.getString(R.string.gpu_detail_missing) : detail.toString());
    }

    private static List<String> options(Context c, File home) {
        List<String> o = new ArrayList<>();
        Collections.addAll(o, "--gpu", SOCKET);
        File cameraProvider = new File(home, "root/System/Library/MediaCapture/ISP.mediacapture");
        if (!cameraProvider.isFile())
            Collections.addAll(o, "--gpu-not", "cameracaptured");
        boolean feedback = Device.current(c) == Device.PHONE && feedbackPaths(c);
        if (Device.current(c) != Device.MAC) {
            if (!feedback) Collections.addAll(o, "--guest-env", "CA_DISABLE_PRECOMPILED_PIPELINES=1");
            Collections.addAll(o, "--guest-env", "CA_DISABLE_COMPRESSED_CG_IMAGES=1");
        }
        if (!feedback) Collections.addAll(o, "--guest-env", "RB_DISABLE_GPU=1");
        Collections.addAll(o, "--guest-env", "CA_DISABLE_COMPUTE_BLUR=1",
                "--guest-env", "CA_DISABLE_BACKDROP_COMPUTE=1");
        float allowed = allowedRate(c, false);
        if (steady(c)) allowed = Math.min(allowed, 60);
        if (allowed >= 10) Collections.addAll(o, "--refresh", String.valueOf(Math.round(allowed)));
        return o;
    }

    static boolean steady(Context c) {
        return new File(c.getFilesDir(), "ios-60hz").exists();
    }

    static void setSteady(Context c, boolean on) {
        keep(new File(c.getFilesDir(), "ios-60hz"), on);
    }

    static boolean feedbackPaths(Context c) {
        return new File(c.getFilesDir(), "ios-gpu-feedback").exists();
    }

    static void setFeedbackPaths(Context c, boolean on) {
        keep(new File(c.getFilesDir(), "ios-gpu-feedback"), on);
    }

    static void keepPrevious(File log) {
        File prev = new File(log.getParentFile(), log.getName().replace(".log", ".prev.log"));
        prev.delete();
        if (log.exists() && !log.renameTo(prev)) log.delete();
    }

    static boolean feedbackRefused(Context c) {
        if (!feedbackPaths(c)) return false;
        int refused = 0;
        for (String line : Kernel.lines(new File(Kernel.home(c), "gpu-host.log")))
            if (line.contains("pipeline refused: client") && line.contains(" backboardd,")) refused++;
        return refused >= 2;
    }

    private static void keep(File f, boolean on) {
        try {
            if (on) f.createNewFile(); else f.delete();
        } catch (IOException e) {
            Log.w(TAG, "cannot keep the setting " + f.getName(), e);
        }
    }

    static float allowedRate(Context c, boolean saver) {
        float allowed = 0;
        Display d = c.getSystemService(DisplayManager.class).getDisplay(Display.DEFAULT_DISPLAY);
        if (d == null) return 0;
        float peak = Settings.System.getFloat(c.getContentResolver(), "peak_refresh_rate", 0);
        if (saver) peak = Math.min(peak == 0 ? 60 : peak, 60);
        float active = d.getMode().getRefreshRate();
        for (Display.Mode m : d.getSupportedModes())
            if (m.getPhysicalWidth() == d.getMode().getPhysicalWidth()
                    && m.getPhysicalHeight() == d.getMode().getPhysicalHeight()
                    && (peak == 0 || m.getRefreshRate() <= peak + 1))
                allowed = Math.max(allowed, m.getRefreshRate());
        if (allowed == 0) allowed = peak == 0 ? active : Math.min(active, peak);
        return allowed;
    }

    private static boolean installBundle(Context c, String from, File to) throws IOException {
        boolean any = false;
        try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
            for (Enumeration<? extends ZipEntry> all = apk.entries(); all.hasMoreElements(); ) {
                ZipEntry e = all.nextElement();
                if (e.isDirectory() || !e.getName().startsWith(from)) continue;
                any = true;
                File f = new File(to, e.getName().substring(from.length()));
                if (!f.getCanonicalPath().startsWith(to.getCanonicalPath() + File.separator)) continue;
                f.getParentFile().mkdirs();
                try (InputStream in = apk.getInputStream(e)) {
                    byte[] bytes = readAll(in);
                    if (f.exists() && f.length() == bytes.length && java.util.Arrays.equals(bytes, readAll(f))) continue;
                    File fresh = new File(f.getPath() + ".new");
                    try (OutputStream out = new FileOutputStream(fresh)) {
                        out.write(bytes);
                    }
                    if (!fresh.renameTo(f)) throw new IOException("cannot put " + f + " in place");
                }
            }
        }
        return any;
    }

    private static byte[] readAll(InputStream in) throws IOException {
        java.io.ByteArrayOutputStream all = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) all.write(buf, 0, n);
        return all.toByteArray();
    }

    private static byte[] readAll(File f) throws IOException {
        try (InputStream in = new java.io.FileInputStream(f)) {
            return readAll(in);
        }
    }

    private static boolean says(File log, long from, String what) {
        try (RandomAccessFile r = new RandomAccessFile(log, "r")) {
            r.seek(Math.min(from, r.length()));
            byte[] b = new byte[(int) Math.min(r.length() - r.getFilePointer(), 65536)];
            r.readFully(b);
            return new String(b, java.nio.charset.StandardCharsets.ISO_8859_1).contains(what);
        } catch (IOException e) {
            return false;
        }
    }
}
