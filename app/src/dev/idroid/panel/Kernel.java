// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.os.Build;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;

final class Kernel {
    private static final String TAG = "iDroid";
    private static final long PANEL_GONE_MS = 5000;
    private static final long PHANTOM_SETTLE_MS = 300;
    static final String DEFAULT_SERIAL = "F2LXJ0NN0D27";
    static final String DYNAMIC_ISLAND = "dynamic_island_mode";
    static final String HOME_CORES = "home_cores";
    static final String LAN_LISTEN_PORTS = "lan_listen_ports";

    static String lanListenPorts(Context c) {
        return BootStats.normalizeLanListenPorts(
                c.getSharedPreferences("panel", 0).getString(LAN_LISTEN_PORTS, ""));
    }
    private static final String DEFAULT_PAD_SERIAL = "F2LXJ0NN0J31";
    private static final String DEFAULT_MAC_SERIAL = "C02MAC00IDRD";
    private static final String DEVICE_IDENTITY_PATH = "private/var/db/idroid/device-identity";
    static final int MAX_SERIAL_LENGTH = 32;
    private static final String SERIAL_FIRST = "CDFGHJKMNP";
    private static final String SERIAL_CHARS = "0123456789ACDEFGHJKLMNPQRTUVWXYZ";
    static volatile BootStats stats;
    private static volatile String activeMacPanelSpec;
    private static volatile File lastMacPanelFile;
    private static volatile Process process;
    private static VideoDecoderLink video;
    private static boolean shuttingDown;
    private static volatile int generation;
    private static volatile int floatWatchBoot = -1;
    private static volatile int carPlayBluetoothBoot = -1;
    private static final Object bootLock = new Object();
    private static final Object exitLock = new Object();
    private static int analyzedBoot;
    private static int phantomKilledBoot;

    private static final class Reattached {
        final int boot;
        final long[] launchd;

        Reattached(int boot, long[] launchd) {
            this.boot = boot;
            this.launchd = launchd;
        }
    }

    private static Reattached reattached;
    private static volatile int shownBoot = -1;

    enum State { NO_FIRMWARE, NEEDS_SETUP, RUNNING, FAILED }

    private static volatile boolean gpuRequired;
    private static volatile boolean visionPrepFailed;

    static boolean visionPreparationFailed() { return visionPrepFailed; }

    static boolean gpuRequired() {
        return gpuRequired;
    }

    private Kernel() { }

    static File home(Context c) {
        return Device.current(c).home(c);
    }

    static boolean hasFirmware(Context c) {
        return hasFirmware(c, Device.current(c));
    }

    static boolean hasFirmware(Context c, Device device) {
        return new File(device.home(c), "root/sbin/launchd").exists();
    }

    static synchronized State boot(Context c) {
        if (shuttingDown || displayFailure() != null) return State.FAILED;
        if (WatchActivity.companion) {
            return WatchActivity.locked(c, () -> {
                if (!WatchActivity.available(c) || !panelAnswers(new File(c.getFilesDir(), "panel.sock")))
                    return State.FAILED;
                return boot(c, false);
            });
        }
        return boot(c, false);
    }

    static synchronized boolean needsSetup(Context c) {
        if (shuttingDown) return false;
        if (process != null && process.isAlive()) return false;
        if (!Setup.needed(c)) return false;
        if (hasFirmware(c) && runsWithoutHandle(c)) return false;
        synchronized (bootLock) { ++generation; }
        shutdown(c);
        return true;
    }

    static synchronized boolean running(Context c) {
        return process != null && process.isAlive() || hasFirmware(c) && runsWithoutHandle(c);
    }

    static synchronized State safeBoot(Context c) throws IOException {
        if (shuttingDown) return State.FAILED;
        if (!Device.current(c).iphone() || !hasFirmware(c) || Setup.needed(c))
            throw new IOException(c.getString(R.string.safe_setup));
        if (DownloadService.running())
            throw new IOException(c.getString(R.string.settings_device_busy));
        if (Installer.busy())
            throw new IOException(c.getString(Installer.busyMessage()));
        if (!Gpu.cpuAllowed(c, home(c))) {
            Gpu.Probe probe = Gpu.probe(c);
            if (probe.cpuRendering())
                throw new IOException(c.getString(!Gpu.supportsHost() ? R.string.gpu_required_android
                        : probe == Gpu.Probe.REFUSED ? R.string.gpu_required : probe.message(Device.current(c), false)));
        }
        offline(c);
        return boot(c, true);
    }

    private static State boot(Context c, boolean safe) {
        if (!hasFirmware(c)) return State.NO_FIRMWARE;
        Device booted = Device.current(c);
        File firmware = new File(booted.home(c), "firmware");
        if (FirmwareInstall.cleanupPending(firmware))
            new Thread(() -> FirmwareInstall.finishCleanup(booted, firmware), "firmware cleanup").start();
        if (Device.current(c) == Device.PHONE) GuestAirDrop.start(c);
        if (process != null && process.isAlive()) {
            if (Device.current(c).wifiBridge()) WifiLink.start(c);
            return State.RUNNING;
        }
        boolean reconnect = runsWithoutHandle(c);
        if (!reconnect && Setup.needsVisionGuide(c)) return State.NEEDS_SETUP;
        gpuRequired = false;
        visionPrepFailed = false;
        ExitReport.finish();
        File networkHome = booted.home(c);
        NetworkLink.start(c, networkHome, booted.ios()
                && new File(networkHome, "network-dns-bridge-only").isFile());
        AndroidFolder.start(c, Device.current(c));
        if (reconnect) {
            Device current = Device.current(c);
            if (current == Device.MAC) activeMacPanelSpec = savedMacPanelSpec(c);
            if ((current.iphone() || current == Device.MAC) && video == null)
                video = VideoDecoderLink.reattach(home(c), current == Device.MAC);
            if (WatchActivity.companion) resumeClockRelay(c, new File(home(c), CLOCK_BOOT));
            if (current.wifiBridge()) WifiLink.start(c);
            reattach(c.getApplicationContext(), new File(home(c), "ikernel.reboot"));
            return State.RUNNING;
        }
        WifiLink.stop();
        synchronized (bootLock) {
            stopForBoot(c);
            ++generation;
        }
        BootStats boot = new BootStats(android.os.SystemClock.elapsedRealtime(), DisplayLink.frames());
        stats = boot;
        File home = home(c);
        Device device = Device.current(c);
        if (!safe) BootedSettings.remember(c);
        java.util.List<String> extra = safe ? java.util.Collections.emptyList() : lines(new File(home, "ikernel.args"));
        boolean customArgs = !extra.isEmpty();
        BootStats.CarPlayMode carPlay = BootStats.takeCarPlay(extra);
        BootStats.takeFlag(extra, "--all-cpus");
        if (!device.ios() && !device.tvos()) extra = BootStats.withoutPhonePackageFlags(extra);
        java.util.List<String> decoders = takeDecoderOptions(extra, device == Device.MAC);
        String customSerial = serial(c);
        String bootSerial = resolveBootSerial(defaultSerial(c), customSerial, extra);
        SafeModeNotice.forget(c);
        HomeReady.forget(c);
        OrientationLockSync.forget(c);
        new InstallJobs(home).discardPreviews();
        String panelSocket = PanelLink.socketPath(c).getPath();
        java.util.List<String> program = safe ? java.util.Collections.emptyList() : lines(new File(home, "ikernel.run"));
        if (device.iphone() && program.isEmpty() && panelEnabled(extra, panelSocket))
            boot.watchPhone(Setup.firstBoot(c));
        String ikernel = c.getApplicationInfo().nativeLibraryDir + "/libikernel.so";
        java.util.List<String> cmd = new java.util.ArrayList<>();
        cmd.add(ikernel);
        cmd.add("--root");
        cmd.add(new File(home, "root").getPath());
        cmd.add("--panel-port");
        cmd.add("0");
        cmd.add("--panel-socket");
        cmd.add(panelSocket);
        cmd.add("--audio-socket");
        cmd.add(AudioLink.socketPath(c).getPath());
        cmd.add("--battery-socket");
        cmd.add(BatteryLink.socketPath(c).getPath());
        cmd.add("--torch-socket");
        cmd.add(TorchLink.socketPath(c).getPath());
        boolean bluetooth = BluetoothLink.guest(device) && !safe && BluetoothLink.supported(c);
        boolean regularPhone = bluetooth && android.os.Build.VERSION.SDK_INT >= 36 && program.isEmpty();
        CarPlay.configure(c, regularPhone && carPlay == BootStats.CarPlayMode.DISPLAY);
        if (bluetooth) {
            cmd.add("--bluetooth-socket");
            cmd.add(BluetoothLink.path(c).getPath());
        }
        if (device.wifiBridge()) {
            cmd.add("--wifi-socket");
            cmd.add(WifiLink.socketPath(c).getPath());
        }
        if (device.wifiBridge() || device == Device.VISION) {
            Keyboard.bootArguments(cmd);
            if (device != Device.VISION) {
                MouseState.bootArguments(cmd, Mouse.devices());
                Gamepad.bootArguments(cmd);
            }
        }
        File root = new File(home, "root");
        android.content.SharedPreferences panelPrefs = c.getSharedPreferences("panel", Context.MODE_PRIVATE);
        boolean camera = device != Device.VISION
                && (!device.iphone() || !safe && panelPrefs.getBoolean(CameraLink.ENABLED, true));
        boolean packages = !safe && (device.ios() || device == Device.TV) && device.latest();
        PhoneDisplay display = null, lighter = null;
        boolean autoQuality = false;
        String macPanelSpec = null;
        if (device.iphone()) {
            android.content.SharedPreferences prefs = c.getSharedPreferences(PhoneDisplay.PREFS, Context.MODE_PRIVATE);
            int quality = prefs.getInt(PhoneDisplay.SCALE, PhoneDisplay.DEFAULT_SCALE);
            int points = prefs.getInt(PhoneDisplay.WIDTH, PhoneDisplay.DEFAULT_WIDTH);
            autoQuality = quality == PhoneDisplay.AUTO
                    && !PhoneDisplay.overrides(extra) && !PhoneDisplay.panel(extra);
            try {
                display = Device.phoneDisplay(c, points, quality).effective(extra);
                lighter = Device.phoneDisplay(c, points, 2).effective(extra);
            } catch (IllegalArgumentException e) {
                return launchFailed(c, boot, "Invalid phone display option", e);
            }
        } else if (device == Device.MAC) {
            macPanelSpec = effectiveMacPanelSpec(c, extra);
            saveMacPanelSpec(c, macPanelSpec);
        }
        String islandOverride = device == Device.PHONE ? BootStats.dynamicIslandOverride(extra) : null;
        String islandMode = device == Device.PHONE
                ? BootStats.resolveDynamicIslandMode(panelPrefs.getString(DYNAMIC_ISLAND, "off"), extra)
                : "off";
        boolean islandFill = "always".equals(islandMode);
        Runnable guestPrep = () -> {
            boolean lockScreen = device.iphone() && !safe
                    && panelPrefs.getBoolean(LockScreen.LOCK_PREF, false);
            if (device != Device.VISION)
                GuestFiles.install(c, root, camera, packages, islandFill, lockScreen);
            syncAppliedSerial(home, bootSerial);
            if (device.ios()) Locales.apply(c, root);
        };
        Gpu.Launch graphics;
        if (device == Device.VISION && !GuestFiles.prepareVision(c, root)) {
            visionPrepFailed = true;
            synchronized (boot) { boot.failed = true; }
            Log.e(TAG, "visionOS preparation failed (see " + home + "/fwprep-{job,registry}.log)");
            return State.FAILED;
        }
        if (safe && device != Device.VISION) {
            guestPrep.run();
            graphics = Gpu.Launch.NONE;
        } else {
            Thread prepThread = new Thread(guestPrep, "guest-prep");
            prepThread.start();
            Runnable awaitPrep = () -> BootWait.joinUninterruptibly(prepThread);
            try {
                graphics = Gpu.start(c, home, display, lighter, autoQuality, camera, awaitPrep);
            } finally {
                awaitPrep.run();
            }
        }
        java.util.List<String> gpu = graphics.options;
        boolean displayReady = CarPlay.enabled(c);
        boolean enableIap = regularPhone && (carPlay == BootStats.CarPlayMode.BLUETOOTH || displayReady);
        if (enableIap) cmd.add(displayReady ? "--carplay" : "--carplay-bluetooth");
        if (packages && device.iphone()
                && panelPrefs.getBoolean(PackageBootstrap.ENABLED + device.key(), false)) {
            try {
                DaemonClient.adoptLegacyBootstrap(root);
            } catch (IOException | java.nio.file.DirectoryIteratorException e) {
                Log.w(TAG, "Cannot register the existing Irisin installation", e);
            }
        }
        boolean tweaks = packages
                && panelPrefs.getBoolean(DaemonClient.TWEAKS_ENABLED + device.key(), false)
                && DaemonClient.readLocalBootstrap(root) != null;
        if (packages && !extra.contains("--packages")) cmd.add("--packages");
        if (tweaks && !extra.contains("--tweaks")) cmd.add("--tweaks");
        if (device == Device.MAC) {
            cmd.add("--panel");
            cmd.add(macPanelSpec);
            String lanPorts = safe ? "" : lanListenPorts(c);
            if (!lanPorts.isEmpty() && !extra.contains("--lan-listen-ports")) {
                cmd.add("--lan-listen-ports");
                cmd.add(lanPorts);
            }
        }
        if (device == Device.MAC || device == Device.VISION) {
            cmd.add("--touch-rotate");
            cmd.add("0");
        }
        boolean cpuDisplay = gpu.isEmpty() || gpu.contains("--gpu-only");
        if (cpuDisplay && program.isEmpty() && (device == Device.VISION
                || (!safe && !Gpu.cpuAllowed(c, home) && !BootStats.requestsGpu(withProgram(extra))))) {
            synchronized (boot) { boot.failed = true; }
            gpuRequired = true;
            Log.e(TAG, "GPU host unavailable for " + device.system + " (see " + new File(home, "gpu-host.log") + ")");
            return State.FAILED;
        }
        cmd.addAll(gpu);
        if (device.iphone()) {
            if (cpuDisplay) display = lighter;
            else if (graphics.display != null) display = graphics.display;
            android.content.SharedPreferences prefs = c.getSharedPreferences(PhoneDisplay.PREFS, Context.MODE_PRIVATE);
            int scale = display == null ? 3 : display.scale;
            String bootScale = device == Device.PHONE ? "boot-scale" : "boot-scale-" + device.key();
            int previous = prefs.getInt(bootScale, 0);
            if (previous != scale) {
                if (PhoneDisplay.refreshScale(root, previous, scale))
                    prefs.edit().putInt(bootScale, scale).commit();
                else Log.w(TAG, "could not refresh MobileGestalt scale");
            }
            if (!safe && program.isEmpty() && !customArgs && panelPrefs.getBoolean(HOME_CORES, false))
                cmd.add("--home-cores");
            if (display != null && !PhoneDisplay.overrides(extra)) {
                cmd.add("--phone-display");
                cmd.add(display.spec());
            }
            if (!"off".equals(islandMode) && islandOverride == null) {
                cmd.add("--dynamic-island");
                cmd.add(islandMode);
            }
        }
        if (cpuDisplay) {
            int limited = Gpu.limitedRate(c);
            if (limited > 0) {
                cmd.add("--refresh");
                cmd.add(String.valueOf(limited));
            }
        }
        if (device.ios() && (cpuDisplay || gpu.contains("backboardd"))) {
            cmd.add("--system-env");
            cmd.add("CA_DISABLE_ASYNCHRONOUS=1");
        }
        if (customSerial != null) {
            cmd.add("--serial");
            cmd.add(customSerial);
        }
        String repairKey = IconCache.REBUILD + device.key();
        boolean repair = IconCache.eligible(device.ios(), program, gpu, extra)
                && panelPrefs.getBoolean(repairKey, false);
        if (repair) {
            try {
                File discarded = IconCache.prepare(home, cmd);
                if (discarded != null && !FirmwareInstall.deleteTree(discarded))
                    Log.w(TAG, "Cannot remove old icon cache " + discarded);
            } catch (IOException e) {
                Log.w(TAG, "Cannot rebuild icons", e);
                repair = false;
            }
        }
        File clockBoot = new File(home, CLOCK_BOOT);
        if (!safe && program.isEmpty() && !customArgs
                && ((device == Device.PHONE && Device.WATCH.installed(c))
                    || (device == Device.WATCH && WatchActivity.companion))
                && "24B156".equals(Device.PHONE.installedBuild(c))
                && "24S118".equals(Device.WATCH.installedBuild(c))
                && GuestFiles.stopwatch(c, device, root)) {
            boolean alarms = WatchSettings.flag(c, NativeAlarms.ENABLED, false);
            writeClockBoot(clockBoot, alarms);
            if (WatchActivity.companion) NativeStopwatch.start(c, alarms);
            if (alarms) {
                cmd.add("--guest-env");
                cmd.add("IDROID_SYNC_ALARMS=1");
            }
            cmd.add("--only");
            cmd.add(device.iphone() ? "MobileTimer" : "NanoStopwatch,NanoTimer" + (alarms ? ",NanoAlarm" : ""));
            cmd.add("--guest-env");
            cmd.add("DYLD_INSERT_LIBRARIES=/usr/libexec/idroid-stopwatch.dylib");
        } else {
            clockBoot.delete();
        }
        int beforeExtra = cmd.size();
        cmd.addAll(extra);
        boolean requestsGpu = BootStats.requestsGpu(cmd);
        if (device.ios()) Locales.reduceTransparency(c, root, cpuDisplay);
        if (program.isEmpty()) cmd.add("/sbin/launchd"); else cmd.addAll(program);
        File ended = new File(home, "ikernel.reboot");
        ended.delete();
        final int thisBoot = generation;
        if (device.iphone() || device == Device.MAC) {
            video = VideoDecoderLink.forBoot(home, decoders, device == Device.MAC);
            if (video != null) cmd.addAll(beforeExtra, decoders);
        }
        try {
            LogShare.beforeBoot(home);
            Pin.wrapOrWiden(cmd, 1, "--all-cpus");
            ProcessBuilder builder = new ProcessBuilder(cmd);
            String hole = device.iphone() && (display != null || !PhoneDisplay.panel(extra))
                    ? Device.cameraHole(c, display) : null;
            if (hole != null) builder.environment().put("IDROID_CAMERA_HOLE", hole);
            process = builder
                    .directory(home)
                    .redirectErrorStream(true)
                    .redirectOutput(new File(home, "ikernel.log"))
                    .start();
            if (device == Device.PHONE && !safe && program.isEmpty() && !customArgs
                    && panelPrefs.getBoolean(WatchActivity.AUTO_FLOAT, false) && Device.WATCH.installed(c))
                floatWatchBoot = thisBoot;
            if (enableIap) carPlayBluetoothBoot = thisBoot;
            synchronized (boot) {
                boot.launched = android.os.SystemClock.elapsedRealtime();
                boot.child = process;
                boot.gpu = requestsGpu;
                boot.serviceGpu = gpu.contains("--gpu-only");
            }
            if (repair && !panelPrefs.edit().remove(repairKey).commit())
                Log.w(TAG, "Cannot clear icon rebuild request");
            ExitReport.watch(c, process);
            activeMacPanelSpec = macPanelSpec;
            saveMacPanelSpec(c, macPanelSpec);
            Log.i(TAG, "booted: " + ikernel);
            BatteryLink.poke();
            TorchLink.poke();
            if (device.wifiBridge()) {
                WifiLink.start(c);
                WifiLink.poke();
            }
            watchEnd(c.getApplicationContext(), process, ended, thisBoot);
            if (graphics.displayHost != null && program.isEmpty() && !customArgs && !WatchActivity.companion)
                watchDisplay(c.getApplicationContext(), graphics.displayHost, process, ended, thisBoot);
            return State.RUNNING;
        } catch (IOException e) {
            closeVideo();
            return launchFailed(c, boot, "cannot start ikernel", e);
        }
    }

    private static java.util.List<String> takeDecoderOptions(java.util.List<String> args, boolean mac) {
        java.util.List<String> requested = new java.util.ArrayList<>();
        for (int i = 0; i < args.size() && args.get(i).startsWith("-"); ) {
            if (BootStats.decoderFlag(args.get(i))) {
                String flag = args.remove(i);
                if (mac || "--avc-decoder".equals(flag) || "--hevc-decoder".equals(flag)) requested.add(flag);
            } else i += BootStats.optionWidth(args.get(i));
        }
        return requested;
    }

    private static void closeVideo() {
        if (video != null) {
            video.close();
            video = null;
        }
    }

    private static java.util.List<String> withProgram(java.util.List<String> args) {
        java.util.List<String> command = new java.util.ArrayList<>();
        command.add("ikernel");
        command.addAll(args);
        command.add("/sbin/launchd");
        return command;
    }

    private static State launchFailed(Context c, BootStats boot, String reason, Exception e) {
        synchronized (boot) { boot.failed = true; }
        ExitReport.save(c, 0, 0, 0);
        Log.e(TAG, reason, e);
        return State.FAILED;
    }

    static boolean started() {
        return process != null;
    }

    static int generation() {
        return generation;
    }

    private static final String CLOCK_BOOT = "native-clock.boot";

    private static void writeClockBoot(File f, boolean alarms) {
        try {
            java.nio.file.Files.write(f.toPath(), (alarms ? "alarms\n" : "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (IOException e) {
            Log.w(TAG, "Cannot record the native clock boot", e);
        }
    }

    private static void resumeClockRelay(Context c, File f) {
        if (!f.isFile()) return;
        try {
            String s = new String(java.nio.file.Files.readAllBytes(f.toPath()), java.nio.charset.StandardCharsets.UTF_8);
            NativeStopwatch.start(c, s.trim().equals("alarms"));
        } catch (IOException e) {
            Log.w(TAG, "Cannot read the native clock boot", e);
        }
    }

    static boolean takeWatchLaunch(int readyBoot) {
        if (readyBoot < 0 || readyBoot != floatWatchBoot || readyBoot != generation
                || !started() || ended()) return false;
        floatWatchBoot = -1;
        return true;
    }

    static boolean carPlayBluetooth() {
        return carPlayBluetoothBoot == generation && started() && !ended();
    }

    static boolean ended() {
        Process p = process;
        return p != null && !p.isAlive();
    }

    static String why(Context c) {
        File log = new File(home(c), "ikernel.log");
        final int tail = 64 * 1024;
        try {
            byte[] b = LogTail.read(log, tail);
            String[] lines = new String(b, java.nio.charset.StandardCharsets.UTF_8).split("\n");
            String recent = null;
            for (int i = lines.length - 1; i >= 0; i--) {
                String line = lines[i].trim();
                if (line.isEmpty()) continue;
                if (!(line.contains("guest breakpoint") || line.contains("exits, status")
                        || line.contains("panic") || line.contains("abort")))
                    continue;
                if (line.contains("launchd") || line.contains("pid 1 "))
                    return shorten(line);
                if (recent == null) recent = line;
            }
            return recent == null ? null : shorten("last log: " + recent);
        } catch (IOException e) {
            Log.w(TAG, "cannot read the end of " + log, e);
        }
        return null;
    }

    private static String shorten(String line) {
        return line.length() > 200 ? line.substring(0, 200) : line;
    }

    static java.util.List<String> lines(File f) {
        java.util.List<String> args = new java.util.ArrayList<>();
        if (!f.exists()) return args;
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
            for (String line; (line = r.readLine()) != null; )
                if (!line.trim().isEmpty()) args.add(line.trim());
        } catch (IOException e) {
            Log.w(TAG, "cannot read " + f, e);
        }
        return args;
    }

    static synchronized void switchTo(Context c, Device d) {
        WatchActivity.locked(c, () -> {
            switchLocked(c, d);
            return null;
        });
    }

    private static void switchLocked(Context c, Device d) {
        WatchActivity.retire(c);
        synchronized (bootLock) { ++generation; }
        BackgroundService.stop();
        WifiLink.stop();
        ExitReport.finish();
        killAll();
        stats = null;
        process = null;
        activeMacPanelSpec = null;
        saveMacPanelSpec(c, null);
        awaitPanelGone(c);
        Device.select(c, d);
    }

    interface OfflineTask<T> {
        T run() throws IOException, InterruptedException;
    }

    static synchronized <T> T runOfflineMaintenance(Context c, Device d, OfflineTask<T> task)
            throws IOException, InterruptedException {
        final Object[] result = new Object[1];
        final IOException[] ioErr = new IOException[1];
        final InterruptedException[] intErr = new InterruptedException[1];
        WatchActivity.locked(c, () -> {
            final boolean running = d == Device.current(c)
                    && ((process != null && process.isAlive()) || panelAnswers(c));
            if (running && new InstallJobs(d.home(c)).guestBusy()) {
                ioErr[0] = new IOException(c.getString(R.string.settings_delete_system_installing));
                return null;
            }
            if (d == Device.current(c)) {
                switchLocked(c, d);
            } else if (d == Device.WATCH && Device.current(c) == Device.PHONE) {
                WatchActivity.retire(c);
                killAll(false, true);
            }
            if (panelAnswers(c)) {
                ioErr[0] = new IOException(d.system + " is still running");
                return null;
            }
            boolean stillAlive = true;
            for (int i = 0; i < 30; ++i) {
                File[] all = new File("/proc").listFiles();
                if (all == null) {
                    ioErr[0] = new IOException("Cannot check guest processes");
                    return null;
                }
                boolean alive = false;
                for (File f : all) {
                    try {
                        if (Os.stat(f.getPath()).st_uid == android.os.Process.myUid()
                                && exePath(Os.readlink(f + "/exe")).endsWith("/libikernel.so")) {
                            alive = true;
                            break;
                        }
                    } catch (ErrnoException ignored) { }
                }
                if (!alive) {
                    stillAlive = false;
                    break;
                }
                android.os.SystemClock.sleep(100);
            }
            if (stillAlive) {
                ioErr[0] = new IOException("Guest processes are still running");
                return null;
            }
            try {
                result[0] = task.run();
            } catch (IOException e) {
                ioErr[0] = e;
            } catch (InterruptedException e) {
                intErr[0] = e;
            }
            return null;
        });
        if (ioErr[0] != null) throw ioErr[0];
        if (intErr[0] != null) throw intErr[0];
        @SuppressWarnings("unchecked")
        T typed = (T) result[0];
        return typed;
    }

    static synchronized void offline(Context c) throws IOException {
        switchTo(c, Device.current(c));
        if (panelAnswers(c)) throw new IOException("iOS is still running");
        for (int i = 0; i < 30; ++i) {
            File[] all = new File("/proc").listFiles();
            if (all == null) throw new IOException("Cannot check iOS processes");
            boolean alive = false;
            for (File f : all) {
                try {
                    if (Os.stat(f.getPath()).st_uid == android.os.Process.myUid()
                            && exePath(Os.readlink(f + "/exe")).endsWith("/libikernel.so")) {
                        alive = true;
                        break;
                    }
                } catch (ErrnoException ignored) { }
            }
            if (!alive) return;
            android.os.SystemClock.sleep(100);
        }
        throw new IOException("iOS processes are still running");
    }

    static File trash(Context c) {
        return new File(c.getFilesDir(), "deleting");
    }

    static synchronized boolean deleteSystem(Context c, Device d) {
        return WatchActivity.locked(c, () -> deleteLocked(c, d));
    }

    private static boolean deleteLocked(Context c, Device d) {
        AndroidFolder.stop(d);
        if (d == Device.current(c)) {
            WifiLink.stop();
            switchLocked(c, d);
        } else if (d == Device.WATCH && Device.current(c) == Device.PHONE) {
            WatchActivity.retire(c);
            killAll(false, true);
        }
        File home = d.home(c), trash = trash(c);
        boolean backfillStopped = GuestFiles.cancelAppCryptexBackfill(new File(home, "root"));
        if (!backfillStopped) Log.w(TAG, "the App cryptex backfill is still writing: leaving this device's root in place");
        trash.mkdirs();
        boolean moved = true;
        for (String name : new String[] {"root", "root.new", "firmware", "pending-shares", SendActivity.PARTS,
                "mac-apps.new"}) {
            if (d != Device.MAC && name.equals("mac-apps.new")) continue;
            if (!backfillStopped && name.equals("root")) continue;
            File f = new File(home, name);
            if (!f.exists()) continue;
            File to = new File(trash, d.key() + "-" + name + "-" + System.nanoTime());
            if (!f.renameTo(to)) {
                Log.w(TAG, "cannot move " + f + " aside");
                moved = false;
            } else if ((d == Device.PHONE || d == Device.WATCH) && name.equals("root")) {
                c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit()
                        .remove(WatchActivity.AUTO_FLOAT).remove(NativeAlarms.ENABLED).apply();
            } else if (d == Device.MAC && name.equals("root")) {
                IosFiles.rootsChanged(c);
            }
        }
        return moved;
    }

    static boolean finishDeleting(Context c) {
        return FirmwareInstall.deleteTree(trash(c));
    }

    private static boolean panelEnabled(java.util.List<String> extra, String expected) {
        String socket = expected;
        for (int i = 0; i < extra.size(); ) {
            String option = extra.get(i++);
            if (!option.startsWith("-")) break;
            int width = BootStats.optionWidth(option);
            if (width == 1) continue;
            if (i + width - 1 > extra.size()) break;
            if (width == 2 && "--panel-socket".equals(option)) socket = extra.get(i);
            i += width - 1;
        }
        return expected.equals(socket);
    }

    static synchronized void restartPhone(Context c) {
        Device d = Device.current(c);
        if (!d.iphone() || !hasFirmware(c)) return;
        switchTo(c, d);
        EndListener listener = onEnd;
        if (listener == null || !listener.asksFirst()) boot(c);
    }

    static synchronized boolean restartPhoneIfCurrent(Context c, int expectedGeneration) {
        synchronized (bootLock) {
            if (generation != expectedGeneration || !Device.current(c).iphone()
                    || !hasFirmware(c)) return false;
            ++generation;
        }
        restartPhone(c);
        return true;
    }

    static synchronized boolean restartWaitingPhone(Context c, BootStats expected) {
        if (expected == null || expected != stats || process == null || process != expected.child
                || !Device.current(c).iphone() || !hasFirmware(c)) return false;
        String report = BootDiagnostics.summary(c, expected);
        if (expected.waiting(android.os.SystemClock.elapsedRealtime()) == null || HomeReady.isSince(c, 0))
            return false;
        BootDiagnostics.keepPrevious(c, report);
        restartPhone(c);
        return true;
    }

    static synchronized void restartMac(Context c) {
        if (Device.current(c) != Device.MAC || !hasFirmware(c)) return;
        switchTo(c, Device.MAC);
        boot(c);
    }

    static String effectiveMacPanelSpec(Context c) {
        java.util.List<String> extra = lines(new File(Device.MAC.home(c), "ikernel.args"));
        return effectiveMacPanelSpec(c, BootStats.withoutPhonePackageFlags(extra));
    }

    private static String effectiveMacPanelSpec(Context c, java.util.List<String> extra) {
        return BootStats.resolvePanelSpec(MacDesktop.panelSpec(Device.macPanelGeometry(c)), extra);
    }

    static String cachedMacPanelSpec() {
        Process p = process;
        return p != null && !p.isAlive() ? null : activeMacPanelSpec;
    }

    static String runningMacPanelSpec() {
        Process p = process;
        return p != null && p.isAlive() ? activeMacPanelSpec : null;
    }

    static synchronized String probeRunningMacPanelSpec(Context c) {
        if (Device.current(c) != Device.MAC) return null;
        Process p = process;
        if (p != null && p.isAlive()) {
            if (activeMacPanelSpec != null && !activeMacPanelSpec.isEmpty()) return activeMacPanelSpec;
            return savedMacPanelSpec(c);
        }
        if (!panelAnswers(c)) return null;
        return savedMacPanelSpec(c);
    }

    private static File macPanelFile(Context c) {
        return new File(Device.MAC.home(c), "mac-panel");
    }

    private static String savedMacPanelSpec(Context c) {
        java.util.List<String> lines = lines(macPanelFile(c));
        return lines.isEmpty() ? "" : lines.get(0);
    }

    private static void saveMacPanelSpec(Context c, String spec) {
        File f = macPanelFile(c);
        lastMacPanelFile = f;
        if (spec == null || spec.isEmpty()) {
            f.delete();
            return;
        }
        try (java.io.FileWriter w = new java.io.FileWriter(f)) {
            w.write(spec + "\n");
        } catch (IOException e) {
            Log.w(TAG, "cannot keep macOS panel geometry", e);
        }
    }

    interface EndListener {
        void onEnd(boolean restart);

        boolean asksFirst();

        void onFailure(boolean ran, boolean phantom, String why);
    }

    static volatile EndListener onEnd;

    private static final int HALT_STATUS = 'H', RESTART_STATUS = 'R';

    static boolean expectedExit(int status) {
        return status == 0 || status == HALT_STATUS || status == RESTART_STATUS;
    }

    private static void watchEnd(Context c, Process p, File ended, int boot) {
        Thread t = new Thread(() -> {
            boolean failed = false, phantom = false;
            try {
                try {
                    p.waitFor();
                } catch (InterruptedException e) {
                    return;
                }
                failed = guestEnded(c, p, ended, boot);
                if (failed) phantom = inspectUnexpectedExit(c, p, boot, p.exitValue());
            } finally {
                synchronized (exitLock) {
                    if (phantom) phantomKilledBoot = boot;
                    if (analyzedBoot < boot) analyzedBoot = boot;
                    exitLock.notifyAll();
                }
            }
            if (failed) guestFailed(c, p, boot, phantom);
        }, "ikernel-end");
        t.setDaemon(true);
        t.start();
    }

    static final class DisplayFailure {
        final int boot;
        final boolean ran;
        final String detail;
        private volatile boolean left;

        DisplayFailure(int boot, boolean ran, int status) {
            this.boot = boot;
            this.ran = ran;
            detail = Gpu.HOST + " (" + status + ") · " + LogShare.LOST_GPU;
        }

        void leave(boolean recreating) {
            if (!recreating) left = true;
        }
    }

    private static volatile DisplayFailure failedDisplay;

    static DisplayFailure displayFailure() {
        DisplayFailure failure = failedDisplay;
        return failure != null && failure.boot == generation && !failure.left ? failure : null;
    }

    private static final java.util.EnumMap<Device, BootWait.DisplayRecovery> displayRecovery =
            new java.util.EnumMap<>(Device.class);

    private static void watchDisplay(Context app, Process host, Process child, File marker, int boot) {
        Thread watcher = new Thread(() -> {
            try {
                int status = host.waitFor();
                if (!child.waitFor(PHANTOM_SETTLE_MS, java.util.concurrent.TimeUnit.MILLISECONDS))
                    displayEnded(app, child, marker, boot, status);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }, "gpu-host-end");
        watcher.setDaemon(true);
        watcher.start();
    }

    private static synchronized void displayEnded(Context app, Process child, File marker, int boot, int status) {
        synchronized (bootLock) {
            if (shuttingDown || process != child || generation != boot || !child.isAlive()
                    || BootWait.rebootRequest(marker) != null) return;
            ++generation;
        }
        Device device = Device.current(app);
        BootStats begun = stats;
        boolean ran = begun != null && (device == Device.VISION ? begun.visionSceneShown() : begun.wasShown());
        boolean restart = (device != Device.VISION || ran)
                && displayRecovery.computeIfAbsent(device, d -> new BootWait.DisplayRecovery())
                        .restart(android.os.SystemClock.elapsedRealtime());
        Log.e(TAG, "GPU host exited with status " + status + (restart ? ", restarting" : ", stopping"));
        LogShare.saveTail(home(app), "gpu-host.log", LogShare.LOST_GPU);
        if (!restart) failedDisplay = new DisplayFailure(generation, ran, status);
        powerOff(app, restart);
        awaitPanelGone(app);
        EndListener listener = onEnd;
        if (restart) {
            if (listener != null) listener.onEnd(true);
            else if (boot(app) != State.RUNNING) BackgroundService.stop();
        } else {
            BackgroundService.stop();
            if (listener != null) listener.onFailure(ran, false, failedDisplay.detail);
        }
    }

    static boolean awaitPhantomKill(int boot, long timeoutMs) {
        long deadline = android.os.SystemClock.uptimeMillis() + timeoutMs;
        synchronized (exitLock) {
            while (analyzedBoot < boot && boot == generation) {
                long left = deadline - android.os.SystemClock.uptimeMillis();
                if (left <= 0) break;
                try {
                    exitLock.wait(left);
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
            return phantomKilledBoot == boot;
        }
    }

    private static boolean stillOwnsBoot(Process p, int boot) {
        synchronized (Kernel.class) {
            synchronized (bootLock) {
                return process == p && boot == generation;
            }
        }
    }

    private static boolean inspectUnexpectedExit(Context c, Process p, int boot, int status) {
        if (Build.VERSION.SDK_INT >= 31 && status == ExitSummary.SIGKILL_STATUS) {
            android.os.SystemClock.sleep(PHANTOM_SETTLE_MS);
            if (!stillOwnsBoot(p, boot)) return false;
            int surviving = countOwnProcesses(Device.current(c) == Device.WATCH);
            String why = why(c);
            Setup.Phantom limit = Setup.phantom(c);
            boolean monitorEnabled = limit == Setup.Phantom.ON || limit == Setup.Phantom.ADB;
            boolean phantom = ExitSummary.likelyPhantomKill(
                    Build.VERSION.SDK_INT, monitorEnabled, status, why, surviving);
            synchronized (Kernel.class) {
                synchronized (bootLock) {
                    if (process != p || boot != generation) return false;
                    if (phantom) Setup.clearPhantomAdb(c);
                }
            }
            Log.w(TAG, "ikernel ended unexpectedly: status=" + status
                    + ", surviving=" + surviving
                    + ", phantom=" + Setup.phantomSummary(limit)
                    + (phantom ? " (suspected Android phantom process limit)" : ""));
            return phantom;
        }
        Log.w(TAG, "ikernel ended unexpectedly: status=" + status);
        return false;
    }

    enum End { HALT, RESTART, UNKNOWN }

    static End takeEnd(File marker, int status) {
        String how = BootWait.rebootRequest(marker);
        if (how != null) {
            marker.delete();
            return "halt".equals(how) ? End.HALT : End.RESTART;
        }
        if (status == HALT_STATUS) return End.HALT;
        if (status == RESTART_STATUS) return End.RESTART;
        return End.UNKNOWN;
    }

    private static synchronized boolean guestEnded(Context app, Process child, File marker, int boot) {
        if (process != child) return false;
        End end;
        synchronized (bootLock) {
            if (boot != generation) return false;
            end = takeEnd(marker, child == null ? -1 : child.exitValue());
            if (end != End.UNKNOWN) ++generation;
        }
        if (end == End.UNKNOWN) {
            closeVideo();
            NativeStopwatch.stop();
            WifiLink.stop();
            return true;
        }
        boolean restart = end == End.RESTART;
        Log.i(TAG, "iOS ended itself: " + (restart ? "restart" : "shut down"));
        shutdown(app);
        if (restart) awaitPanelGone(app);
        EndListener listener = onEnd;
        if (listener != null) listener.onEnd(restart);
        else if (restart) boot(app);
        return false;
    }

    private static synchronized void guestFailed(Context app, Process child, int boot, boolean phantom) {
        if (process != child || boot != generation) return;
        BootStats begun = stats;
        boolean ran = HomeReady.isSince(app, 0) || (begun != null ? begun.wasShown() : shownBoot == boot);
        String why = phantom ? null : why(app);
        EndListener listener = onEnd;
        if (listener != null) listener.onFailure(ran, phantom, why);
        if (child == null) {
            Log.w(TAG, "iOS, booted by an earlier app process, ended unexpectedly");
            synchronized (bootLock) { ++generation; }
            powerOff(app, false);
            awaitPanelGone(app);
        } else {
            stopDevice(app);
        }
        BackgroundService.stop();
    }

    static void shown() {
        shownBoot = generation;
    }

    private static boolean runsWithoutHandle(Context c) {
        if (process != null) return false;
        Reattached known = reattached;
        if (known != null && known.boot == generation && known.launchd != null
                && !initialIkernelAlive((int) known.launchd[0], known.launchd[1])) return false;
        return panelAnswers(c);
    }

    private static void reattach(Context app, File marker) {
        if (reattached != null && reattached.boot == generation) return;
        final int boot;
        synchronized (bootLock) {
            boot = ++generation;
        }
        reattached = new Reattached(boot, findInitialIkernelIdentity(app));
        watchReattached(app, marker, reattached);
    }

    private static long procStartTime(int pid) {
        try {
            String stat = new String(java.nio.file.Files.readAllBytes(new File("/proc/" + pid + "/stat").toPath()),
                    java.nio.charset.StandardCharsets.US_ASCII);
            int rparen = stat.lastIndexOf(')');
            if (rparen < 0 || rparen + 2 >= stat.length()) return -1L;
            String[] fields = stat.substring(rparen + 2).trim().split("\\s+");
            return fields.length > 19 ? Long.parseLong(fields[19]) : -1L;
        } catch (Exception ignored) {
            return -1L;
        }
    }

    private static long[] findInitialIkernelIdentity(Context app) {
        File[] all = new File("/proc").listFiles();
        if (all == null) return null;
        int selfUid = android.os.Process.myUid();
        int bestPid = -1;
        long bestStart = Long.MAX_VALUE;
        for (File f : all) {
            try {
                int pid = Integer.parseInt(f.getName());
                if (Os.stat(f.getPath()).st_uid != selfUid) continue;
                if (watchProcess(f) != (Device.current(app) == Device.WATCH)) continue;
                if (!exePath(Os.readlink(f + "/exe")).endsWith("/libikernel.so")) continue;
                long st = procStartTime(pid);
                if (st >= 0 && st < bestStart) {
                    bestStart = st;
                    bestPid = pid;
                }
            } catch (Exception ignored) {
            }
        }
        return bestPid > 0 ? new long[] { bestPid, bestStart } : null;
    }

    private static boolean initialIkernelAlive(int pid, long startTime) {
        try {
            if (procStartTime(pid) != startTime) return false;
            return exePath(Os.readlink("/proc/" + pid + "/exe")).endsWith("/libikernel.so");
        } catch (Exception ignored) {
            return false;
        }
    }

    private static void watchReattached(Context app, File marker, Reattached system) {
        final int boot = system.boot;
        final long[] identity = system.launchd;
        Thread t = new Thread(() -> {
            BootWait.PanelLoss loss = new BootWait.PanelLoss();
            while (true) {
                android.os.SystemClock.sleep(1000);
                synchronized (bootLock) {
                    if (boot != generation || process != null) return;
                }
                if (identity != null) {
                    if (initialIkernelAlive((int) identity[0], identity[1])) continue;
                } else if (!loss.ended(panelAnswers(app), android.os.SystemClock.elapsedRealtime(), marker)) {
                    continue;
                }
                synchronized (Kernel.class) {
                    if (reattached == system && guestEnded(app, null, marker, boot))
                        guestFailed(app, null, boot, false);
                }
                return;
            }
        }, "ikernel-reattach-watch");
        t.setDaemon(true);
        t.start();
    }

    static synchronized void shutdown(Context c) {
        BackgroundService.stop();
        powerOff(c, true);
    }

    private static void powerOff(Context c, boolean companion) {
        WifiLink.stop();
        ExitReport.finish();
        TorchLink.turnOff();
        if (companion) stopForBoot(c); else stopDevice(c);
        stats = null;
        process = null;
        reattached = null;
        activeMacPanelSpec = null;
        File f = lastMacPanelFile;
        if (f != null) f.delete();
    }

    static synchronized void restart(Context c) {
        synchronized (bootLock) { ++generation; }
        shutdown(c);
        awaitPanelGone(c);
    }

    private static void awaitPanelGone(Context c) {
        long deadline = android.os.SystemClock.uptimeMillis() + PANEL_GONE_MS;
        while (panelAnswers(c) && android.os.SystemClock.uptimeMillis() < deadline)
            android.os.SystemClock.sleep(50);
    }

    static boolean isValidSerial(String value) {
        if (value == null || value.isEmpty() || value.length() > MAX_SERIAL_LENGTH) return false;
        for (int i = 0; i < value.length(); i++) {
            char ch = value.charAt(i);
            boolean ok = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
            if (!ok) return false;
        }
        return true;
    }

    static String randomSerial() {
        java.security.SecureRandom rng = new java.security.SecureRandom();
        StringBuilder sb = new StringBuilder(12);
        sb.append(SERIAL_FIRST.charAt(rng.nextInt(SERIAL_FIRST.length())));
        for (int i = 1; i < 12; i++) sb.append(SERIAL_CHARS.charAt(rng.nextInt(SERIAL_CHARS.length())));
        return sb.toString();
    }

    static boolean rebuildsIcons(Context c) {
        File home = home(c);
        java.util.List<String> gpu = Gpu.cpuChosen(c)
                ? java.util.Collections.emptyList() : java.util.Arrays.asList("--gpu", "socket");
        return IconCache.eligible(Device.current(c).ios(), lines(new File(home, "ikernel.run")), gpu,
                lines(new File(home, "ikernel.args")));
    }

    private static File serialFile(Context c) {
        return new File(home(c), "serial");
    }

    private static File appliedSerialFile(File home) {
        return new File(home, "serial.applied");
    }

    static String serial(Context c) {
        java.util.List<String> saved = lines(serialFile(c));
        if (saved.isEmpty()) return null;
        String s = saved.get(0).trim().toUpperCase(java.util.Locale.US);
        return isValidSerial(s) ? s : null;
    }

    static String readDeviceIdentitySerial(File root) {
        if (root == null) return null;
        for (String line : lines(new File(root, DEVICE_IDENTITY_PATH))) {
            if (!line.startsWith("serial=")) continue;
            String value = line.substring("serial=".length()).trim().toUpperCase(java.util.Locale.US);
            return isValidSerial(value) ? value : null;
        }
        return null;
    }

    static String defaultSerial(Context c) {
        String persisted = readDeviceIdentitySerial(new File(home(c), "root"));
        if (persisted != null) return persisted;
        Device d = Device.current(c);
        if (d == Device.HOMEVIEW) return "H0MEV1EWJ490";
        if (d == Device.VISION) return "F2LXJ0NNN301";
        if (d == Device.TV) return "F2LXJ0NNJ255";
        if (d == Device.PAD) return DEFAULT_PAD_SERIAL;
        if (d == Device.MAC) return DEFAULT_MAC_SERIAL;
        return DEFAULT_SERIAL;
    }

    static String effectiveSerial(Context c) {
        String s = serial(c);
        return s != null ? s : defaultSerial(c);
    }

    static void setSerial(Context c, String value) throws IOException {
        String trimmed = value == null ? "" : value.trim().toUpperCase(java.util.Locale.US);
        File home = home(c);
        File f = new File(home, "serial");
        if (trimmed.isEmpty() || defaultSerial(c).equals(trimmed)) {
            if (f.exists() && !f.delete()) throw new IOException("cannot remove " + f.getName());
        } else {
            if (!isValidSerial(trimmed)) throw new IllegalArgumentException("invalid serial number");
            writeLineAtomic(f, trimmed);
        }
        clearMobileGestaltCache(new File(home, "root"));
        appliedSerialFile(home).delete();
    }

    static String resolveBootSerial(String defaultSerial, String savedSerial, java.util.List<String> extra) {
        String effective = savedSerial != null ? savedSerial : defaultSerial;
        for (int i = 0; i < extra.size(); ) {
            String arg = extra.get(i++);
            if (!arg.startsWith("-")) break;
            int width = BootStats.optionWidth(arg);
            if (width == 1) continue;
            if (i + width - 1 > extra.size()) break;
            if (width == 2 && "--serial".equals(arg)) {
                String v = extra.get(i);
                if (v.length() > 63) v = v.substring(0, 63);
                effective = v.isEmpty() ? defaultSerial : v;
            }
            i += width - 1;
        }
        return effective;
    }

    static void syncAppliedSerial(File home, String want) {
        File stamp = appliedSerialFile(home);
        java.util.List<String> prev = lines(stamp);
        if (!prev.isEmpty() && want.equals(prev.get(0))) return;
        clearMobileGestaltCache(new File(home, "root"));
        try {
            writeLineAtomic(stamp, want);
        } catch (IOException e) {
            Log.w(TAG, "cannot record applied serial", e);
        }
    }

    private static void writeLineAtomic(File dst, String line) throws IOException {
        File parent = dst.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs())
            throw new IOException("cannot create " + parent);
        File fresh = new File(dst.getPath() + ".new");
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(fresh)) {
            out.write((line + "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
        }
        if (!fresh.renameTo(dst)) {
            fresh.delete();
            throw new IOException("cannot replace " + dst.getName());
        }
    }

    static void clearMobileGestaltCache(File root) {
        Path base = root.toPath();
        if (!Files.isDirectory(base, LinkOption.NOFOLLOW_LINKS)) return;
        deleteGuestRegularFile(base, "private", "var", "mobile", "Library", "Caches", "com.apple.MobileGestalt.plist");
        Path sg = walkRealDirs(base, "private", "var", "containers", "Shared", "SystemGroup");
        if (sg == null) return;
        try (DirectoryStream<Path> groups = Files.newDirectoryStream(sg)) {
            for (Path g : groups) {
                if (!Files.isDirectory(g, LinkOption.NOFOLLOW_LINKS)) continue;
                deleteGuestRegularFile(g, "Library", "Caches", "com.apple.MobileGestalt.plist");
            }
        } catch (IOException e) {
            Log.w(TAG, "cannot scan SystemGroup for MobileGestalt cache", e);
        }
    }

    private static Path walkRealDirs(Path base, String... dirs) {
        if (!Files.isDirectory(base, LinkOption.NOFOLLOW_LINKS)) return null;
        Path cur = base;
        for (String d : dirs) {
            cur = cur.resolve(d);
            if (!Files.isDirectory(cur, LinkOption.NOFOLLOW_LINKS)) return null;
        }
        return cur;
    }

    private static void deleteGuestRegularFile(Path base, String... components) {
        if (components.length == 0 || !Files.isDirectory(base, LinkOption.NOFOLLOW_LINKS)) return;
        Path cur = base;
        for (int i = 0; i < components.length - 1; i++) {
            cur = cur.resolve(components[i]);
            if (!Files.isDirectory(cur, LinkOption.NOFOLLOW_LINKS)) return;
        }
        Path target = cur.resolve(components[components.length - 1]);
        if (Files.isRegularFile(target, LinkOption.NOFOLLOW_LINKS)) {
            try {
                Files.deleteIfExists(target);
            } catch (IOException e) {
                Log.w(TAG, "cannot remove MobileGestalt cache " + target, e);
            }
        }
    }

    static synchronized void shutdownAll(Context c) {
        shuttingDown = true;
        synchronized (bootLock) { ++generation; }
        shutdown(c);
    }

    static boolean panelAnswers(Context c) {
        return panelAnswers(PanelLink.socketPath(c));
    }

    static boolean companionRunning(Context c) {
        return Device.current(c) == Device.PHONE && Device.WATCH.installed(c)
                && panelAnswers(new File(Device.WATCH.home(c), "panel.sock"));
    }

    private static boolean panelAnswers(File path) {
        if (!path.exists()) return false;
        if (DisplayLink.LOADED) return DisplayLink.listening(path.getPath());
        try {
            HostSocket.connect(path).close();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    private static void stopForBoot(Context c) {
        NativeStopwatch.stop();
        if (WatchActivity.companion) {
            killAll();
            return;
        }
        WatchActivity.locked(c, () -> {
            WatchActivity.retire(c);
            killAll();
            return null;
        });
    }

    private static void stopDevice(Context c) {
        NativeStopwatch.stop();
        closeVideo();
        boolean watch = Device.current(c) == Device.WATCH;
        killAll(!watch, watch);
    }

    private static void killAll() {
        closeVideo();
        killAll(!WatchActivity.companion, true);
    }

    private static boolean watchProcess(File proc) throws ErrnoException {
        String cwd = Os.readlink(proc + "/cwd");
        return cwd.endsWith("/files/watch") || cwd.endsWith("/files/watch/gpu");
    }

    private static void killAll(boolean others, boolean watch) {
        long began = android.os.SystemClock.uptimeMillis();
        File[] entries = new File("/proc").listFiles();
        if (entries == null) return;
        int self = android.os.Process.myPid();
        int uid = android.os.Process.myUid();
        int mine = 0;
        java.util.List<Integer> hosts = new java.util.ArrayList<>();
        for (File e : entries) {
            int pid;
            try {
                pid = Integer.parseInt(e.getName());
            } catch (NumberFormatException x) {
                continue;
            }
            if (pid == self) continue;
            try {
                if (Os.stat(e.getPath()).st_uid != uid) continue;
            } catch (ErrnoException x) {
                continue;
            }
            ++mine;
            try {
                if (others != watch && watchProcess(e) != watch) continue;
                String exe = exePath(Os.readlink("/proc/" + pid + "/exe"));
                if (exe.endsWith("/libikernel.so")) {
                    android.os.Process.killProcess(pid);
                } else if (exe.endsWith("/" + Gpu.HOST)) {
                    hosts.add(pid);
                } else {
                    for (String program : Gpu.PROGRAMS)
                        if (exe.endsWith("/" + program)) android.os.Process.killProcess(pid);
                }
            } catch (ErrnoException x) {
            }
        }
        Log.i(TAG, "killAll: " + entries.length + " entries, " + mine + " ours, "
                + (android.os.SystemClock.uptimeMillis() - began) + " ms");
        for (int pid : hosts) {
            try {
                Os.kill(pid, android.system.OsConstants.SIGTERM);
            } catch (ErrnoException x) {
            }
        }
        long deadline = android.os.SystemClock.uptimeMillis() + HOST_EXIT_MS;
        for (int pid : hosts) {
            while (new File("/proc/" + pid).exists() && android.os.SystemClock.uptimeMillis() < deadline) {
                try {
                    Thread.sleep(50);
                } catch (InterruptedException x) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
            if (new File("/proc/" + pid).exists()) android.os.Process.killProcess(pid);
        }
    }

    private static int countOwnProcesses(boolean watch) {
        File[] entries = new File("/proc").listFiles();
        if (entries == null) return -1;
        int self = android.os.Process.myPid();
        int uid = android.os.Process.myUid();
        int count = 0;
        for (File e : entries) {
            int pid;
            try {
                pid = Integer.parseInt(e.getName());
            } catch (NumberFormatException x) {
                continue;
            }
            if (pid == self) continue;
            try {
                if (Os.stat(e.getPath()).st_uid != uid) continue;
                String exe = exePath(Os.readlink("/proc/" + pid + "/exe"));
                if (isManagedProgram(exe) && watchProcess(e) == watch) ++count;
            } catch (ErrnoException x) {
            }
        }
        return count;
    }

    private static boolean isManagedProgram(String exe) {
        if (exe.endsWith("/libikernel.so")) return true;
        for (String program : Gpu.PROGRAMS)
            if (exe.endsWith("/" + program)) return true;
        return false;
    }

    private static String exePath(String path) {
        final String suffix = " (deleted)";
        return path.endsWith(suffix) ? path.substring(0, path.length() - suffix.length()) : path;
    }

    private static final long HOST_EXIT_MS = 3000;
}
