// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.net.Uri;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import java.io.FileDescriptor;
import java.util.Collections;
import java.util.UUID;
import android.os.ParcelFileDescriptor;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;

final class FirmwareInstall {
    private static final String TAG = "iDroid";

    private static final String[] STEPS = {"system", "cryptex", "cache", "registry", "data"};
    private static volatile long[] weights = Device.PHONE.installWeights;

    static long total() {
        long t = 0;
        for (long w : weights) t += w;
        return t;
    }

    enum Phase { IDLE, RUNNING, DONE, FAILED }

    static final class Status {
        volatile Phase phase = Phase.IDLE;
        volatile int step = -1;
        volatile long done;
        volatile long startedAt;
        volatile String error;
    }

    static final Status status = new Status();

    private final Context context;
    private final Uri local;
    private volatile Process process;
    private volatile boolean stopped;
    private final Device device;

    FirmwareInstall(Context c) {
        this(c, (Uri) null);
    }

    FirmwareInstall(Context c, Uri local) {
        this(c, local, Device.current(c));
    }

    FirmwareInstall(Context c, Device device) {
        this(c, null, device);
    }

    FirmwareInstall(Context c, Uri local, Device device) {
        context = c.getApplicationContext();
        this.local = local;
        this.device = device;
    }

    static File staging(Context c) {
        return FirmwareStaging.dir(Kernel.home(c));
    }

    static String stepText(Context c, int step) {
        switch (step >= 0 && step < STEPS.length ? STEPS[step] : "") {
            case "system": return c.getString(R.string.install_system);
            case "cryptex": return c.getString(R.string.install_cryptex);
            case "cache": return c.getString(R.string.install_cache);
            case "registry": return c.getString(R.string.install_registry);
            case "data": return c.getString(R.string.install_data);
            default: return c.getString(R.string.install_starting);
        }
    }

    static String progressDetail(Context c) {
        if (status.phase == Phase.RUNNING) {
            long done = status.done, total = total();
            double elapsed = (System.nanoTime() - status.startedAt) / 1e9;
            if (elapsed >= 10 && done > 0 && done >= total / 100.0 && done < total) {
                double left = elapsed * (total - done) / done;
                if (left <= 24 * 60 * 60)
                    return c.getString(R.string.time_left, Setup.duration(c, (long) left));
            }
        }
        return c.getString(R.string.install_keep_open);
    }

    void stop() {
        stopped = true;
        Process p = process;
        if (p != null) p.destroyForcibly();
    }

    boolean run() {
        final Device device = this.device;
        final long[] WEIGHTS = weights = device.installWeights;
        status.step = -1;
        status.done = 0;
        status.startedAt = System.nanoTime();
        status.error = null;
        status.phase = Phase.RUNNING;
        File home = Kernel.home(context), root = new File(home, "root"), staging = staging(context);
        File firmware = FirmwareDownload.dir(context, device);
        String libs = context.getApplicationInfo().nativeLibraryDir;
        String lastError = null;
        File socketPath = local == null ? null : new File(home, "ipsw-" + UUID.randomUUID().toString().substring(0, 12) + ".sock");
        try (ParcelFileDescriptor fd = local == null ? null : context.getContentResolver().openFileDescriptor(local, "r")) {
            if (local != null && fd == null) throw new IOException("Cannot open local IPSW");
            ProcessBuilder b = new ProcessBuilder(Pin.wrap(libs + "/libfwprep.so", "install",
                    "-firmware", firmware.getPath(),
                    "-root", staging.getPath(),
                    "-ikernel", libs + "/libikernel.so",
                    "-device", device.model))
                    .directory(home)
                    .redirectError(new File(home, "fwprep.log"));
            b.command().add("-keep");
            if (!device.latest()) Collections.addAll(b.command(), "-version", device.version);
            if (fd != null) {
                try { Os.lseek(fd.getFileDescriptor(), 0, OsConstants.SEEK_SET); }
                catch (android.system.ErrnoException e) { throw new IOException("Select a local, seekable IPSW file", e); }
                b.command().add("-local-ipsw");
                b.command().add("-local-ipsw-socket");
                b.command().add(socketPath.getAbsolutePath());
            }
            process = b.start();
            if (stopped) process.destroyForcibly();
            if (fd != null && !stopped) sendFirmwareFd(socketPath, fd);
            long base = 0;
            boolean finished = false;
            try (BufferedReader r = new BufferedReader(new InputStreamReader(process.getInputStream()))) {
                for (String line; (line = r.readLine()) != null; ) {
                    String[] w = line.split(" ", 3);
                    if (w[0].equals("step") && w.length > 1) {
                        if (status.step >= 0) base += WEIGHTS[status.step];
                        status.step = indexOf(w[1]);
                        if (w[1].equals("done")) finished = true;
                        status.done = base;
                    } else if (w[0].equals("progress") && w.length > 2 && status.step >= 0) {
                        long a = Long.parseLong(w[1]), t = Long.parseLong(w[2].split(" ")[0]);
                        long weight = WEIGHTS[status.step];
                        long part = status.step <= 1 ? Math.min(a, weight) : (t > 0 ? (long) (weight * ((double) a / t)) : 0);
                        status.done = base + part;
                    } else if (w[0].equals("error")) {
                        lastError = line.substring(6);
                    }
                }
            }
            int exit = process.waitFor();
            if (stopped) {
                status.phase = Phase.IDLE;
                return false;
            }
            if (exit != 0 || !finished) throw new IOException(lastError != null ? lastError : "fwprep exited with " + exit);
            AndroidFolder.stop(device);
            if (!GuestFiles.cancelAppCryptexBackfill(root))
                throw new IOException("the App cryptex download did not stop");
            if (root.exists() && !deleteTree(root)) throw new IOException("cannot remove the old " + root);
            if (local == null) cleanupMarker(firmware).createNewFile();
            if (!staging.renameTo(root)) throw new IOException("cannot rename " + staging);
            finishCleanup(device, firmware);
            status.done = total();
            status.phase = Phase.DONE;
            Log.i(TAG, "firmware installed");
            return true;
        } catch (IOException | InterruptedException | RuntimeException e) {
            Log.e(TAG, "firmware install failed (files/fwprep.log)", e);
            String message = stopped ? null : integrityError(device, lastError);
            status.error = message != null ? message : context.getString(R.string.install_failed, e.getMessage());
            status.phase = stopped ? Phase.IDLE : Phase.FAILED;
            return false;
        } finally {
            Process p = process;
            if (p != null && p.isAlive()) {
                p.destroyForcibly();
                try { p.waitFor(); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
            }
            process = null;
            if (socketPath != null) socketPath.delete();
            if (local != null)
                new File(FirmwareDownload.dir(context), device.deviceTree() + ".local").delete();
            if (status.phase != Phase.DONE) deleteTree(staging);
        }
    }

    private static File cleanupMarker(File firmware) {
        return new File(firmware, "installed");
    }

    static boolean cleanupPending(File firmware) {
        return cleanupMarker(firmware).exists();
    }

    static void finishCleanup(Device device, File firmware) {
        if (!cleanupPending(firmware)) return;
        boolean gone = true;
        for (String member : device.members) {
            String name = member.substring(member.lastIndexOf('/') + 1);
            if (name.equals(device.deviceTree())) continue;
            for (File f : new File[] {new File(firmware, name), new File(firmware, name + ".key")}) {
                if (f.delete() || !f.exists()) continue;
                Log.w(TAG, "cannot delete " + f);
                gone = false;
            }
        }
        if (gone) cleanupMarker(firmware).delete();
    }

    private String integrityError(Device device, String error) {
        if (error == null) return null;
        String[] causes = error.split(": ");
        for (int i = 0; i + 1 < causes.length; i++) {
            String cause = causes[i + 1];
            if (!(cause.startsWith("invalid ") && (cause.endsWith(" HMAC") || cause.contains(" checksum")))
                    && !cause.startsWith("integrity check failed")) continue;
            for (String member : device.members) {
                if (!causes[i].equals(FirmwareDownload.file(context, member).getPath())) continue;
                if (local != null) return context.getString(R.string.install_corrupt_local);
                return FirmwareDownload.deleteMember(context, member)
                        ? context.getString(R.string.install_corrupt_download) : null;
            }
        }
        return null;
    }

    private void sendFirmwareFd(File path, ParcelFileDescriptor fd) throws IOException, InterruptedException {
        long deadline = System.nanoTime() + 15_000_000_000L;
        IOException last = null;
        while (!stopped && process.isAlive() && System.nanoTime() < deadline) {
            try (LocalSocket socket = new LocalSocket()) {
                try {
                    socket.connect(new LocalSocketAddress(path.getAbsolutePath(), LocalSocketAddress.Namespace.FILESYSTEM));
                } catch (IOException e) {
                    last = e;
                    Thread.sleep(50);
                    continue;
                }
                if (socket.getPeerCredentials().getUid() != android.os.Process.myUid())
                    throw new IOException("Unexpected firmware socket peer");
                socket.setFileDescriptorsForSend(new FileDescriptor[]{fd.getFileDescriptor()});
                socket.getOutputStream().write(1);
                socket.getOutputStream().flush();
                return;
            }
        }
        throw new IOException("Firmware descriptor handoff failed", last);
    }

    private static int indexOf(String step) {
        for (int i = 0; i < STEPS.length; i++) if (STEPS[i].equals(step)) return i;
        return -1;
    }

    static boolean deleteTree(File f) {
        if (f.isDirectory() && !java.nio.file.Files.isSymbolicLink(f.toPath())) {
            if (!f.canWrite() || !f.canExecute() || !f.canRead()) {
                f.setReadable(true, true);
                f.setWritable(true, true);
                f.setExecutable(true, true);
            }
            File[] all = f.listFiles();
            if (all != null) for (File c : all) deleteTree(c);
        }
        return f.delete() || !f.exists();
    }
}
