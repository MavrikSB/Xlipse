

package dev.idroid.panel;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.util.Arrays;
import java.util.Enumeration;
import java.util.zip.GZIPInputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

final class GuestFiles {
    private static final String TAG = "iDroid";

    private GuestFiles() { }

    static void install(Context c, File root, boolean enableCamera) {
        Device device = Device.current(c);
        if (device == Device.MAC) {
            copyCached(c, "assets/audio-mac/iDroidAudio.driver/", new File(root, "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver"));
            copyCached(c, "assets/daemons-mac/", new File(root, "usr/libexec"));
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
        if (device == Device.PHONE) MicLink.prepare(c, root.getParentFile());
        copyCached(c, "assets/audio/iDroidAudio.driver/", new File(root, "Library/Audio/Plug-Ins/HAL/iDroidAudio.driver"));
        copyCached(c, "assets/daemons/", new File(root, "usr/libexec"));
        copyCached(c, "assets/display/", new File(root, "usr/lib"));
        if (device == Device.PHONE) refreshScreenCache(c, root);
        installSileoBootstrap(c, root);
        daemonJobs(c, root);
        shallowFramebuffer(root);
        effects(c, root);
        lockScreen(c, root);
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

    static final String LOCK_SCREEN = "lock-screen";

    static boolean lockScreenOn(Context c) {
        return c.getSharedPreferences("panel", Context.MODE_PRIVATE).getBoolean(LOCK_SCREEN, true);
    }

    private static void lockScreen(Context c, File root) {
        File f = new File(root, "private/var/Managed Preferences/mobile/com.apple.springboard.plist");
        if (lockScreenOn(c)) {
            if (f.exists() && !f.delete()) Log.w(TAG, "cannot let iOS lock");
            return;
        }
        String plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                + "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                + "<plist version=\"1.0\">\n<dict>\n"
                + "\t<key>SBDontLockEver</key>\n\t<true/>\n"
                + "</dict>\n</plist>\n";
        try {
            byte[] want = plist.getBytes(StandardCharsets.UTF_8);
            if (f.isFile() && Arrays.equals(readAll(f), want)) return;
            managed(f, want);
        } catch (IOException e) {
            Log.w(TAG, "cannot set iOS's lock screen", e);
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

    private static void installSileoBootstrap(Context c, File root) {
        File jb = new File(root, "private/var/jb");
        File stamp = new File(root, "System/Library/Caches/idroid/.sileo-stamp");
        try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
            ZipEntry entry = apk.getEntry("assets/sileo/jb.tar.gz");
            if (entry == null) return;
            String want = entry.getCrc() + ":" + entry.getSize() + "\n";
            if (new File(jb, "Applications/Sileo.app/Sileo").exists() && stamp.isFile()) {
                try {
                    String have = new String(readAll(stamp), StandardCharsets.UTF_8);
                    if (want.equals(have)) {
                        mergeTarDpkgStatus(c, jb);
                        ensureSileoRuntimeDirs(root, jb);
                        return;
                    }
                } catch (IOException ignored) {
                }
            }
            if (!jb.isDirectory() && !jb.mkdirs()) {
                Log.w(TAG, "cannot create " + jb);
                return;
            }
            chmod(jb, 0755);
            boolean hasUserDpkg = new File(jb, "Library/dpkg/status").isFile();
            try (InputStream raw = apk.getInputStream(entry);
                 GZIPInputStream gz = new GZIPInputStream(new BufferedInputStream(raw, 65536))) {
                extractTar(gz, jb, hasUserDpkg);
            }
            File parent = stamp.getParentFile();
            if (parent != null) parent.mkdirs();
            try (OutputStream out = new FileOutputStream(stamp)) {
                out.write(want.getBytes(StandardCharsets.UTF_8));
            }
            ensureSileoRuntimeDirs(root, jb);
            Log.i(TAG, "installed Sileo and Procursus rootless bootstrap into " + jb);
        } catch (IOException e) {
            Log.w(TAG, "cannot install Sileo bootstrap", e);
        }
    }

    private static boolean hasParentTraversal(String rel) {
        for (String seg : rel.split("/")) {
            if ("..".equals(seg)) return true;
        }
        return false;
    }

    private static void mkdirs0755(File dir, File stopAt) {
        if (dir == null) return;
        dir.mkdirs();
        for (File d = dir; d != null; d = d.getParentFile()) {
            chmod(d, 0755);
            if (d.equals(stopAt)) break;
        }
    }

    private static void extractTar(InputStream in, File destRoot, boolean preserveUserState) throws IOException {
        String rootCanon = destRoot.getCanonicalPath();
        byte[] hdr = new byte[512];
        byte[] buf = new byte[65536];
        String nextPath = null;
        String nextLink = null;
        while (readFully(in, hdr)) {
            if (allZero(hdr)) break;
            String name = tarString(hdr, 0, 100);
            String prefix = tarString(hdr, 345, 155);
            if (!prefix.isEmpty()) name = prefix + "/" + name;
            long mode = tarOctal(hdr, 100, 8);
            long size = tarOctal(hdr, 124, 12);
            byte type = hdr[156];
            String link = tarString(hdr, 157, 100);

            if (type == 'L' || type == 'K') {
                String val = readTarText(in, size);
                if (type == 'L') nextPath = val; else nextLink = val;
                continue;
            }
            if (type == 'x' || type == 'g') {
                String pax = readTarText(in, size);
                if (type == 'x') {
                    String[] parsed = parsePax(pax);
                    if (parsed[0] != null) nextPath = parsed[0];
                    if (parsed[1] != null) nextLink = parsed[1];
                }
                continue;
            }

            if (nextPath != null) { name = nextPath; nextPath = null; }
            if (nextLink != null) { link = nextLink; nextLink = null; }
            while (name.startsWith("./")) name = name.substring(2);
            while (name.startsWith("/")) name = name.substring(1);
            if (name.isEmpty() || name.equals(".")) {
                skipTarPayload(in, size);
                continue;
            }

            File dst = new File(destRoot, name);
            if (hasParentTraversal(name) || !dst.getPath().startsWith(destRoot.getPath() + File.separator)) {
                skipTarPayload(in, size);
                continue;
            }
            boolean isAptOrSileoUserFile = name.equals("etc/apt/sources.list")
                    || name.startsWith("etc/apt/sources.list.d/")
                    || name.startsWith("etc/apt/sileo.list.d/")
                    || name.startsWith("etc/apt/trusted.gpg.d/")
                    || name.startsWith("var/lib/apt/sileolists/")
                    || name.startsWith("var/lib/apt/lists/");
            boolean isDpkgStatus = name.equals("Library/dpkg/status") || name.equals("var/lib/dpkg/status");
            if (preserveUserState && isDpkgStatus && dst.exists() && !dst.isDirectory()) {
                mergeDpkgStatus(dst, readTarText(in, size));
                continue;
            }
            if (isAptOrSileoUserFile && dst.exists() && !dst.isDirectory()) {
                skipTarPayload(in, size);
                continue;
            }

            if (type == '5') {
                mkdirs0755(dst, destRoot);
                chmod(dst, (int) mode);
                skipTarPayload(in, size);
            } else if (type == '2') {
                mkdirs0755(dst.getParentFile(), destRoot);
                deleteIfExists(dst);
                try {
                    Os.symlink(link, dst.getPath());
                } catch (ErrnoException e) {
                    Log.w(TAG, "tar symlink " + name + " -> " + link + ": " + e.getMessage());
                }
                skipTarPayload(in, size);
            } else if (type == '1') {
                String relLink = link;
                while (relLink.startsWith("./")) relLink = relLink.substring(2);
                while (relLink.startsWith("/")) relLink = relLink.substring(1);
                File target = new File(destRoot, relLink);
                mkdirs0755(dst.getParentFile(), destRoot);
                deleteIfExists(dst);
                try {
                    if (!hasParentTraversal(relLink)
                            && target.getCanonicalPath().startsWith(rootCanon + File.separator)) {
                        try {
                            Os.link(target.getPath(), dst.getPath());
                        } catch (ErrnoException e) {
                            if (target.isFile()) {
                                copyFile(target, dst, buf);
                                chmod(dst, (int) mode);
                            } else {
                                Log.w(TAG, "tar hardlink " + name + " -> " + link + ": " + e.getMessage());
                            }
                        }
                    }
                } catch (IOException e) {
                    Log.w(TAG, "tar hardlink " + name + " -> " + link + ": " + e.getMessage());
                }
                skipTarPayload(in, size);
            } else if (type == '0' || type == 0) {
                mkdirs0755(dst.getParentFile(), destRoot);
                deleteIfExists(dst);
                File tmp = new File(dst.getPath() + ".new");
                try (OutputStream out = new FileOutputStream(tmp)) {
                    long rem = size;
                    while (rem > 0) {
                        int want = (int) Math.min(buf.length, rem);
                        int n = in.read(buf, 0, want);
                        if (n < 0) throw new EOFException("truncated tar entry " + name);
                        out.write(buf, 0, n);
                        rem -= n;
                    }
                }
                chmod(tmp, (int) mode);
                if (!tmp.renameTo(dst)) {
                    tmp.delete();
                    throw new IOException("cannot place " + dst);
                }
                long pad = (512 - (size % 512)) % 512;
                skipExact(in, pad);
            } else {
                skipTarPayload(in, size);
            }
        }
    }

    private static void copyFile(File src, File dst, byte[] buf) throws IOException {
        File tmp = new File(dst.getPath() + ".new");
        try (InputStream in = new FileInputStream(src); OutputStream out = new FileOutputStream(tmp)) {
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        }
        if (!tmp.renameTo(dst)) {
            tmp.delete();
            throw new IOException("cannot copy hardlink target to " + dst);
        }
    }

    private static void deleteIfExists(File f) {
        try {
            Files.deleteIfExists(f.toPath());
        } catch (IOException ignored) {
        }
    }

    static void chmod(File f, int mode) {
        if (mode <= 0) return;
        try {
            Os.chmod(f.getPath(), mode & 07777);
        } catch (ErrnoException e) {
            try {
                Os.chmod(f.getPath(), mode & 0777);
            } catch (ErrnoException ignored) {
            }
        }
    }

    private static boolean readFully(InputStream in, byte[] dst) throws IOException {
        int off = 0;
        while (off < dst.length) {
            int n = in.read(dst, off, dst.length - off);
            if (n < 0) return off > 0;
            off += n;
        }
        return true;
    }

    private static boolean allZero(byte[] b) {
        for (byte x : b) if (x != 0) return false;
        return true;
    }

    private static String tarString(byte[] b, int off, int len) {
        int end = off;
        while (end < off + len && b[end] != 0) end++;
        return new String(b, off, end - off, StandardCharsets.UTF_8);
    }

    private static long tarOctal(byte[] b, int off, int len) {
        if ((b[off] & 0x80) != 0) {
            long v = b[off] & 0x7f;
            for (int i = 1; i < len; i++) v = (v << 8) | (b[off + i] & 0xff);
            return v;
        }
        long v = 0;
        int end = off + len;
        while (off < end && (b[off] == ' ' || b[off] == 0)) off++;
        while (off < end && b[off] >= '0' && b[off] <= '7') {
            v = (v << 3) + (b[off] - '0');
            off++;
        }
        return v;
    }

    private static String readTarText(InputStream in, long size) throws IOException {
        byte[] data = new byte[(int) Math.min(size, 65536)];
        if (data.length > 0 && !readFully(in, data)) throw new EOFException("truncated tar metadata");
        if (size > data.length) skipExact(in, size - data.length);
        long pad = (512 - (size % 512)) % 512;
        skipExact(in, pad);
        int end = data.length;
        while (end > 0 && (data[end - 1] == 0 || data[end - 1] == '\n')) end--;
        return new String(data, 0, end, StandardCharsets.UTF_8);
    }

    private static String[] parsePax(String pax) {
        String path = null, link = null;
        int i = 0, n = pax.length();
        while (i < n) {
            int sp = pax.indexOf(' ', i);
            if (sp < 0) break;
            int len;
            try {
                len = Integer.parseInt(pax.substring(i, sp));
            } catch (NumberFormatException e) {
                break;
            }
            if (len <= 0 || i + len > n) break;
            String rec = pax.substring(sp + 1, i + len);
            if (rec.endsWith("\n")) rec = rec.substring(0, rec.length() - 1);
            int eq = rec.indexOf('=');
            if (eq > 0) {
                String k = rec.substring(0, eq), v = rec.substring(eq + 1);
                if ("path".equals(k)) path = v;
                else if ("linkpath".equals(k)) link = v;
            }
            i += len;
        }
        return new String[] {path, link};
    }

    private static void skipTarPayload(InputStream in, long size) throws IOException {
        if (size <= 0) return;
        long total = size + ((512 - (size % 512)) % 512);
        skipExact(in, total);
    }

    private static void skipExact(InputStream in, long n) throws IOException {
        byte[] tmp = new byte[4096];
        while (n > 0) {
            long s = in.skip(n);
            if (s > 0) {
                n -= s;
            } else {
                int r = in.read(tmp, 0, (int) Math.min(tmp.length, n));
                if (r < 0) throw new EOFException("unexpected EOF while skipping tar data");
                n -= r;
            }
        }
    }

    private static void ensureSileoRuntimeDirs(File root, File jb) {
        String[] rootOwnedDirs = {
            "var/lib/apt",
            "var/lib/apt/lists",
            "var/lib/apt/lists/partial",
            "var/cache/apt",
            "var/cache/apt/archives",
            "var/cache/apt/archives/partial",
            "var/log/apt",
            "etc/apt/sources.list.d",
            "Library/dpkg",
            "Library/dpkg/info",
            "Library/dpkg/updates",
            "Library/dpkg/triggers",
            "Library/MobileSubstrate/DynamicLibraries",
            "Library/PreferenceBundles",
        };
        for (String rel : rootOwnedDirs) {
            File dir = new File(jb, rel);
            dir.mkdirs();
            chmod(dir, 0777);
        }
        String[] mobileCacheDirs = {
            "var/lib/apt/sileolists",
            "var/lib/apt/sileolists/partial",
            "tmp",
        };
        for (String rel : mobileCacheDirs) {
            File dir = new File(jb, rel);
            dir.mkdirs();
            chmod(dir, 0777);
        }
        File marker = new File(jb, ".installed_dopamine");
        if (!marker.exists()) {
            try {
                marker.createNewFile();
                chmod(marker, 0644);
            } catch (IOException ignored) {
            }
        }
        File dpkgStatus = new File(jb, "Library/dpkg/status");
        ensureSileoVirtualPackages(dpkgStatus);
        if (dpkgStatus.isFile()) chmod(dpkgStatus, 0666);
        File dpkgStatusOld = new File(jb, "Library/dpkg/status-old");
        if (dpkgStatusOld.exists()) chmod(dpkgStatusOld, 0666);
        byte[] respringHelper = (
            "#!/var/jb/bin/sh\n"
            + "export PATH=\"/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:$PATH\"\n"
            + "kill_proc() {\n"
            + "  name=\"$1\"\n"
            + "  hit=0\n"
            + "  if command -v killall >/dev/null 2>&1; then\n"
            + "    killall \"$name\" 2>/dev/null && hit=1 || true\n"
            + "  fi\n"
            + "  if [ \"$hit\" = \"0\" ] && command -v pkill >/dev/null 2>&1; then\n"
            + "    pkill -x \"$name\" 2>/dev/null && hit=1 || true\n"
            + "  fi\n"
            + "  if [ \"$hit\" = \"0\" ]; then\n"
            + "    for pid in $(ps -ax -o pid=,comm= 2>/dev/null | awk -v n=\"$name\" '$2 == n || $2 ~ (\"/\" n \"$\") { print $1 }'); do\n"
            + "      kill \"$pid\" 2>/dev/null && hit=1 || true\n"
            + "    done\n"
            + "  fi\n"
            + "  if [ \"$hit\" = \"1\" ]; then\n"
            + "    sleep 2\n"
            + "    killall -9 \"$name\" 2>/dev/null || true\n"
            + "    pkill -9 -x \"$name\" 2>/dev/null || true\n"
            + "    for pid in $(ps -ax -o pid=,comm= 2>/dev/null | awk -v n=\"$name\" '$2 == n || $2 ~ (\"/\" n \"$\") { print $1 }'); do\n"
            + "      kill -9 \"$pid\" 2>/dev/null || true\n"
            + "    done\n"
            + "  fi\n"
            + "}\n"
            + "kill_proc SpringBoard\n"
            + "exit 0\n"
        ).getBytes(StandardCharsets.UTF_8);
        byte[] userspaceRebootHelper = (
            "#!/var/jb/bin/sh\n"
            + "export PATH=\"/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:$PATH\"\n"
            + "kill_proc() {\n"
            + "  name=\"$1\"\n"
            + "  hit=0\n"
            + "  if command -v killall >/dev/null 2>&1; then\n"
            + "    killall \"$name\" 2>/dev/null && hit=1 || true\n"
            + "  fi\n"
            + "  if [ \"$hit\" = \"0\" ] && command -v pkill >/dev/null 2>&1; then\n"
            + "    pkill -x \"$name\" 2>/dev/null && hit=1 || true\n"
            + "  fi\n"
            + "  if [ \"$hit\" = \"0\" ]; then\n"
            + "    for pid in $(ps -ax -o pid=,comm= 2>/dev/null | awk -v n=\"$name\" '$2 == n || $2 ~ (\"/\" n \"$\") { print $1 }'); do\n"
            + "      kill \"$pid\" 2>/dev/null && hit=1 || true\n"
            + "    done\n"
            + "  fi\n"
            + "  if [ \"$hit\" = \"1\" ]; then\n"
            + "    sleep 2\n"
            + "    killall -9 \"$name\" 2>/dev/null || true\n"
            + "    pkill -9 -x \"$name\" 2>/dev/null || true\n"
            + "    for pid in $(ps -ax -o pid=,comm= 2>/dev/null | awk -v n=\"$name\" '$2 == n || $2 ~ (\"/\" n \"$\") { print $1 }'); do\n"
            + "      kill -9 \"$pid\" 2>/dev/null || true\n"
            + "    done\n"
            + "  fi\n"
            + "}\n"
            + "kill_proc Preferences\n"
            + "kill_proc SpringBoard\n"
            + "kill_proc Sileo\n"
            + "exit 0\n"
        ).getBytes(StandardCharsets.UTF_8);
        byte[] launchctlShim = (
            "#!/var/jb/bin/sh\n"
            + "export PATH=\"/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/var/jb/sbin:$PATH\"\n"
            + "case \"${1:-}\" in\n"
            + "  reboot)\n"
            + "    exec /var/jb/usr/bin/ldrestart\n"
            + "    ;;\n"
            + "  kickstart|stop)\n"
            + "    if printf '%s' \"$*\" | grep -qi \"SpringBoard\"; then\n"
            + "      exec /var/jb/usr/bin/sbreload\n"
            + "    fi\n"
            + "    exit 0\n"
            + "    ;;\n"
            + "  *)\n"
            + "    exit 0\n"
            + "    ;;\n"
            + "esac\n"
        ).getBytes(StandardCharsets.UTF_8);
        byte[] uicacheHelper = (
            "#!/var/jb/bin/sh\n"
            + "if [ -p /private/var/mobile/Media/iDroidInbox/.wake ]; then\n"
            + "  printf '1' > /private/var/mobile/Media/iDroidInbox/.wake 2>/dev/null || true\n"
            + "fi\n"
            + "exit 0\n"
        ).getBytes(StandardCharsets.UTF_8);
        writeWrapper(new File(jb, "usr/bin/sbreload"), respringHelper);
        writeWrapper(new File(jb, "usr/bin/ldrestart"), userspaceRebootHelper);
        writeWrapper(new File(jb, "sbin/reboot"), userspaceRebootHelper);
        writeWrapper(new File(jb, "usr/bin/launchctl"), launchctlShim);
        writeWrapper(new File(jb, "usr/bin/uicache"), uicacheHelper);

        File pkgClient = new File(root, "usr/libexec/idroid-pkgclient");
        if (pkgClient.isFile()) {
            try {
                byte[] clientBytes = readAll(pkgClient);
                File jbSileo = new File(jb, "Applications/Sileo.app");
                if (jbSileo.isDirectory()) {
                    writeWrapper(new File(jbSileo, "giveMeRoot"), clientBytes);
                }
                File appsDir = new File(root, "private/var/containers/Bundle/Application");
                File[] containers = appsDir.listFiles();
                if (containers != null) {
                    for (File cDir : containers) {
                        File sileoApp = new File(cDir, "Sileo.app");
                        File plist = new File(sileoApp, "Info.plist");
                        if (!plist.isFile()) continue;
                        String plistText = new String(readAll(plist), StandardCharsets.ISO_8859_1);
                        if (plistText.contains("org.coolstar.SileoStore")) {
                            writeWrapper(new File(sileoApp, "giveMeRoot"), clientBytes);
                        }
                    }
                }
            } catch (IOException e) {
                Log.w(TAG, "cannot stage idroid-pkgclient into Sileo.app", e);
            }
        }
        if (new File(jb, "bin/sh").exists()) {
            File rootBin = new File(root, "bin");
            rootBin.mkdirs();
            chmod(rootBin, 0755);
            File binSh = new File(rootBin, "sh");
            if (!Files.exists(binSh.toPath(), LinkOption.NOFOLLOW_LINKS)) {
                try {
                    Os.symlink("/var/jb/bin/sh", binSh.getPath());
                } catch (ErrnoException e) {
                    Log.w(TAG, "cannot link /bin/sh", e);
                }
            }
        }
    }

    private static void mergeDpkgStatus(File statusFile, String tarText) {
        try {
            if (!statusFile.isFile() || tarText == null || tarText.isEmpty()) return;
            String txt = new String(readAll(statusFile), StandardCharsets.UTF_8);
            java.util.Set<String> have = new java.util.HashSet<>();
            for (String stanza : txt.split("\n\n")) {
                for (String line : stanza.split("\n")) {
                    if (line.startsWith("Package: ")) {
                        have.add(line.substring(9).trim());
                        break;
                    }
                }
            }
            StringBuilder add = new StringBuilder();
            for (String stanza : tarText.split("\n\n")) {
                String pkg = null;
                for (String line : stanza.split("\n")) {
                    if (line.startsWith("Package: ")) {
                        pkg = line.substring(9).trim();
                        break;
                    }
                }
                if (pkg != null && !have.contains(pkg)) {
                    String trimmed = stanza.trim();
                    if (!trimmed.isEmpty()) {
                        if (add.length() == 0)
                            add.append(txt.endsWith("\n\n") ? "" : txt.endsWith("\n") ? "\n" : "\n\n");
                        else
                            add.append("\n");
                        add.append(trimmed).append("\n");
                    }
                }
            }
            if (add.length() > 0) {
                try (OutputStream out = new FileOutputStream(statusFile, true)) {
                    out.write(add.toString().getBytes(StandardCharsets.UTF_8));
                }
                chmod(statusFile, 0666);
                Log.i(TAG, "registered missing bootstrap packages in " + statusFile.getName());
            }
        } catch (IOException ignored) {
        }
    }

    private static void mergeTarDpkgStatus(Context c, File jb) {
        File statusFile = new File(jb, "Library/dpkg/status");
        if (!statusFile.isFile()) return;
        try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
            ZipEntry entry = apk.getEntry("assets/sileo/jb.tar.gz");
            if (entry == null) return;
            try (InputStream raw = apk.getInputStream(entry);
                 GZIPInputStream gz = new GZIPInputStream(new BufferedInputStream(raw, 65536))) {
                byte[] hdr = new byte[512];
                while (readFully(gz, hdr)) {
                    if (allZero(hdr)) break;
                    String name = tarString(hdr, 0, 100);
                    String prefix = tarString(hdr, 345, 155);
                    if (!prefix.isEmpty()) name = prefix + "/" + name;
                    long size = tarOctal(hdr, 124, 12);
                    byte type = hdr[156];
                    while (name.startsWith("./")) name = name.substring(2);
                    while (name.startsWith("/")) name = name.substring(1);
                    if (type == '0' || type == 0) {
                        if (name.equals("Library/dpkg/status") || name.equals("var/lib/dpkg/status")) {
                            mergeDpkgStatus(statusFile, readTarText(gz, size));
                            return;
                        }
                    }
                    skipTarPayload(gz, size);
                }
            }
        } catch (IOException ignored) {
        }
    }

    private static void ensureSileoVirtualPackages(File statusFile) {
        if (!statusFile.isFile()) return;
        try {
            String txt = new String(readAll(statusFile), StandardCharsets.UTF_8);
            String[][] pkgs = {
                {"firmware", "27.2.1", "Virtual iOS firmware version package"},
                {"cy+os.ios", "27.2.1", "Virtual iOS operating system package"},
                {"cy+cpu.arm64", "0", "Virtual arm64 CPU architecture package"},
                {"org.swift.libswift", "5.0", "Virtual Swift runtime package"},
                {"libkrw0-plugin", "1.0", "Virtual libkrw plugin placeholder"},
            };
            StringBuilder add = new StringBuilder();
            for (String[] pkg : pkgs) {
                if (!txt.contains("Package: " + pkg[0] + "\n")) {
                    add.append("\nPackage: ").append(pkg[0])
                       .append("\nStatus: install ok installed\nPriority: required\nSection: System\nMaintainer: iDroid\nArchitecture: iphoneos-arm64\nVersion: ")
                       .append(pkg[1])
                       .append("\nDescription: ").append(pkg[2]).append("\n");
                }
            }
            String updated = txt.replace(
                "Package: launchctl\nStatus: install ok installed\n",
                "Package: launchctl\nStatus: hold ok installed\n");
            updated = updated.replaceAll(
                "(?m)(^Package: launchctl\\n(?:[^\\n]+\\n)*?^Version: )(?!99:1\\.2\\.0-idroid$)[^\\n]+",
                "$199:1.2.0-idroid");
            boolean heldChanged = !updated.equals(txt);
            if (heldChanged) {
                try (OutputStream out = new FileOutputStream(statusFile)) {
                    out.write((updated + add).getBytes(StandardCharsets.UTF_8));
                }
            } else if (add.length() > 0) {
                try (OutputStream out = new FileOutputStream(statusFile, true)) {
                    out.write(add.toString().getBytes(StandardCharsets.UTF_8));
                }
            }
            File infoDir = new File(statusFile.getParent(), "info");
            for (String[] pkg : pkgs) {
                File list = new File(infoDir, pkg[0] + ".list");
                if (!list.exists()) {
                    try (OutputStream out = new FileOutputStream(list)) {
                    }
                }
            }
        } catch (IOException ignored) {
        }
    }

    private static void writeWrapper(File file, byte[] wrapper) {
        if (file.getParentFile() == null || !file.getParentFile().isDirectory()) return;
        try {
            if (file.isFile() && file.length() == wrapper.length) {
                byte[] existing = readAll(file);
                if (Arrays.equals(existing, wrapper)) return;
            }
            try (OutputStream out = new FileOutputStream(file)) {
                out.write(wrapper);
            }
            chmod(file, 0755);
        } catch (IOException ignored) {
        }
    }

    private static void refreshScreenCache(Context c, File root) {
        File dir = new File(root, "private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld");
        File stamp = new File(dir, "idroid-screen-v6");
        File fwprep = new File(c.getApplicationInfo().nativeLibraryDir, "libfwprep.so");
        if (stamp.isFile() || !fwprep.isFile() || !new File(dir, "dyld_shared_cache_arm64e").isFile()) return;
        boolean interrupted = false;
        try {
            Process p = new ProcessBuilder(fwprep.getPath(), "cache", "-patch-only", dir.getPath())
                    .redirectErrorStream(true)
                    .redirectOutput(new File(root.getParentFile(), "fwprep-screen.log"))
                    .start();
            while (p.isAlive()) {
                try {
                    p.waitFor();
                } catch (InterruptedException e) {
                    interrupted = true;
                }
            }
            if (p.exitValue() == 0) stamp.createNewFile();
            else Log.w(TAG, "Screen cache update failed (files/fwprep-screen.log)");
        } catch (IOException e) {
            Log.w(TAG, "Cannot update screen cache", e);
        } finally {
            if (interrupted) Thread.currentThread().interrupt();
        }
    }

    private static void camera(Context c, File root) {
        File staging = new File(c.getFilesDir(), "camera-provider");
        if (copyCached(c, "assets/camera/", staging) == 0) return;
        try {
            org.json.JSONObject lenses = CameraLink.capabilities(c);
            c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit()
                    .putBoolean(CameraLink.HAS_WIDE, lenses.has(CameraLink.ULTRA_WIDE)).apply();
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
        return copy(c, prefix, to, false);
    }


    private static int copyCached(Context c, String prefix, File to) {
        return copy(c, prefix, to, true);
    }

    private static int copy(Context c, String prefix, File to, boolean useStamp) {
        try {
            File stamp = useStamp
                    ? BundleAssets.stampFile(new File(c.getFilesDir(), "bundle-stamps"), prefix, to)
                    : null;
            return BundleAssets.install(
                    new File(c.getApplicationInfo().sourceDir), prefix, to, true, GuestFiles::chmod, stamp);
        } catch (IOException e) {
            Log.w(TAG, "cannot install " + prefix, e);
            return 0;
        }
    }

    static void readableByAll(File top, File f) {
        f.setReadable(true, false);
        for (File d = f.getParentFile(); d != null; d = d.getParentFile()) {
            d.setReadable(true, false);
            d.setExecutable(true, false);
            if (d.equals(top)) break;
        }
    }

    static boolean differs(Context c, String prefix, File installed) throws IOException {
        try (ZipFile apk = new ZipFile(c.getApplicationInfo().sourceDir)) {
            for (Enumeration<? extends ZipEntry> all = apk.entries(); all.hasMoreElements(); ) {
                ZipEntry e = all.nextElement();
                if (e.isDirectory() || !e.getName().startsWith(prefix)) continue;
                File file = new File(installed, e.getName().substring(prefix.length()));
                if (!file.isFile() || file.length() != e.getSize()) return true;
                try (InputStream in = apk.getInputStream(e)) {
                    if (!Arrays.equals(readAll(in), readAll(file))) return true;
                }
            }
        }
        return false;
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
