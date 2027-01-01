// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.FileTime;
import java.nio.file.attribute.PosixFilePermissions;

final class BootstrapAccounts {
    static final String DEFAULT_PASSWORD = "alpine";
    private static final String SYSTEM_DEFAULT = "/smx7MYTQIi2M";
    private static final String[] DATABASES = {"pwd.db", "spwd.db"};
    private static final int FIELDS = 10;

    interface Attributes {
        void copy(File from, File to) throws IOException;
    }

    private BootstrapAccounts() { }

    static File file(File root) {
        DaemonClient.BootstrapInfo info = DaemonClient.readLocalBootstrap(root);
        if (info == null) return null;
        try {
            File file = new File(hostPath(root, info.jbroot), "etc/master.passwd");
            if (!Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS)) return null;
            return RealPath.canonical(file).startsWith(RealPath.canonical(root) + File.separator) ? file : null;
        } catch (IOException e) {
            return null;
        }
    }

    private static File hostPath(File root, String jbroot) throws IOException {
        File jb = new File(root, jbroot.startsWith("/var/") ? "private" + jbroot : jbroot);
        if (!Files.isSymbolicLink(jb.toPath())) return jb;
        Path target = Files.readSymbolicLink(jb.toPath());
        return target.isAbsolute() ? new File(root, target.toString()) : new File(jb.getParentFile(), target.toString());
    }

    static boolean usesDefaultPassword(File root) {
        File file = file(root);
        if (file == null) return false;
        try {
            for (String line : read(file).split("\n", -1)) {
                String[] entry = entry(line);
                if (entry != null && isDefault(entry[1])) return true;
            }
        } catch (IOException e) {
            return false;
        }
        return false;
    }

    static boolean pending(File root) {
        File file = file(root);
        if (file == null) return false;
        try {
            FileTime written = Files.getLastModifiedTime(file.toPath());
            for (String name : DATABASES) {
                Path database = file.toPath().resolveSibling(name);
                if (Files.getLastModifiedTime(database, LinkOption.NOFOLLOW_LINKS).compareTo(written) < 0) return true;
            }
            return false;
        } catch (IOException e) {
            return true;
        }
    }

    static void setPassword(File root, String password, Attributes attributes) throws IOException {
        File file = file(root);
        if (file == null) throw new IOException("the bootstrap has no master.passwd");
        String[] lines = read(file).split("\n", -1);
        boolean changed = false;
        for (int i = 0; i < lines.length; i++) {
            String[] entry = entry(lines[i]);
            if (entry == null || isLocked(entry[1])) continue;
            entry[1] = Sha512Crypt.hash(password);
            lines[i] = String.join(":", entry);
            changed = true;
        }
        if (!changed) throw new IOException("neither root nor mobile can sign in with a password");
        replace(file, String.join("\n", lines), attributes);
    }

    private static boolean isDefault(String hash) {
        return SYSTEM_DEFAULT.equals(hash) || Sha512Crypt.verify(DEFAULT_PASSWORD, hash);
    }

    private static boolean isLocked(String hash) {
        return hash.startsWith("*") || hash.startsWith("!");
    }

    private static String[] entry(String line) {
        if (!line.startsWith("root:") && !line.startsWith("mobile:")) return null;
        String[] fields = line.split(":", -1);
        return fields.length == FIELDS ? fields : null;
    }

    private static String read(File file) throws IOException {
        return new String(Files.readAllBytes(file.toPath()), StandardCharsets.ISO_8859_1);
    }

    private static void replace(File file, String text, Attributes attributes) throws IOException {
        Path target = file.toPath();
        Path next = new File(file.getPath() + ".idroid-new").toPath();
        Files.deleteIfExists(next);
        try {
            Files.createFile(next, PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rw-------")));
            Files.write(next, text.getBytes(StandardCharsets.ISO_8859_1), StandardOpenOption.WRITE);
            attributes.copy(file, next.toFile());
            long newest = Math.max(System.currentTimeMillis(), file.lastModified() + 1000);
            for (String database : DATABASES) {
                newest = Math.max(newest, new File(file.getParentFile(), database).lastModified() + 1000);
            }
            Files.setLastModifiedTime(next, FileTime.fromMillis(newest));
            try (FileChannel written = FileChannel.open(next, StandardOpenOption.WRITE)) {
                written.force(true);
            }
            try {
                Files.move(next, target, StandardCopyOption.ATOMIC_MOVE);
            } catch (AtomicMoveNotSupportedException e) {
                Files.move(next, target, StandardCopyOption.REPLACE_EXISTING);
            }
        } finally {
            Files.deleteIfExists(next);
        }
    }
}
