// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Arrays;
import java.util.Enumeration;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

final class GuestFiles {
    private static final String TAG = "iDroid";

    private GuestFiles() { }

    static void install(Context c, File root) {
        Device device = Device.current(c);
        if (device == Device.MAC) {
            copy(c, "assets/audio-mac/iDroidAudio.driver/", new File(root, "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver"));
            copy(c, "assets/daemons-mac/", new File(root, "usr/libexec"));
            daemonJobs(c, root);
            timeZone(root, device);
            registry(c, root);
            return;
        }
        if (!device.ios()) {
            daemonJobs(c, root);
            registry(c, root);
            return;
        }
        copy(c, "assets/audio/iDroidAudio.driver/", new File(root, "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver"));
        copy(c, "assets/daemons/", new File(root, "usr/libexec"));
        daemonJobs(c, root);
        shallowFramebuffer(root);
        effects(c, root);
        timeZone(root, device);
        registry(c, root);
        if (cameraOn(c)) camera(c, root);
        else cameraOff(root);
    }

    static boolean cameraOn(Context c) {
        return new File(c.getFilesDir(), "ios-camera").exists();
    }

    static void setCameraOn(Context c, boolean on) {
        File f = new File(c.getFilesDir(), "ios-camera");
        try {
            if (on) f.createNewFile(); else f.delete();
        } catch (IOException e) {
            Log.w(TAG, "cannot keep the camera setting", e);
        }
    }

    static boolean liquidGlass(Context c) {
        return !new File(c.getFilesDir(), "ios-no-glass").exists();
    }

    static void setLiquidGlass(Context c, boolean on) {
        flag(new File(c.getFilesDir(), "ios-no-glass"), !on);
    }

    static boolean reducedMotion(Context c) {
        return new File(c.getFilesDir(), "ios-reduce-motion").exists();
    }

    static void setReducedMotion(Context c, boolean on) {
        flag(new File(c.getFilesDir(), "ios-reduce-motion"), on);
    }

    private static void flag(File f, boolean on) {
        try {
            if (on) f.createNewFile(); else f.delete();
        } catch (IOException e) {
            Log.w(TAG, "cannot keep the effects setting", e);
        }
    }

    private static void effects(Context c, File root) {
        File f = new File(root, "private/var/Managed Preferences/mobile/com.apple.Accessibility.plist");
        boolean glass = liquidGlass(c), motion = reducedMotion(c);
        if (glass && !motion) {
            if (f.exists() && !f.delete()) Log.w(TAG, "cannot give iOS its own effects settings back");
            return;
        }
        String plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                + "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                + "<plist version=\"1.0\">\n<dict>\n"
                + (glass ? "" : "\t<key>EnhancedBackgroundContrastEnabled</key>\n\t<true/>\n")
                + (motion ? "\t<key>ReduceMotionEnabled</key>\n\t<true/>\n" : "")
                + "</dict>\n</plist>\n";
        try {
            byte[] want = plist.getBytes(java.nio.charset.StandardCharsets.UTF_8);
            if (f.isFile() && Arrays.equals(readAll(f), want)) return;
            managed(f, want);
        } catch (IOException e) {
            Log.w(TAG, "cannot lighten iOS's effects", e);
        }
    }

    private static void managed(File f, byte[] data) throws IOException {
        if (!f.getParentFile().isDirectory() && !f.getParentFile().mkdirs()) throw new IOException("no " + f.getParent());
        File fresh = new File(f.getPath() + ".new");
        try (OutputStream out = new FileOutputStream(fresh)) {
            out.write(data);
        }
        fresh.setReadable(true, false);
        if (!fresh.renameTo(f)) throw new IOException("cannot put " + f + " in place");
    }

    private static void cameraOff(File root) {
        File provider = new File(root, "System/Library/MediaCapture/ISP.mediacapture");
        if (provider.exists() && !provider.delete()) Log.w(TAG, "cannot remove iOS's camera provider");
        File profile = new File(root, "System/Library/PrivateFrameworks/CMCapture.framework/D27/AVCaptureSession.plist");
        File original = new File(profile.getPath() + ".idroid-original");
        if (!original.isFile()) return;
        try {
            if (java.util.Arrays.equals(java.nio.file.Files.readAllBytes(original.toPath()),
                    java.nio.file.Files.readAllBytes(profile.toPath()))) return;
            File next = new File(profile.getPath() + ".xlipse-next");
            java.nio.file.Files.copy(original.toPath(), next.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            java.nio.file.Files.move(next.toPath(), profile.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING,
                    java.nio.file.StandardCopyOption.ATOMIC_MOVE);
        } catch (IOException e) {
            Log.w(TAG, "cannot put iOS's camera profile back", e);
        }
    }

    private static void camera(Context c, File root) {
        File staging = new File(c.getFilesDir(), "camera-provider");
        if (copy(c, "assets/camera/", staging) == 0) return;
        try {
            org.json.JSONObject lenses = CameraLink.capabilities(c);
            File inventory = new File(c.getFilesDir(), "camera-capabilities.json");
            android.util.AtomicFile file = new android.util.AtomicFile(inventory);
            FileOutputStream out = file.startWrite();
            try {
                out.write(lenses.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
                file.finishWrite(out);
            } catch (IOException e) {
                file.failWrite(out);
                throw e;
            }
            if (lenses.length() == 0) return;
            File fwprep = new File(c.getApplicationInfo().nativeLibraryDir, "libfwprep.so");
            Process p = new ProcessBuilder(fwprep.getPath(), "camera", root.getPath(),
                    new File(staging, "ISP.mediacapture").getPath(), inventory.getPath())
                    .redirectErrorStream(true)
                    .redirectOutput(new File(c.getFilesDir(), "fwprep-camera.log")).start();
            if (!p.waitFor(30, java.util.concurrent.TimeUnit.SECONDS)) {
                p.destroyForcibly();
                Log.w(TAG, "Camera preparation timed out");
            } else if (p.exitValue() != 0) Log.w(TAG, "Camera preparation failed (files/fwprep-camera.log)");
        } catch (IOException | android.hardware.camera2.CameraAccessException | org.json.JSONException | SecurityException e) {
            Log.w(TAG, "Cannot prepare camera", e);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private static void timeZone(File root, Device device) {
        String zone = java.util.TimeZone.getDefault().getID();
        if (!zone.matches("[A-Za-z0-9_+-]+(/[A-Za-z0-9_+-]+)*")) return;
        if (!new File(root, "usr/share/zoneinfo.default/" + zone).isFile()) {
            Log.w(TAG, "Guest zone data has no " + zone + ": its time zone stays as it is");
            return;
        }
        String target = "/var/db/timezone/zoneinfo/" + zone;
        setTimeZoneLink(new File(root, "private/var/db/timezone/localtime"), target);
        if (device == Device.MAC) setTimeZoneLink(new File(root, "private/etc/localtime"), target);
    }

    private static void setTimeZoneLink(File link, String target) {
        try {
            if (target.equals(android.system.Os.readlink(link.getPath()))) return;
        } catch (android.system.ErrnoException e) {
        }
        try {
            File fresh = new File(link.getPath() + ".new");
            fresh.delete();
            link.getParentFile().mkdirs();
            android.system.Os.symlink(target, fresh.getPath());
            android.system.Os.rename(fresh.getPath(), link.getPath());
        } catch (android.system.ErrnoException e) {
            Log.w(TAG, "cannot set guest time zone at " + link, e);
        }
    }

    private static void registry(Context c, File root) {
        File fwprep = new File(c.getApplicationInfo().nativeLibraryDir, "libfwprep.so");
        if (!fwprep.exists()) return;
        File tree = new File(FirmwareDownload.dir(c), Device.current(c).deviceTree());
        java.util.List<String> cmd = new java.util.ArrayList<>(
                Arrays.asList(fwprep.getPath(), "registry", "-root", root.getPath()));
        if (tree.exists()) cmd.add(tree.getPath());
        try {
            Process p = new ProcessBuilder(cmd)
                    .redirectErrorStream(true)
                    .redirectOutput(new File(root.getParentFile(), "fwprep-registry.log"))
                    .start();
            if (!p.waitFor(30, java.util.concurrent.TimeUnit.SECONDS)) p.destroy();
            else if (p.exitValue() != 0) Log.w(TAG, "fwprep registry failed (files/fwprep-registry.log)");
        } catch (IOException e) {
            Log.w(TAG, "cannot make the registry again", e);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private static void shallowFramebuffer(File root) {
        File f = new File(root, "private/var/Managed Preferences/mobile/.GlobalPreferences.plist");
        String key = "CAEnableDeepFramebuffer";
        try {
            if (f.exists() && new String(readAll(f), java.nio.charset.StandardCharsets.ISO_8859_1).contains(key)) return;
            String plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                    + "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                    + "<plist version=\"1.0\">\n<dict>\n\t<key>" + key + "</key>\n\t<false/>\n</dict>\n</plist>\n";
            managed(f, plist.getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (IOException e) {
            Log.w(TAG, "cannot set the framebuffer's depth", e);
        }
    }

    private static void daemonJobs(Context c, File root) {
        if (!new File(root, "System/Library/xpc/launchd.plist").exists()
                && !new File(root, "System/Library/xpc/launchd.plist.orig").exists()) return;
        try {
            File fwprep = new File(c.getApplicationInfo().nativeLibraryDir, "libfwprep.so");
            if (!fwprep.exists()) {
                Log.w(TAG, "no fwprep in this build: cannot register guest daemons");
                return;
            }
            Process p = new ProcessBuilder(fwprep.getPath(), "job", "-root", root.getPath())
                    .redirectErrorStream(true)
                    .redirectOutput(new File(root.getParentFile(), "fwprep-job.log"))
                    .start();
            if (!p.waitFor(30, java.util.concurrent.TimeUnit.SECONDS)) p.destroy();
            else if (p.exitValue() != 0) Log.w(TAG, "fwprep job failed (files/fwprep-job.log)");
        } catch (IOException e) {
            Log.w(TAG, "cannot register guest daemons", e);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    static int copy(Context c, String prefix, File to) {
        int files = 0;
        try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
            for (Enumeration<? extends ZipEntry> all = apk.entries(); all.hasMoreElements(); ) {
                ZipEntry e = all.nextElement();
                if (e.isDirectory() || !e.getName().startsWith(prefix)) continue;
                files++;
                File f = new File(to, e.getName().substring(prefix.length()));
                if (!f.getCanonicalPath().startsWith(to.getCanonicalPath() + File.separator)) continue;
                f.getParentFile().mkdirs();
                byte[] bytes;
                try (InputStream in = apk.getInputStream(e)) {
                    bytes = readAll(in);
                }
                if (!f.exists() || f.length() != bytes.length || !Arrays.equals(bytes, readAll(f))) {
                    File fresh = new File(f.getPath() + ".new");
                    try (OutputStream out = new FileOutputStream(fresh)) {
                        out.write(bytes);
                    }
                    if (!fresh.renameTo(f)) throw new IOException("cannot put " + f + " in place");
                }
                f.setExecutable(true, false);
                readableByAll(to, f);
            }
        } catch (IOException e) {
            Log.w(TAG, "cannot install " + prefix, e);
            return 0;
        }
        return files;
    }

    static void readableByAll(File top, File f) {
        f.setReadable(true, false);
        for (File d = f.getParentFile(); d != null; d = d.getParentFile()) {
            d.setReadable(true, false);
            d.setExecutable(true, false);
            if (d.equals(top)) break;
        }
    }

    private static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream all = new ByteArrayOutputStream();
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) all.write(buf, 0, n);
        return all.toByteArray();
    }

    private static byte[] readAll(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            return readAll(in);
        }
    }
}
