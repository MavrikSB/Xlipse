// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.Socket;

final class Kernel {
    private static native boolean startAvc(String endpoint);
    private static String avcEndpoint;

    private static void configureAvc(ProcessBuilder child) {
        try {
            if (avcEndpoint == null) {
                System.loadLibrary("idroidavc");
                String name = "idroid-avc-" + java.util.UUID.randomUUID();
                if (!startAvc(name)) return;
                avcEndpoint = name;
            }
            child.environment().put("IDROID_AVC", avcEndpoint);
        } catch (UnsatisfiedLinkError e) {
            Log.w(TAG, "Android encoder unavailable", e);
        }
    }

    private static final String TAG = "iDroid";
    private static final long PANEL_GONE_MS = 5000;
    static volatile int panelPort = PanelLink.PORT;
    static volatile BootStats stats;
    private static volatile String activeMacPanelSpec;
    private static volatile File lastMacPanelFile;
    private static Process process;
    private static volatile int generation;
    private static final Object bootLock = new Object();

    enum State { NO_FIRMWARE, RUNNING, FAILED }

    private Kernel() { }

    static File home(Context c) {
        return Device.current(c).home(c);
    }

    static boolean hasFirmware(Context c) {
        return new File(home(c), "root/sbin/launchd").exists();
    }

    static synchronized State boot(Context c) {
        if (!hasFirmware(c)) return State.NO_FIRMWARE;
        if (process != null && process.isAlive()) return State.RUNNING;
        ExitReport.finish();
        NetworkLink.start(c, home(c));
        panelPort = savedPort(c);
        if (panelAnswers(c)) {
            if (Device.current(c) == Device.MAC) activeMacPanelSpec = savedMacPanelSpec(c);
            return State.RUNNING;
        }
        synchronized (bootLock) {
            killAll();
            ++generation;
        }
        BootStats boot = new BootStats(android.os.SystemClock.elapsedRealtime(), DisplayLink.frames());
        stats = boot;
        File home = home(c);
        java.util.List<String> extra = lines(new File(home, "ikernel.args"));
        Integer override = overridePort(extra);
        int port = override != null ? override : freePorts();
        HomeReady.forget(c);
        SafeModeNotice.forget(c);
        OrientationLockSync.forget(c);
        new InstallJobs(home).discardPreviews();
        String ikernel = c.getApplicationInfo().nativeLibraryDir + "/libikernel.so";
        java.util.List<String> cmd = new java.util.ArrayList<>();
        cmd.add(ikernel);
        cmd.add("--root");
        cmd.add(new File(home, "root").getPath());
        
        
        
        cmd.add("--panel-port");
        cmd.add("0");
        cmd.add("--panel-socket");
        cmd.add(PanelLink.socketPath(c).getPath());
        cmd.add("--audio-socket");
        cmd.add(AudioLink.socketPath(c).getPath());
        Device device = Device.current(c);
        cmd.add("--battery-socket");
        cmd.add(BatteryLink.socketPath(c).getPath());
        cmd.add("--torch-socket");
        cmd.add(TorchLink.socketPath(c).getPath());
        if (device.ios()) {
            cmd.add("--wifi-socket");
            cmd.add(WifiLink.socketPath(c).getPath());
        }
        boolean camera = device != Device.PHONE || GuestFiles.cameraOn(c);
        GuestFiles.install(c, new File(home, "root"), camera);
        PhoneDisplay display = null;
        String macPanelSpec = null;
        if (device == Device.PHONE) {
            if (!extra.contains("--usb-bluetooth") && BluetoothLink.enabled(c)) cmd.add("--android-bluetooth");
            android.content.SharedPreferences prefs = c.getSharedPreferences(PhoneDisplay.PREFS, Context.MODE_PRIVATE);
            int quality = prefs.getInt(PhoneDisplay.SCALE, 3);
            try {
                display = Device.phoneDisplay(c, PhoneDisplay.defaultPoints(c), quality).effective(extra);
            } catch (IllegalArgumentException e) {
                return launchFailed(c, boot, "Invalid phone display option", e);
            }
            int scale = display == null ? 3 : display.scale;
            int previous = prefs.getInt("boot-scale", 0);
            if (previous != scale) {
                if (PhoneDisplay.refreshScale(new File(home, "root"), previous, scale))
                    prefs.edit().putInt("boot-scale", scale).commit();
                else Log.w(TAG, "could not refresh MobileGestalt scale");
            }
            if (display != null && !extra.contains("--phone-display")) {
                cmd.add("--phone-display");
                cmd.add(display.spec());
            }
        } else if (device == Device.MAC) {
            int[] geom = Device.macPanelGeometry(c);
            macPanelSpec = MacDesktop.panelSpec(geom);
            cmd.add("--panel");
            cmd.add(macPanelSpec);
            cmd.add("--touch-rotate");
            cmd.add("0");
        }
        java.util.List<String> gpu = Gpu.start(c, home, display, camera);
        cmd.addAll(gpu);
        boolean cpuDisplay = gpu.isEmpty() || gpu.contains("--gpu-only");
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
        if (override == null) {
            cmd.add("--panel-port");
            cmd.add(String.valueOf(port));
        }
        if (device == Device.PHONE && cmd.contains("--android-bluetooth") && BootStats.requestsGpu(cmd)) {
            java.util.Collections.addAll(cmd, "--guest-env", "CA_DISABLE_COMPUTE_CLASSIC_VAR_BLUR=1",
                    "--guest-env", "CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1",
                    "--guest-env", "CA_BACKDROP_SCALE=0.25",
                    "--guest-env", "CA_BACKDROP_LUMA_RATE_OVERRIDE=15",
                    "--guest-env", "CA_BACKDROP_THROTTLE_CONSTANT=4");
        }

        cmd.addAll(extra);
        boolean requestsGpu = BootStats.requestsGpu(cmd);
        if (device.ios()) Locales.apply(c, new File(home, "root"));
        java.util.List<String> program = lines(new File(home, "ikernel.run"));
        if (program.isEmpty()) cmd.add("/sbin/launchd"); else cmd.addAll(program);
        Gpu.keepPrevious(new File(home, "ikernel.log"));
        File ended = new File(home, "ikernel.reboot");
        ended.delete();
        final int thisBoot = generation;
        try {
            ProcessBuilder builder = new ProcessBuilder(cmd)
                    .directory(home)
                    .redirectErrorStream(true)
                    .redirectOutput(new File(home, "ikernel.log"));
            if (device == Device.PHONE && cmd.contains("--android-bluetooth")) {
                int wifi = cmd.indexOf("--wifi-socket");
                if (wifi >= 0) {
                    cmd.remove(wifi + 1);
                    cmd.remove(wifi);
                }
                BluetoothLink.configure(c, builder);
            }
            if (device == Device.PHONE) configureAvc(builder);
            process = builder.start();
            synchronized (boot) {
                boot.launched = android.os.SystemClock.elapsedRealtime();
                boot.child = process;
                boot.gpu = requestsGpu;
                boot.serviceGpu = gpu.contains("--gpu-only");
            }
            ExitReport.watch(c, process);
            activeMacPanelSpec = macPanelSpec;
            saveMacPanelSpec(c, macPanelSpec);
            panelPort = port;
            savePort(c, port);
            Log.i(TAG, "booted: " + ikernel);
            watchEnd(c.getApplicationContext(), process, ended, thisBoot);
            return State.RUNNING;
        } catch (IOException e) {
            return launchFailed(c, boot, "cannot start ikernel", e);
        }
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

    static void report(int boot, Runnable report) {
        synchronized (bootLock) {
            if (boot == generation) report.run();
        }
    }

    static boolean ended() {
        Process p = process;
        return p != null && !p.isAlive();
    }

    static String why(Context c) {
        File log = new File(home(c), "ikernel.log");
        final int tail = 64 * 1024;
        try (java.io.RandomAccessFile f = new java.io.RandomAccessFile(log, "r")) {
            long from = Math.max(0, f.length() - tail);
            f.seek(from);
            byte[] b = new byte[(int) (f.length() - from)];
            f.readFully(b);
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
        BackgroundService.stop();
        if (!d.ios()) WifiLink.stop();
        ExitReport.finish();
        killAll();
        stats = null;
        process = null;
        activeMacPanelSpec = null;
        saveMacPanelSpec(c, null);
        long deadline = android.os.SystemClock.uptimeMillis() + PANEL_GONE_MS;
        while (panelAnswers(c) && android.os.SystemClock.uptimeMillis() < deadline)
            android.os.SystemClock.sleep(50);
        Device.select(c, d);
    }

    static File trash(Context c) {
        return new File(c.getFilesDir(), "deleting");
    }

    static synchronized boolean deleteSystem(Context c, Device d) {
        if (d == Device.current(c)) switchTo(c, d);
        File home = d.home(c), trash = trash(c);
        trash.mkdirs();
        boolean moved = true;
        for (String name : new String[] {"root", "root.new", "firmware", "pending-shares"}) {
            File f = new File(home, name);
            if (!f.exists()) continue;
            File to = new File(trash, d.model + "-" + name + "-" + System.nanoTime());
            if (!f.renameTo(to)) {
                Log.w(TAG, "cannot move " + f + " aside");
                moved = false;
            }
        }
        return moved;
    }

    static boolean finishDeleting(Context c) {
        return FirmwareInstall.deleteTree(trash(c));
    }

    static synchronized void restartPhone(Context c) {
        if (Device.current(c) != Device.PHONE || !hasFirmware(c)) return;
        switchTo(c, Device.PHONE);
        boot(c);
    }

    static synchronized void restartMac(Context c) {
        if (Device.current(c) != Device.MAC || !hasFirmware(c)) return;
        switchTo(c, Device.MAC);
        boot(c);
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
    }

    static volatile EndListener onEnd;

    private static final int HALT_STATUS = 'H', RESTART_STATUS = 'R';

    
    static boolean expectedExit(int status) {
        return status == 0 || status == HALT_STATUS || status == RESTART_STATUS;
    }

    









    private static void watchEnd(Context c, Process p, File ended, int boot) {
        Thread t = new Thread(() -> {
            try {
                p.waitFor();
            } catch (InterruptedException e) {
                return;
            }
            boolean restart;
            synchronized (bootLock) {
                if (boot != generation) return;
                String how = null;
                try {
                    how = new String(java.nio.file.Files.readAllBytes(ended.toPath()),
                            java.nio.charset.StandardCharsets.US_ASCII).trim();
                } catch (IOException e) {
                }
                ended.delete();
                int status = p.exitValue();
                if ("restart".equals(how) || (how == null && status == RESTART_STATUS)) restart = true;
                else if ("halt".equals(how) || (how == null && status == HALT_STATUS)) restart = false;
                else return;
                ++generation;
                Log.i(TAG, "iOS ended itself: " + (restart ? "restart" : "shut down"));
            }
            shutdown();
            EndListener l = onEnd;
            if (l != null) l.onEnd(restart);
            else if (restart) boot(c);
        }, "ikernel-end");
        t.setDaemon(true);
        t.start();
    }

    static synchronized void shutdown() {
        BackgroundService.stop();
        WifiLink.stop();
        ExitReport.finish();
        TorchLink.turnOff();
        killAll();
        stats = null;
        process = null;
        activeMacPanelSpec = null;
        File f = lastMacPanelFile;
        if (f != null) f.delete();
    }

    private static boolean panelAnswers() {
        int port = panelPort;
        if (port <= 0) return false;
        try (Socket s = new Socket()) {
            s.connect(new InetSocketAddress("127.0.0.1", port), 300);
            s.setSoTimeout(1000);
            byte[] magic = new byte[4];
            new java.io.DataInputStream(s.getInputStream()).readFully(magic);
            return java.nio.ByteBuffer.wrap(magic).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt()
                    == PanelLink.POWER;
        } catch (IOException e) {
            return false;
        }
    }
    private static Integer overridePort(java.util.List<String> args) {
        Integer port = null;
        for (int i = 0; i < args.size(); i++) {
            String arg = args.get(i);
            if (!arg.startsWith("-")) break;
            if ("--panel-port".equals(arg) && i + 1 < args.size()) {
                try {
                    int p = Integer.parseInt(args.get(++i));
                    port = p > 0 && p < 65535 ? p : 0;
                } catch (NumberFormatException e) {
                    port = 0;
                }
            } else if (i + 1 < args.size()) {
                i++;
            }
        }
        return port;
    }
    private static int freePorts() {
        long deadline = android.os.SystemClock.uptimeMillis() + 1000;
        while (!canBind(PanelLink.PORT) || !canBind(PanelLink.PORT + 1)) {
            if (android.os.SystemClock.uptimeMillis() < deadline) {
                android.os.SystemClock.sleep(50);
                continue;
            }
            for (int port = PanelLink.PORT + 2; port < PanelLink.PORT + 34; port += 2) {
                if (canBind(port) && canBind(port + 1)) {
                    Log.w(TAG, "another program has port " + PanelLink.PORT + ": the panel link on " + port);
                    return port;
                }
            }
            break;
        }
        return PanelLink.PORT;
    }
    private static boolean canBind(int port) {
        try (java.net.ServerSocket s = new java.net.ServerSocket()) {
            s.setReuseAddress(true);
            s.bind(new InetSocketAddress("127.0.0.1", port));
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    static synchronized void shutdownAll() {
        synchronized (bootLock) { ++generation; }  
        shutdown();
    }
    private static boolean panelAnswers(Context c) {
        File path = PanelLink.socketPath(c);
        if (!path.exists()) return false;
        if (DisplayLink.LOADED) return DisplayLink.listening(path.getPath());
        try {
            HostSocket.connect(path).close();
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    private static File portFile(Context c) {
        return new File(home(c), "panel.port");
    }

    private static int savedPort(Context c) {
        java.util.List<String> saved = lines(portFile(c));
        try {
            int port = saved.isEmpty() ? PanelLink.PORT : Integer.parseInt(saved.get(0));
            return port >= 0 && port < 65535 ? port : PanelLink.PORT;
        } catch (NumberFormatException e) {
            return PanelLink.PORT;
        }
    }

    private static void savePort(Context c, int port) {
        File f = portFile(c);
        if (port == PanelLink.PORT) {
            f.delete();
            return;
        }
        try (java.io.FileWriter w = new java.io.FileWriter(f)) {
            w.write(port + "\n");
        } catch (IOException e) {
            Log.w(TAG, "cannot keep the panel link's port", e);
        }
    }

    private static void killAll() {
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
                String exe = Os.readlink("/proc/" + pid + "/exe");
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

    private static final long HOST_EXIT_MS = 3000;
}
