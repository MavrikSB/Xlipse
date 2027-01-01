// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;

final class DeviceTier {
    static final int MIN_SUPPORTED_MEMORY_GB = 6;
    static final long LOW_RAM_BYTES = 13L << 29;
    static final int LOW_SHORT_SIDE_PX = 720;
    static final long ARMV9_HIGH_CLOCK_KHZ = 3_100_000L;

    private static final long IMPL_ARM = 0x41;
    private static final long IMPL_HISILICON = 0x48;
    private static final long IMPL_QUALCOMM = 0x51;
    private static final long IMPL_SAMSUNG = 0x53;

    private static volatile boolean flagshipCpuCached;

    private DeviceTier() { }

    static int soldMemoryGb(long totalMemoryBytes) {
        if (totalMemoryBytes <= 0) return 0;
        for (int gb : new int[] {2, 3, 4, 6, 8, 10, 12, 16, 18, 20, 24})
            if (totalMemoryBytes <= ((long) gb << 30)) return gb;
        return 32;
    }

    static boolean memorySupported(long totalMemoryBytes) {
        int sold = soldMemoryGb(totalMemoryBytes);
        return sold == 0 || sold >= MIN_SUPPORTED_MEMORY_GB;
    }

    static boolean preferLightDisplay(long totalMemoryBytes, int shortSidePx,
                                      boolean smallGpu, boolean midLowCpu) {
        if (smallGpu) return true;
        if (totalMemoryBytes > 0 && totalMemoryBytes <= LOW_RAM_BYTES) return true;
        if (shortSidePx > 0 && shortSidePx <= LOW_SHORT_SIDE_PX) return true;
        return midLowCpu;
    }

    static boolean isMidLowCpu() {
        if (flagshipCpuCached) return false;
        String cpuinfo = readText("/proc/cpuinfo");
        if (cpuinfo == null || cpuinfo.isEmpty()) return false;
        boolean midLow = isMidLowCpu(cpuinfo, readPeakCpuFreqKhz());
        if (!midLow) flagshipCpuCached = true;
        return midLow;
    }

    static boolean isMidLowCpu(String cpuinfo, long peakFreqKhz) {
        if (cpuinfo == null || cpuinfo.isEmpty()) return false;
        int parsedCores = 0;
        int armv9BigCores = 0;
        boolean hasUnknownCore = false;
        long implementer = -1;
        for (String raw : cpuinfo.split("\n")) {
            String line = raw.trim();
            if (line.isEmpty() || line.startsWith("processor")) {
                implementer = -1;
            } else if (line.startsWith("CPU implementer")) {
                implementer = hexValue(line);
            } else if (implementer >= 0 && line.startsWith("CPU part")) {
                long part = hexValue(line);
                if (part < 0) continue;
                parsedCores++;
                if (isFlagshipPrime(implementer, part)) return false;
                if (isArmv9Big(implementer, part)) {
                    armv9BigCores++;
                } else if (!isKnownMidLowCore(implementer, part)) {
                    hasUnknownCore = true;
                }
            }
        }
        if (parsedCores == 0 || hasUnknownCore) return false;
        if (armv9BigCores >= 4 && (peakFreqKhz <= 0 || peakFreqKhz >= ARMV9_HIGH_CLOCK_KHZ)) return false;
        return true;
    }

    private static boolean isFlagshipPrime(long impl, long part) {
        if (impl == IMPL_ARM) {
            return part == 0xd48
                    || part == 0xd4e
                    || part == 0xd82
                    || part == 0xd85
                    || part == 0xd8c
                    || part == 0xd90;
        }
        if (impl == IMPL_QUALCOMM) {
            return part > 0 && part < 0x100;
        }
        return false;
    }

    private static boolean isArmv9Big(long impl, long part) {
        if (impl != IMPL_ARM) return false;
        return part == 0xd4d
                || part == 0xd81
                || part == 0xd87
                || part == 0xd8b;
    }

    private static boolean isKnownMidLowCore(long impl, long part) {
        if (impl == IMPL_ARM) {
            return part <= 0xd47
                    || part == 0xd4b
                    || part == 0xd80
                    || part == 0xd88
                    || part == 0xd8a;
        }
        if (impl == IMPL_QUALCOMM) {
            return part >= 0x800 && part <= 0x805;
        }
        if (impl == IMPL_SAMSUNG) {
            return part >= 0x001 && part <= 0x004;
        }
        if (impl == IMPL_HISILICON) {
            return part == 0xd01 || part == 0xd02 || part == 0xd40;
        }
        return false;
    }

    static long readPeakCpuFreqKhz() {
        File cpuRoot = new File("/sys/devices/system/cpu");
        File[] entries = cpuRoot.listFiles();
        if (entries == null) return 0;
        long max = 0;
        for (File cpu : entries) {
            String name = cpu.getName();
            if (!name.startsWith("cpu") || name.length() <= 3
                    || !Character.isDigit(name.charAt(3))) continue;
            long khz = readLong(new File(cpu, "cpufreq/cpuinfo_max_freq"));
            if (khz <= 0) khz = readLong(new File(cpu, "cpufreq/scaling_max_freq"));
            if (khz > max) max = khz;
        }
        return max;
    }

    private static String readText(String path) {
        try (BufferedReader r = new BufferedReader(new FileReader(path))) {
            StringBuilder out = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null) out.append(line).append('\n');
            return out.toString();
        } catch (IOException e) {
            return null;
        }
    }

    private static long readLong(File file) {
        try (BufferedReader r = new BufferedReader(new FileReader(file))) {
            String line = r.readLine();
            return line == null ? 0 : Long.parseLong(line.trim());
        } catch (IOException | NumberFormatException e) {
            return 0;
        }
    }

    private static long hexValue(String line) {
        int colon = line.indexOf(':');
        if (colon < 0) return -1;
        String v = line.substring(colon + 1).trim();
        if (v.startsWith("0x") || v.startsWith("0X")) v = v.substring(2);
        try {
            return Long.parseLong(v, 16);
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}
