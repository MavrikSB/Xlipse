// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class Pin {
    private static final String TASKSET = "/system/bin/taskset";
    private static final String MASK = "3f";
    private static final long SAMSUNG = 0x53;
    private static final long M5 = 0x004;
    private static boolean mongoose;

    private Pin() { }

    static boolean hasMongooseM5() {
        if (mongoose) return true;
        boolean found;
        try (java.io.BufferedReader r =
                     new java.io.BufferedReader(new java.io.FileReader("/proc/cpuinfo"))) {
            StringBuilder text = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null) text.append(line).append('\n');
            found = hasMongooseM5(text.toString());
        } catch (java.io.IOException e) {
            return false;
        }
        mongoose = found;
        return found;
    }

    static boolean hasMongooseM5(String cpuinfo) {
        long implementer = -1;
        for (String line : cpuinfo.split("\n")) {
            if (line.isEmpty() || line.startsWith("processor")) {
                implementer = -1;
            } else if (line.startsWith("CPU implementer")) {
                implementer = hexValue(line);
            } else if (implementer == SAMSUNG && line.startsWith("CPU part") && hexValue(line) == M5) {
                return true;
            }
        }
        return false;
    }

    private static long hexValue(String line) {
        String v = line.substring(line.indexOf(':') + 1).trim();
        if (v.startsWith("0x") || v.startsWith("0X")) v = v.substring(2);
        try {
            return Long.parseLong(v, 16);
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    static java.util.List<String> wrap(java.util.List<String> cmd) {
        return wrap(applies(), cmd);
    }

    static java.util.List<String> wrap(boolean pin, java.util.List<String> cmd) {
        if (!pin) return cmd;
        cmd.add(0, TASKSET);
        cmd.add(1, MASK);
        return cmd;
    }

    static java.util.List<String> wrapOrWiden(java.util.List<String> cmd, int at, String every) {
        return wrapOrWiden(hasMongooseM5(), new java.io.File(TASKSET).exists(), cmd, at, every);
    }

    static java.util.List<String> wrapOrWiden(boolean m5, boolean taskset, java.util.List<String> cmd,
                                              int at, String every) {
        if (m5) return wrap(taskset, cmd);
        cmd.add(at, every);
        return cmd;
    }

    static String[] wrap(String... cmd) {
        return wrap(applies(), cmd);
    }

    static String[] wrap(boolean pin, String... cmd) {
        if (!pin) return cmd;
        String[] out = new String[cmd.length + 2];
        out[0] = TASKSET;
        out[1] = MASK;
        System.arraycopy(cmd, 0, out, 2, cmd.length);
        return out;
    }

    private static boolean applies() {
        return hasMongooseM5() && new java.io.File(TASKSET).exists();
    }
}
