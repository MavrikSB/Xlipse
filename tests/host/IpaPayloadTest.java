// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

public final class IpaPayloadTest {
    static void check(boolean ok) { if (!ok) throw new AssertionError(); }

    static void write(File f, byte[] data) throws IOException {
        Files.createDirectories(f.getParentFile().toPath());
        Files.write(f.toPath(), data);
    }

    static void write(File f, String data) throws IOException {
        write(f, data.getBytes(StandardCharsets.UTF_8));
    }

    static File app(File staging, String name) throws IOException {
        File app = new File(staging, "Payload/" + name);
        check(app.mkdirs());
        return app;
    }

    static String xml(String bundle, String exe) {
        StringBuilder s = new StringBuilder("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                + "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                + "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                + "<plist version=\"1.0\">\n<dict>\n");
        if (bundle != null) s.append("\t<key>CFBundleIdentifier</key>\n\t<string>").append(bundle).append("</string>\n");
        if (exe != null) s.append("\t<key>CFBundleExecutable</key>\n\t<string>").append(exe).append("</string>\n");
        return s.append("\t<key>CFBundleShortVersionString</key>\n\t<string>1.0</string>\n"
                + "\t<key>UISupportedInterfaceOrientations</key>\n\t<array>\n\t\t<string>UIInterfaceOrientationPortrait</string>\n"
                + "\t</array>\n\t<key>LSRequiresIPhoneOS</key>\n\t<true/>\n</dict>\n</plist>\n").toString();
    }

    static byte[] binary(String bundle, String exe) {
        java.io.ByteArrayOutputStream objects = new java.io.ByteArrayOutputStream();
        java.util.List<Integer> offsets = new java.util.ArrayList<>();
        int keys = 1, values = 5;
        offsets.add(objects.size());
        objects.write(0xd4);
        for (int i = 0; i < 4; i++) objects.write(keys + i);
        for (int i = 0; i < 4; i++) objects.write(values + i);
        String[] key = {"CFBundleIdentifier", "CFBundleExecutable", "CFBundleVersion", "LSRequiresIPhoneOS"};
        for (String k : key) {
            offsets.add(objects.size());
            ascii(objects, k);
        }
        offsets.add(objects.size());
        ascii(objects, bundle);
        offsets.add(objects.size());
        ascii(objects, exe);
        offsets.add(objects.size());
        ascii(objects, "1.0");
        offsets.add(objects.size());
        objects.write(0x09);
        byte[] body = objects.toByteArray();
        int table = 8 + body.length;
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        out.write(new byte[]{'b', 'p', 'l', 'i', 's', 't', '0', '0'}, 0, 8);
        out.write(body, 0, body.length);
        for (int offset : offsets) out.write(offset + 8);
        for (int i = 0; i < 6; i++) out.write(0);
        out.write(1);
        out.write(1);
        out.write(new byte[]{0, 0, 0, 0, 0, 0, 0, (byte) offsets.size()}, 0, 8);
        out.write(new byte[]{0, 0, 0, 0, 0, 0, 0, 0}, 0, 8);
        out.write(new byte[]{0, 0, 0, 0, (byte) (table >> 24), (byte) (table >> 16), (byte) (table >> 8), (byte) table},
                0, 8);
        return out.toByteArray();
    }

    static void ascii(java.io.ByteArrayOutputStream out, String s) {
        byte[] data = s.getBytes(StandardCharsets.US_ASCII);
        if (data.length < 15) {
            out.write(0x50 | data.length);
        } else {
            out.write(0x5f);
            out.write(0x10);
            out.write(data.length);
        }
        out.write(data, 0, data.length);
    }

    public static void main(String[] args) throws Exception {
        File home = Files.createTempDirectory("ipa-payload-test").toFile();
        try {
            for (boolean binary : new boolean[]{false, true}) {
                File staging = new File(home, binary ? "binary" : "xml");
                File app = app(staging, "Reader.app");
                write(new File(app, "Info.plist"), binary
                        ? IpaPayloadTest.binary("com.example.reader", "Reader")
                        : xml("com.example.reader", "Reader").getBytes(StandardCharsets.UTF_8));
                write(new File(app, "Reader"), "Mach-O");
                check(IpaPayload.check(staging) == null);
            }

            File truncated = new File(home, "truncated");
            File app = app(truncated, "Reader.app");
            write(new File(app, "Reader"), "Mach-O");
            check(IpaPayload.BAD_INFO.equals(IpaPayload.check(truncated)));

            File cut = new File(home, "cut");
            app = app(cut, "Reader.app");
            write(new File(app, "Info.plist"), xml("com.example.reader", "Reader").substring(0, 220));
            write(new File(app, "Reader"), "Mach-O");
            check(IpaPayload.BAD_INFO.equals(IpaPayload.check(cut)));

            File empty = new File(home, "empty");
            app = app(empty, "Reader.app");
            write(new File(app, "Info.plist"), "");
            write(new File(app, "Reader"), "Mach-O");
            check(IpaPayload.BAD_INFO.equals(IpaPayload.check(empty)));
            File array = new File(home, "array");
            app = app(array, "Reader.app");
            write(new File(app, "Info.plist"), "<?xml version=\"1.0\"?>\n<plist version=\"1.0\"><array/></plist>\n");
            write(new File(app, "Reader"), "Mach-O");
            check(IpaPayload.BAD_INFO.equals(IpaPayload.check(array)));

            for (String[] names : new String[][]{{null, "Reader"}, {"com.example.reader", null},
                    {"com.example.reader", "../Reader"}, {"com.example.reader", "bin/Reader"}}) {
                File bad = new File(home, "names-" + (names[0] == null ? "bundle" : names[1]));
                File dir = app(bad, "Reader.app");
                write(new File(dir, "Info.plist"), xml(names[0], names[1]));
                write(new File(dir, "Reader"), "Mach-O");
                check(IpaPayload.NO_NAMES.equals(IpaPayload.check(bad)));
            }
            File missing = new File(home, "missing");
            app = app(missing, "Reader.app");
            write(new File(app, "Info.plist"), xml("com.example.reader", "Reader"));
            check(IpaPayload.NO_EXECUTABLE.equals(IpaPayload.check(missing)));
            File emptyExe = new File(home, "empty-exe");
            app = app(emptyExe, "Reader.app");
            write(new File(app, "Info.plist"), xml("com.example.reader", "Reader"));
            write(new File(app, "Reader"), "");
            check(IpaPayload.NO_EXECUTABLE.equals(IpaPayload.check(emptyExe)));

            File none = new File(home, "none");
            check(new File(none, "Payload").mkdirs());
            write(new File(none, "Payload/readme.txt"), "no app here");
            check(IpaPayload.ONE_APP.equals(IpaPayload.check(none)));
            File two = new File(home, "two");
            for (String name : new String[]{"One.app", "Two.app"}) {
                File dir = app(two, name);
                write(new File(dir, "Info.plist"), xml("com.example." + name, name.substring(0, name.length() - 4)));
                write(new File(dir, name.substring(0, name.length() - 4)), "Mach-O");
            }
            check(IpaPayload.ONE_APP.equals(IpaPayload.check(two)));
            check(IpaPayload.sidecar("Payload/._Reader.app"));
            check(IpaPayload.sidecar("Payload/Reader.app/._CodeSignature"));
            check(IpaPayload.sidecar("Payload/._Reader.app/"));
            check(!IpaPayload.sidecar("Payload/Reader.app"));
            check(!IpaPayload.sidecar("Payload/Reader.app/Reader"));
            check(!IpaPayload.sidecar("Payload/Reader.app/Reader.app"));
            File file = new File(home, "file-app");
            write(new File(file, "Payload/Reader.app"), "not a directory");
            check(IpaPayload.ONE_APP.equals(IpaPayload.check(file)));

            for (String body : new String[]{
                    "<key>CFBundleIdentifier</key><key>CFBundleExecutable</key><string>Reader</string>",
                    "<string>Reader</string><key>CFBundleIdentifier</key><string>com.example.reader</string>",
                    "<key>CFBundleIdentifier</key><string>com.example.reader</string><key>CFBundleExecutable</key>"}) {
                File malformed = new File(home, "malformed-" + Math.abs(body.hashCode()));
                File dir = app(malformed, "Reader.app");
                write(new File(dir, "Info.plist"), "<?xml version=\"1.0\"?>\n<plist version=\"1.0\"><dict>"
                        + body + "</dict></plist>\n");
                write(new File(dir, "Reader"), "Mach-O");
                check(IpaPayload.BAD_INFO.equals(IpaPayload.check(malformed)));
            }

            File shortTable = new File(home, "short-table");
            File dir = app(shortTable, "Reader.app");
            byte[] counted = binary("com.example.reader", "Reader");
            counted[counted.length - 32 + 15]++;
            write(new File(dir, "Info.plist"), counted);
            write(new File(dir, "Reader"), "Mach-O");
            check(IpaPayload.BAD_INFO.equals(IpaPayload.check(shortTable)));
            File badRef = new File(home, "bad-ref");
            dir = app(badRef, "Reader.app");
            byte[] referenced = binary("com.example.reader", "Reader");
            referenced[8 + 1] = (byte) 200;
            write(new File(dir, "Info.plist"), referenced);
            write(new File(dir, "Reader"), "Mach-O");
            check(IpaPayload.BAD_INFO.equals(IpaPayload.check(badRef)));
            File badOffset = new File(home, "bad-offset");
            dir = app(badOffset, "Reader.app");
            byte[] offset = binary("com.example.reader", "Reader");
            offset[offset.length - 32 - 9 + 8] = (byte) 0xff;
            write(new File(dir, "Info.plist"), offset);
            write(new File(dir, "Reader"), "Mach-O");
            check(IpaPayload.BAD_INFO.equals(IpaPayload.check(badOffset)));

            File bare = new File(home, "bare");
            check(bare.mkdirs());
            check(IpaPayload.ONE_APP.equals(IpaPayload.check(bare)));

            System.out.println("IpaPayloadTest passed: XML and binary Info.plist, truncation, missing app and executable");
        } finally {
            delete(home);
        }
    }

    static void delete(File f) {
        File[] children = f.listFiles();
        if (children != null) for (File child : children) delete(child);
        f.delete();
    }
}
