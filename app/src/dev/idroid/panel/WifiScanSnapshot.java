// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.location.LocationManager;
import android.net.wifi.ScanResult;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.PowerManager;
import android.os.SystemClock;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;

public final class WifiScanSnapshot {
    private WifiScanSnapshot() {}
    private static final int SIZE = 64, LIMIT = 32;
    private static final long MAX_AGE_US = 90_000_000L;
    private static final long MIN_REFRESH_MS = 60_000L;
    private static final long REJECTED_BACKOFF_MS = 30 * 60_000L;
    private static long nextRefreshMs;

    public static byte[] read(Context context) {
        return read(context, null);
    }

    public static final class Snapshot {
        public final byte[] records;
        public final byte[][] rsn;

        private Snapshot(byte[] records, List<byte[]> elements) {
            this.records = records;
            this.rsn = records.length == 0 ? new byte[0][] : elements.toArray(new byte[0][]);
        }
    }

    public static Snapshot readWithRsn(Context context) {
        List<byte[]> elements = new ArrayList<>(LIMIT);
        byte[] records = read(context, elements);
        return new Snapshot(records, elements);
    }

    private static byte[] read(Context context, List<byte[]> elements) {
        try {
            if (context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                    != PackageManager.PERMISSION_GRANTED) return new byte[0];
            WifiManager wifi = context.getApplicationContext().getSystemService(WifiManager.class);
            if (wifi == null || !wifi.isWifiEnabled()) return new byte[0];
            List<ScanResult> cache = wifi.getScanResults();
            if (cache == null || cache.isEmpty()) return new byte[0];
            return encode(cache, SystemClock.elapsedRealtimeNanos() / 1000, WifiSnapshot.read(context), elements);
        } catch (RuntimeException unavailable) {
            return new byte[0];
        }
    }

    @SuppressWarnings("deprecation")
    public static synchronized boolean refreshIfStale(Context context, byte[] snapshot) {
        if (snapshot == null || (snapshot.length != 0 &&
                !(snapshot.length == SIZE && snapshot[4] == 1))) return false;
        long now = SystemClock.elapsedRealtime();
        if (now < nextRefreshMs) return false;
        try {
            if (context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                    != PackageManager.PERMISSION_GRANTED
                    || context.checkSelfPermission(Manifest.permission.CHANGE_WIFI_STATE)
                    != PackageManager.PERMISSION_GRANTED) return false;
            PowerManager power = context.getSystemService(PowerManager.class);
            if (power == null || power.isPowerSaveMode() || power.isDeviceIdleMode()
                    || !power.isInteractive()) return false;
            if (Build.VERSION.SDK_INT >= 28) {
                LocationManager location = context.getSystemService(LocationManager.class);
                if (location == null || !location.isLocationEnabled()) return false;
            }
            WifiManager wifi = context.getApplicationContext().getSystemService(WifiManager.class);
            if (wifi == null || !wifi.isWifiEnabled()) return false;
            nextRefreshMs = now + REJECTED_BACKOFF_MS;
            if (!wifi.startScan()) return false;
            nextRefreshMs = now + MIN_REFRESH_MS;
            return true;
        } catch (RuntimeException unavailable) {
            return false;
        }
    }

    private static byte[] encode(List<ScanResult> cache, long nowUs, byte[] connected, List<byte[]> elements) {
        HashMap<String, ScanResult> latest = new HashMap<>();
        for (ScanResult r : cache) {
            if (r == null || r.timestamp <= 0 || r.timestamp > nowUs
                    || r.BSSID == null || r.BSSID.length() != 17 || r.frequency <= 0) continue;
            String key = r.BSSID.toLowerCase(Locale.ROOT);
            ScanResult prior = latest.get(key);
            if (prior == null || r.timestamp > prior.timestamp) latest.put(key, r);
        }
        ArrayList<ScanResult> results = new ArrayList<>(latest.values());
        results.sort(Comparator.comparingInt((ScanResult r) -> r.level).reversed().thenComparing(r -> r.BSSID));
        ByteBuffer frames = ByteBuffer.allocate(SIZE * LIMIT);
        for (ScanResult r : results) {
            byte[] mac = mac(r.BSSID);
            byte[] name = name(r);
            if (mac == null || name == null) continue;
            boolean associated = connected[4] == 1;
            for (int i = 0; associated && i < 6; i++) associated = connected[38 + i] == mac[i];
            associated &= name.length == connected[5];
            for (int i = 0; associated && i < name.length; i++) associated = connected[6 + i] == name[i];
            if (nowUs - r.timestamp > MAX_AGE_US && !associated) continue;
            int base = frames.position();
            frames.putInt(0x57494631).put((byte) (associated ? 1 : 0)).put((byte) name.length).put(name);
            frames.position(base + 38);
            frames.put(mac);
            if (associated) frames.put(connected, 44, 16);
            else frames.putInt(r.frequency).putInt(r.level);
            frames.position(base + 60);
            frames.putInt(security(r));
            if (elements != null) elements.add(rsn(r));
            if (!frames.hasRemaining()) break;
        }
        return Arrays.copyOf(frames.array(), frames.position());
    }

    private static byte[] rsn(ScanResult r) {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                List<ScanResult.InformationElement> ies = r.getInformationElements();
                if (ies != null) for (ScanResult.InformationElement ie : ies) {
                    if (ie != null && ie.getId() == 48) return publicRsn(ie.getBytes());
                }
            } catch (RuntimeException unavailable) {
            }
        }
        return new byte[0];
    }

    private static byte[] publicRsn(ByteBuffer body) {
        ByteBuffer in = body.slice().order(ByteOrder.LITTLE_ENDIAN);
        if (in.remaining() < 18 || in.remaining() > 255 || in.getShort() != 1) return new byte[0];
        in.position(6);
        for (int list = 0; list < 2; list++) {
            if (in.remaining() < 2) return new byte[0];
            int count = in.getShort() & 0xffff;
            if (count == 0 || count > in.remaining() / 4) return new byte[0];
            in.position(in.position() + 4 * count);
        }
        if (in.remaining() == 1) return new byte[0];
        if (in.hasRemaining()) in.getShort();
        int prefix = in.position();
        boolean management = false;
        if (in.hasRemaining()) {
            if (in.remaining() < 2) return new byte[0];
            int skip = (in.getShort() & 0xffff) * 16;
            if (in.remaining() != skip && in.remaining() != skip + 4) return new byte[0];
            in.position(in.position() + skip);
            management = in.hasRemaining();
        }
        byte[] result = new byte[2 + prefix + (management ? 6 : 0)];
        result[0] = 48;
        result[1] = (byte) (result.length - 2);
        body.duplicate().get(result, 2, prefix);
        if (management) in.get(result, 2 + prefix + 2, 4);
        return result;
    }

    @SuppressWarnings("deprecation")
    private static byte[] name(ScanResult r) {
        byte[] name;
        if (Build.VERSION.SDK_INT >= 33 && r.getWifiSsid() != null) {
            name = r.getWifiSsid().getBytes();
            if (!Arrays.equals(name, new String(name, StandardCharsets.UTF_8).getBytes(StandardCharsets.UTF_8)))
                return null;
        } else {
            if (r.SSID == null || WifiManager.UNKNOWN_SSID.equals(r.SSID)) return null;
            name = r.SSID.getBytes(StandardCharsets.UTF_8);
        }
        return name.length == 0 || name.length > 32 ? null : name;
    }

    private static byte[] mac(String address) {
        if (address.equals("02:00:00:00:00:00") || address.equals("00:00:00:00:00:00")) return null;
        byte[] bytes = new byte[6];
        for (int i = 0; i < 6; i++) {
            int pos = i * 3;
            int hi = Character.digit(address.charAt(pos), 16);
            int lo = Character.digit(address.charAt(pos + 1), 16);
            if (hi < 0 || lo < 0 || (i > 0 && address.charAt(pos - 1) != ':')) return null;
            bytes[i] = (byte) ((hi << 4) | lo);
        }
        return (bytes[0] & 1) == 0 ? bytes : null;
    }

    private static int security(ScanResult r) {
        String caps = r.capabilities == null ? "" : r.capabilities;
        boolean rsn = caps.contains("WPA2") || caps.contains("RSN");
        if (Build.VERSION.SDK_INT >= 33) {
            int[] types = r.getSecurityTypes();
            for (int type : types) if (type == WifiInfo.SECURITY_TYPE_SAE) return 2;
            if (types.length == 1) {
                if (types[0] == WifiInfo.SECURITY_TYPE_PSK && rsn) return 1;
                if (types[0] == WifiInfo.SECURITY_TYPE_OPEN) return 0;
            }
            return 3;
        }
        if (caps.contains("SAE")) return 2;
        if (rsn && caps.contains("PSK")) return 1;
        return caps.replace("[WPS]", "").equals("[ESS]") ? 0 : 3;
    }
}
