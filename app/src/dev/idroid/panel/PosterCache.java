// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.DataInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.util.Arrays;

final class PosterCache {
    private PosterCache() {}

    private static final String[] GENERATED = {"descriptors", "staticdescriptors", "configurations"};
    private static final byte[] TEXTURE = {'A', 'A', 'P', 'L', '\r', '\n', 0x1a, '\n'};
    private static final int BLOCKS = 16384;
    private static final long CLEAR = 0xfcfdffffffffffffL;

    private interface Check {
        boolean of(File image) throws IOException;
    }

    static void refresh(File root) throws IOException {
        for (String provider : new String[]{"com.apple.MercuryPoster", "com.apple.WallpaperKit.CollectionsPoster"})
            setAside(new File(extensions(root), provider), "SnapshotCache.before-png", true, PosterCache::isTexture);
    }

    static void refreshEmpty(File root) throws IOException {
        for (File provider : children(extensions(root)))
            setAside(provider, "SnapshotCache.empty", false, PosterCache::isEmpty);
    }

    private static File extensions(File root) throws IOException {
        return new File(RealPath.canonical(root), "private/var/mobile/Library/Application Support/"
                + "PRBPosterExtensionDataStore/61/Extensions");
    }

    private static void setAside(File provider, String as, boolean again, Check check) throws IOException {
        for (String kind : GENERATED) {
            for (File item : children(new File(provider, kind))) {
                for (File version : children(new File(item, "versions"))) {
                    File scratch = new File(version, "scratch");
                    File cache = new File(scratch, "SnapshotCache.cachedb");
                    if (!Files.isDirectory(scratch.toPath(), LinkOption.NOFOLLOW_LINKS)
                            || !Files.isDirectory(cache.toPath(), LinkOption.NOFOLLOW_LINKS)) continue;
                    Path saved = new File(scratch, as).toPath();
                    if (!again && Files.exists(saved, LinkOption.NOFOLLOW_LINKS) || !has(cache, check)) continue;
                    for (int n = 2; Files.exists(saved, LinkOption.NOFOLLOW_LINKS); n++)
                        saved = new File(scratch, as + "-" + n).toPath();
                    Files.move(cache.toPath(), saved);
                }
            }
        }
    }

    private static File[] children(File dir) throws IOException {
        Path p = dir.toPath();
        if (!Files.isDirectory(p, LinkOption.NOFOLLOW_LINKS)) return new File[0];
        if (!p.toAbsolutePath().normalize().toString().equals(RealPath.canonical(dir))) return new File[0];
        File[] files = dir.listFiles();
        return files != null ? files : new File[0];
    }

    private static boolean has(File cache, Check check) throws IOException {
        for (File bundle : children(new File(cache, "PosterSnapshotCache.bundle/SnapshotBundles"))) {
            File image = new File(bundle, "Snapshot.pks/Resources/Composite.atx");
            Path p = image.toPath();
            if (!Files.isRegularFile(p, LinkOption.NOFOLLOW_LINKS)
                    || !p.toAbsolutePath().normalize().toString().equals(RealPath.canonical(image))) continue;
            if (check.of(image)) return true;
        }
        return false;
    }

    private static boolean isTexture(File image) throws IOException {
        try (InputStream in = Files.newInputStream(image.toPath())) {
            return in.read() == 'A' && in.read() == 'A' && in.read() == 'P' && in.read() == 'L';
        }
    }

    private static boolean isEmpty(File image) throws IOException {
        try (FileInputStream file = new FileInputStream(image)) {
            long blocks = (image.length() - BLOCKS) / 16;
            if (blocks <= 0) return false;
            DataInputStream in = new DataInputStream(file);
            byte[] head = new byte[TEXTURE.length];
            in.readFully(head);
            if (!Arrays.equals(head, TEXTURE)) {
                if (file.getChannel().size() < BLOCKS) throw new EOFException();
                return false;
            }
            file.getChannel().position(BLOCKS);
            long first = in.readLong(), colour = in.readLong();
            if (first != CLEAR || colour != 0) return false;
            if (--blocks == 0) return true;

            byte[] chunk = new byte[8192];
            ByteBuffer data = ByteBuffer.wrap(chunk);
            while (blocks > 0) {
                int count = (int) Math.min(blocks, chunk.length / 16);
                int n = in.read(chunk, 0, count * 16);
                if (n < 0) throw new EOFException();
                for (int i = 0; i < n; i += 16) {
                    if (i + 16 > n) in.readFully(chunk, n, i + 16 - n);
                    long tag = data.getLong(i);
                    if (tag != CLEAR && tag != 0) return false;
                    if (data.getLong(i + 8) != 0) return false;
                    blocks--;
                }
            }
            return true;
        }
    }
}
