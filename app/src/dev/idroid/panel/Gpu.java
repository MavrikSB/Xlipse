

package dev.idroid.panel;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.provider.Settings;
import android.util.Log;
import android.view.Display;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

final class Gpu {
    private static final String TAG = "iDroid";
    private static final String SOCKET = "@dev.xlipse.panel.gpu";
    private static final String BUNDLE = "assets/gpu/reims-graphics.bundle/";
    private static final String WATCH_BUNDLE = "assets/gpu-watch/reims-graphics.bundle/";
    private static final String MAC_BUNDLE = "assets/gpu-mac/reims-graphics.bundle/";
    static final String HOST = "libgpuhost.so";
    static final String DRIVER = "gpu-driver";
    static final String[] PROGRAMS = {HOST, "libreims_vgpu_compile.so", "libidroidrelay.so"};

    private Gpu() { }

    static boolean supportsHost() {
        return Build.VERSION.SDK_INT >= 30;
    }

    static List<String> start(Context c, File home, PhoneDisplay display, boolean enableCamera) {
        if (!supportsHost()) return Collections.emptyList();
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
            boolean fast = device.ios() && fastPathsThisBoot(c);
            boolean stuck = false;
            for (int pass = 0; pass < (watch ? 2 : 1) && !stuck; pass++) {
                boolean small = pass == 1;
                List<String> cmd = new ArrayList<>();
                cmd.add(host.getPath());
                List<String> flags = Kernel.lines(new File(home, "gpu-host.args"));
                if (flags.isEmpty()) cmd.add("-v"); else cmd.addAll(flags);
                if (fast) {
                    Collections.addAll(cmd, "--env", "XLIPSE_GPU_FAST=1");
                    File maskFile = new File(home, "gpu-fast-mask");
                    if (maskFile.exists()) {
                        List<String> maskLines = Kernel.lines(maskFile);
                        if (!maskLines.isEmpty())
                            Collections.addAll(cmd, "--env", "XLIPSE_GPU_FAST_MASK=" + maskLines.get(0).trim());
                    }
                }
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
                    Log.i(TAG, "the GPU's host is up on the Xclipse" + (small ? ", for the apps alone" : ""));
                    if (device == Device.PHONE) {
                        try { PosterCache.refresh(new File(home, "root")); } catch (IOException e) { Log.w(TAG, "cannot refresh wallpaper thumbnails", e); }
                    }
                    List<String> o = options(c, home, enableCamera);
                    if (small) Collections.addAll(o, "--gpu-not", "backboardd");
                    return o;
                }
                boolean ended = end(p);
                Log.w(TAG, "the GPU's host did not start on the Xclipse");
                if (!ended) stuck = true;
            }
            Log.w(TAG, "no GPU's host (files/gpu-host.log): drawing on the CPU");
        } catch (IOException | InterruptedException e) {
            Log.w(TAG, "no GPU's host: drawing on the CPU", e);
        }
        return Collections.emptyList();
    }

    enum Probe {
        YES, EXPERIMENTAL, APPS, SERVICES, NO_HOST, REFUSED;

        boolean cpuRendering() {
            return this == SERVICES || this == NO_HOST || this == REFUSED;
        }
    }

    static Probe probe(Context c) {
        if (!supportsHost()) return Probe.NO_HOST;
        File host = new File(c.getApplicationInfo().nativeLibraryDir, HOST);
        if (!host.exists()) return Probe.NO_HOST;
        File home = Kernel.home(c);
        File dir = new File(home, "gpu"), log = new File(home, "gpu-probe.log");
        new File(dir, "tmp").mkdirs();
        log.delete();
        try {
            boolean watch = Device.current(c) == Device.WATCH;
            boolean stuck = false;
            for (int pass = 0; pass < (watch ? 2 : 1) && !stuck; pass++) {
                List<String> cmd = new ArrayList<>();
                cmd.add(host.getPath());
                Collections.addAll(cmd, "-v", SOCKET + "-probe");
                long from = log.length();
                Process p = launch(cmd, dir, log, pass == 1);
                boolean up = listens(p, log, from, SOCKET + "-probe");
                boolean ended = end(p);
                if (up) return pass == 1 ? Probe.APPS : Probe.YES;
                if (!ended) stuck = true;
            }
            Log.w(TAG, "the GPU's host did not start (files/gpu-probe.log)");
        } catch (IOException | InterruptedException e) {
            Log.w(TAG, "the GPU's host did not start", e);
        }
        return Probe.REFUSED;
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

    static boolean cpuChosen(Context c) {
        return false;
    }

    static void chooseCpu(Context c, boolean on) {
    }

    static boolean cpuAllowed(Context c, File home) {
        return false;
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

    private static List<String> options(Context c, File home, boolean enableCamera) {
        List<String> o = new ArrayList<>();
        Collections.addAll(o, "--gpu", SOCKET);
        File cameraProvider = new File(home, "root/System/Library/MediaCapture/ISP.mediacapture");
        if (!enableCamera || !cameraProvider.isFile())
            Collections.addAll(o, "--gpu-not", "cameracaptured");
        boolean feedback = Device.current(c) == Device.PHONE && feedbackPaths(c);
        if (Device.current(c) != Device.MAC) {
            if (!feedback) Collections.addAll(o, "--system-env", "CA_DISABLE_PRECOMPILED_PIPELINES=1");
            Collections.addAll(o, "--system-env", "CA_DISABLE_COMPRESSED_CG_IMAGES=1");
        }
        if (!feedback) Collections.addAll(o, "--system-env", "RB_DISABLE_GPU=1");
        Collections.addAll(o, "--system-env", "CA_DISABLE_COMPUTE_BLUR=1",
                "--system-env", "CA_DISABLE_BACKDROP_COMPUTE=1",
                "--system-env", "CA_DISABLE_COMPUTE_COPY_BASE_MIP=1",
                "--system-env", "CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1");
        float allowed = allowedRate(c, false);
        int limit = RefreshMode.current(c).hz;
        if (limit > 0 && allowed > limit) allowed = limit;
        if (allowed >= 10) Collections.addAll(o, "--refresh", String.valueOf(Math.round(allowed)));
        return o;
    }

    static boolean feedbackPaths(Context c) {
        return new File(c.getFilesDir(), "ios-gpu-feedback").exists();
    }

    static void setFeedbackPaths(Context c, boolean on) {
        keep(new File(c.getFilesDir(), "ios-gpu-feedback"), on);
    }

    private static final String FAST = "ios-gpu-fast", FAST_OFF = "ios-gpu-fast-off", FAST_TRIAL = "ios-gpu-fast-trial", FAST_UNDONE = "ios-gpu-fast-undone";

    static boolean fastPaths(Context c) {
        return !new File(c.getFilesDir(), FAST_OFF).exists();
    }

    static void setFastPaths(Context c, boolean on) {
        keep(new File(c.getFilesDir(), FAST), on);
        keep(new File(c.getFilesDir(), FAST_OFF), !on);
        keep(new File(c.getFilesDir(), FAST_TRIAL), false);
        if (on) keep(new File(c.getFilesDir(), FAST_UNDONE), false);
    }

    static boolean fastPathsUndone(Context c) {
        return new File(c.getFilesDir(), FAST_UNDONE).exists();
    }

    private static boolean fastPathsThisBoot(Context c) {
        if (!fastPaths(c)) return false;
        File trial = new File(c.getFilesDir(), FAST_TRIAL);
        if (trial.exists()) {
            Log.w(TAG, "the last boot with the newest GPU paths never reached the Home Screen: they are off again");
            keep(new File(c.getFilesDir(), FAST), false);
            keep(new File(c.getFilesDir(), FAST_OFF), true);
            keep(trial, false);
            keep(new File(c.getFilesDir(), FAST_UNDONE), true);
            return false;
        }
        keep(trial, true);
        return true;
    }

    static void fastBooted(Context c) {
        File trial = new File(c.getFilesDir(), FAST_TRIAL);
        if (trial.exists()) keep(trial, false);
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

    enum RefreshMode {
        AUTO(R.string.settings_refresh_auto, R.string.settings_refresh_auto_detail, 0),
        HZ60(R.string.settings_refresh_60, R.string.settings_refresh_60_detail, 60),
        HZ30(R.string.settings_refresh_30, R.string.settings_refresh_30_detail, 30);

        private static final String PREF = "refresh_mode";
        final int label;
        final int detail;
        final int hz;

        RefreshMode(int label, int detail, int hz) {
            this.label = label;
            this.detail = detail;
            this.hz = hz;
        }

        static RefreshMode current(Context c) {
            android.content.SharedPreferences prefs = c.getSharedPreferences("panel", Context.MODE_PRIVATE);
            String saved = prefs.getString(PREF, null);
            if (saved == null) return new File(c.getFilesDir(), "ios-fastest").exists() ? AUTO : HZ60;
            try { return valueOf(saved); }
            catch (IllegalArgumentException e) { return HZ60; }
        }

        void save(Context c) {
            c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit().putString(PREF, name()).apply();
        }
    }

    static int limitedRate(Context c) {
        int limit = RefreshMode.current(c).hz;
        return limit > 0 && allowedRate(c, false) > limit ? limit : 0;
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


    private static void invalidateStaleCache(Context c, File dir, File host, File bundleDst) {
        File bundleBin = new File(bundleDst, "reims-graphics");
        if (!bundleBin.exists()) bundleBin = new File(bundleDst, "Contents/MacOS/reims-graphics");
        File apk = new File(c.getApplicationInfo().sourceDir);
        String fp = apk.length() + ":" + apk.lastModified()
                + "|" + host.length() + ":" + host.lastModified()
                + "|" + bundleBin.length() + ":" + bundleBin.lastModified()
                + "|" + Build.FINGERPRINT;
        File marker = new File(dir, ".cache-version");
        List<String> prev = Kernel.lines(marker);
        if (!prev.isEmpty() && fp.equals(prev.get(0).trim())) return;
        try {
            Files.deleteIfExists(marker.toPath());
            resetCaches(dir);
            try (FileOutputStream out = new FileOutputStream(marker)) {
                out.write((fp + "\n").getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException e) {
            Log.w(TAG, "GPU cache invalidation incomplete; will retry", e);
        }
    }

    private static void resetCaches(File dir) throws IOException {
        File cacheDir = new File(dir, ".cache");
        if (!Files.notExists(cacheDir.toPath(), LinkOption.NOFOLLOW_LINKS)
                && !Files.isDirectory(cacheDir.toPath(), LinkOption.NOFOLLOW_LINKS))
            throw new IOException("invalid GPU cache directory " + cacheDir);
        deleteTree(new File(cacheDir, "reims-vgpu-rt"));
        deleteTree(new File(cacheDir, "mesa"));
    }

    private static void deleteTree(File f) throws IOException {
        if (Files.isDirectory(f.toPath(), LinkOption.NOFOLLOW_LINKS)) {
            File[] children = f.listFiles();
            if (children == null) throw new IOException("cannot enumerate " + f);
            for (File child : children) deleteTree(child);
        }
        Files.deleteIfExists(f.toPath());
    }


    private static boolean installBundle(Context c, String from, File to) throws IOException {
        File stamp = BundleAssets.stampFile(new File(c.getFilesDir(), "bundle-stamps"), from, to);
        return BundleAssets.install(
                new File(c.getApplicationInfo().sourceDir), from, to, false, GuestFiles::chmod, stamp) > 0;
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
