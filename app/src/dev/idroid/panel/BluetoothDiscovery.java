// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.Set;
import java.util.function.BooleanSupplier;


final class BluetoothDiscovery {
    static final int SCAN_MS = 10_000;

    static int accessoryWait(long requested, long now) {
        return (int) Math.max(0, Math.min(160, SCAN_MS - (now - requested)));
    }

    static final class Incoming<T> {
        private T pending;
        private long reportedAt;

        synchronized T pending() { return pending; }

        synchronized T replace(T next) {
            T old = pending;
            pending = next;
            reportedAt = 0;
            return old;
        }

        synchronized void reported(T candidate, long now) {
            if (candidate == pending) reportedAt = now;
        }

        synchronized T selected(AudioPeers<?> taps, byte[] request, long now) {
            return taps.after(request, now, reportedAt) ? pending : null;
        }
    }

    private long interaction, sequence, consumed;


    private final long[] available = new long[3];
    private int next;

    synchronized void input(long now) {
        interaction = now;
        ++sequence;
    }

    synchronized void pause() {
        consumed = sequence;
    }



    static final class Request {
        private final long time, input;

        private Request(long time, long input) {
            this.time = time;
            this.input = input;
        }

        boolean hasInput() { return input != 0; }
    }

    synchronized Request request(long now) {
        boolean recent = sequence > consumed && now >= interaction && now - interaction <= 2000;
        return new Request(now, recent ? sequence : 0);
    }

    synchronized boolean consume(Request request) {
        if (request.input <= consumed) return false;
        consumed = request.input;
        return true;
    }



    boolean tryStart(long now, BooleanSupplier start) {
        synchronized (available) {
            if (now < available[next] || !start.getAsBoolean()) return false;
            available[next] = now + 30_000;
            next = (next + 1) % available.length;
            return true;
        }
    }


    boolean reserve(Request request) {
        return consume(request) && tryStart(request.time, () -> true);
    }



    static final class BondWindow<T> {
        static final int VISIBLE_SECONDS = 45;
        private final Set<T> classicPeers = new HashSet<>();
        private T candidate;
        private long end;

        BondWindow(int seconds, long now) {
            end = now + Math.min(seconds, VISIBLE_SECONDS) * 1000L;
        }

        long remaining(long now) {
            return Math.max(0, end - now);
        }

        boolean start(T device, boolean discoverable, long now) {
            if (candidate != null || device == null || !discoverable || now >= end) return false;
            candidate = device;
            classicPeers.removeIf(peer -> !device.equals(peer));
            end = now + 45_000;
            return true;
        }

        boolean matches(T device) {
            return candidate != null && candidate.equals(device);
        }



        void observeClassicLink(T device) {
            if (candidate == null || matches(device)) classicPeers.add(device);
        }

        boolean sawClassicLink(T device) {
            return matches(device) && classicPeers.contains(device);
        }

        long waitForRoute(long now) {
            end = now + 12_000;
            return end;
        }

        void waitForGuest(long now) {
            end = now + 30_000;
        }
    }



    static byte[] record(byte[] address, int addressType, boolean connectable, int rssi, byte[] ad) {
        if (address == null || address.length != 6 || (addressType != 0 && addressType != 1)
                || rssi < -127 || (rssi > 20 && rssi != 127)
                || ad == null || ad.length == 0 || ad.length > 62) return null;
        byte[] packet = new byte[9 + ad.length];
        System.arraycopy(address, 0, packet, 0, 6);
        packet[6] = (byte) addressType;
        packet[7] = (byte) (connectable ? 1 : 0);
        packet[8] = (byte) rssi;
        System.arraycopy(ad, 0, packet, 9, ad.length);
        return packet;
    }




    static final class Peers<T> {
        private final HashMap<Long, T> entries = new HashMap<>();
        private long start, until;

        void begin(long now) {
            entries.clear();
            start = now;
            until = now + SCAN_MS + 2000;
        }

        void clear() {
            entries.clear();
            until = 0;
        }

        private static long key(byte[] p, int start) {
            long key = 0;
            for (int i = 0; i < 7; i++) key = (key << 8) | (p[start + i] & 255);
            return key;
        }

        void add(byte[] report, T peer) {
            if (until == 0 || report.length < 8 || report[7] != 1 || peer == null) return;
            if (entries.size() < 64) entries.put(key(report, 0), peer);
        }

        T take(byte[] request, int length, long now) {
            if (now < start || now >= until) clear();

            if (length != 8 || request.length < length || request[0] != 'G') return null;
            T match = entries.get(key(request, 1));
            if (match != null) clear();
            return match;
        }
    }



    static final class AudioPeers<T> {
        private static final class Seen<T> {
            final T device;
            final long time;
            Seen(T device, long time) { this.device = device; this.time = time; }
        }

        private final LinkedHashMap<Long, Seen<T>> found = new LinkedHashMap<>();
        private long input, routed, routedAt;

        private static long address(byte[] p, int offset) {
            long result = 0;
            for (int i = 0; i < 6; ++i) result = (result << 8) | (p[offset + i] & 255);
            return result;
        }

        synchronized void input(long now) { input = now; }

        synchronized void clear() {
            found.clear();
            input = routedAt = 0;
        }



        synchronized void route(byte[] record, long now) {
            routed = address(record, 0);
            routedAt = now;
            found.remove(routed);
        }

        synchronized boolean routed(byte[] request, long now) {
            return after(request, now, routedAt) && address(request, 1) == routed;
        }

        private synchronized boolean after(byte[] request, long now, long shown) {
            return recent(request, now) && shown > 0 && input > shown && now - shown < 45_000;
        }

        synchronized void report(byte[] record, T device, long now) {
            if (record.length <= 10 || (record[7] & 31) != 4 || device == null) return;
            long key = address(record, 0);
            if (key == routed) routedAt = 0;
            if (found.size() >= 64 && !found.containsKey(key)) found.remove(found.keySet().iterator().next());
            found.put(key, new Seen<>(device, now));
        }

        synchronized boolean recent(byte[] request, long now) {
            return request.length == 7 && request[0] == 'C' && input > 0 && now >= input && now - input <= 2000;
        }

        synchronized T take(byte[] request, long now) {
            if (!recent(request, now)) return null;
            Seen<T> seen = found.get(address(request, 1));
            if (seen == null || input <= seen.time || now - seen.time >= 45_000) return null;
            clear();
            return seen.device;
        }
    }



    static byte[] accessory(byte[] address, int deviceClass, int rssi, String name) {
        if (rssi < -127 || rssi > 20) return null;
        byte[] packet = classic(address, deviceClass, name, 10);
        if (packet != null) packet[9] = (byte) rssi;
        return packet;
    }


    static byte[] bond(byte[] address, int deviceClass, String name) {
        return classic(address, deviceClass, name, 9);
    }

    private static byte[] classic(byte[] address, int deviceClass, String name, int prefix) {
        if (address == null || address.length != 6 || (deviceClass & 0xff000003) != 0
                || name == null || name.length() > 248 || name.trim().isEmpty()) return null;
        for (int i = 0; i < name.length(); i++) {
            if (Character.isISOControl(name.charAt(i))) return null;
        }
        byte[] utf8 = name.getBytes(StandardCharsets.UTF_8);
        if (utf8.length > 248) return null;
        byte[] packet = new byte[prefix + utf8.length];
        System.arraycopy(address, 0, packet, 0, 6);
        packet[6] = (byte) deviceClass;
        packet[7] = (byte) (deviceClass >> 8);
        packet[8] = (byte) (deviceClass >> 16);
        System.arraycopy(utf8, 0, packet, prefix, utf8.length);
        return packet;
    }
}
