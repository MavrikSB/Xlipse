// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Random;

public final class IpaPathContainmentTest {
    private static int checks;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) throw new AssertionError(what);
    }

    private static String repeat(String s, int n) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < n; i++) b.append(s);
        return b.toString();
    }

    private static final int IGNORED = 0, REFUSED = 1, TAKEN = 2;

    private static int kind(Path staging, Path root, String entry) {
        File file;
        try {
            file = InstallJobs.payloadFile(staging.toFile(), entry);
        } catch (IOException refused) {
            return REFUSED;
        } catch (RuntimeException | Error e) {
            throw new AssertionError("not an IOException: " + e + " for " + entry, e);
        }
        if (file == null) return IGNORED;
        File resolved;
        try {
            resolved = file.getCanonicalFile();
        } catch (IOException e) {
            throw new AssertionError("cannot resolve " + file + " for " + entry, e);
        }
        String path = resolved.getPath(), under = root.toFile().getPath() + File.separator;
        check(path.startsWith(under), "outside Payload/: " + entry + " -> " + path);
        return TAKEN;
    }

    private static File name(Path staging, Path root, String entry) {
        try {
            return kind(staging, root, entry) == TAKEN
                    ? InstallJobs.payloadFile(staging.toFile(), entry) : null;
        } catch (IOException impossible) {
            throw new AssertionError(impossible);
        }
    }

    public static void main(String[] args) throws IOException {
        Path base = Files.createTempDirectory("ipa-path");
        try {
            run(base);
        } finally {
            InstallJobs.deletePart(base.toFile());
        }
    }

    private static void run(Path base) throws IOException {
        Path staging = base.resolve("staging");
        Files.createDirectories(staging.resolve("Payload"));
        Path root = staging.resolve("Payload").toRealPath();

        String[] walking = {
                "Payload/../../escape", "Payload/./../../escape", "Payload/x/../../../escape",
                "./././Payload/../../escape", "Payload//../escape", "Payload/a/../../escape",
                "Payload/..", "Payload/.", "Payload/x/..", "Payload/x/../..",
                "Payload/C:/escape", "Payload/\\\\server\\share", "Payload/..\\..\\escape",
                "Payload/" + repeat("../", 500) + "escape", "Payload/" + repeat("a", 5000),
                "Payload/\u0000", "Payload/x\u0000y", "Payload/\uFFFD/../escape", "Payload/\u202Eevil",
        };
        for (String entry : walking) name(staging, root, entry);

        Random r = new Random(1234);
        String[] pieces = {"Payload/", "..", ".", "/", "\\", "a", "\u0000", "./", "../", "x", "%2e", "\uFFFD"};
        int inside = 0;
        for (int i = 0; i < 30000; i++) {
            StringBuilder b = new StringBuilder();
            if (r.nextInt(4) != 0) b.append("Payload/");
            for (int k = 0, n = 1 + r.nextInt(12); k < n; k++) b.append(pieces[r.nextInt(pieces.length)]);
            if (name(staging, root, b.toString()) != null) inside++;
        }
        check(inside > 0, "no name at all was accepted: the check is not looking at anything");

        check(kind(staging, root, "other/x") == IGNORED, "a name outside Payload/ is not ignored");
        check(kind(staging, root, "Payload") == IGNORED, "Payload itself is not ignored");
        check(kind(staging, root, "Payload/") == IGNORED, "Payload/ is not ignored");
        check(kind(staging, root, "Payload/../../escape") == REFUSED, "a walk out is not refused");
        check(kind(staging, root, "Payload/x/../../escape") == REFUSED, "a walk out is not refused");
        check(kind(staging, root, "./Payload/x") == TAKEN, "./Payload/ is not taken as Payload/");
        check(kind(staging, root, "./Payload/../../escape") == REFUSED, "./Payload/ walks out unseen");
        check(name(staging, root, "Payload/X.app/Info.plist") != null, "a payload file was refused");

        check(name(staging, root, "Payload/X.app/a").equals(name(staging, root, "Payload/X.app/a")),
                "one name, two files");

        Path outside = base.resolve("outside");
        Files.createDirectories(outside);
        Path linked = base.resolve("linked");
        Files.createDirectories(linked);
        Files.createSymbolicLink(linked.resolve("Payload"), outside);
        for (String entry : new String[]{"Payload/x", "Payload/../x", "Payload/../../x"})
            check(name(linked, outside, entry) == null, "a symlinked Payload took " + entry);

        System.out.println("IpaPathContainmentTest: " + checks + " checks ok");
    }
}
