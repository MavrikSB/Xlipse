// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.Build;

import java.net.Inet4Address;
import java.net.NetworkInterface;
import java.net.SocketException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

final class WifiSnapshot {
    private WifiSnapshot() {}

    private static byte[] empty() {
        byte[] out = new byte[64];
        out[0] = 'W';
        out[1] = 'I';
        out[2] = 'F';
        out[3] = '1';
        return out;
    }

    @SuppressWarnings("deprecation")
    static byte[] read(Context context) {
        try {
            ConnectivityManager cm = context.getSystemService(ConnectivityManager.class);
            if (cm == null) return empty();
            Network active = cm.getActiveNetwork();
            byte[] out = active == null ? null : snapshot(context, cm, active);
            if (out != null) return out;
            for (Network network : cm.getAllNetworks()) {
                if (network.equals(active)) continue;
                out = snapshot(context, cm, network);
                if (out != null) return out;
            }
        } catch (RuntimeException unavailable) {
        }
        return empty();
    }

    private static byte[] snapshot(Context context, ConnectivityManager cm, Network network) {
        NetworkCapabilities caps = cm.getNetworkCapabilities(network);
        if (caps == null || !caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
                || caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)
                || !caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)) return null;
        LinkProperties link = cm.getLinkProperties(network);
        if (link == null || link.getInterfaceName() == null || link.getLinkAddresses().isEmpty()) return null;
        byte[] out = empty();
        out[4] = 1;
        ByteBuffer buf = ByteBuffer.wrap(out);
        try {
            NetworkInterface iface = NetworkInterface.getByName(link.getInterfaceName());
            if (iface != null && iface.getIndex() > 0) buf.putInt(52, iface.getIndex());
        } catch (SocketException | SecurityException hidden) {
        }
        for (LinkAddress address : link.getLinkAddresses()) {
            if (address.getAddress() instanceof Inet4Address) {
                System.arraycopy(address.getAddress().getAddress(), 0, out, 56, 4);
                break;
            }
        }
        try {
            WifiInfo info = wifiInfo(context, caps, buf.getInt(56));
            if (info != null) {
                int frequency = info.getFrequency(), rssi = info.getRssi();
                if (frequency > 0) buf.putInt(44, frequency);
                if (rssi > -127 && rssi < 0) buf.putInt(48, rssi);
                writeIdentity(out, info.getSSID(), info.getBSSID());
            }
        } catch (RuntimeException unavailable) {
        }
        return out;
    }

    @SuppressWarnings("deprecation")
    private static WifiInfo wifiInfo(Context context, NetworkCapabilities caps, int ipv4) {
        WifiInfo scoped = null;
        if (Build.VERSION.SDK_INT >= 31) {
            Object info = caps.getTransportInfo();
            scoped = info instanceof WifiInfo ? (WifiInfo) info : null;
            if (context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                    != PackageManager.PERMISSION_GRANTED) return scoped;
            if (scoped != null && scoped.getSSID() != null && !WifiManager.UNKNOWN_SSID.equals(scoped.getSSID())
                    && scoped.getBSSID() != null && !"02:00:00:00:00:00".equals(scoped.getBSSID())) return scoped;
        }
        try {
            WifiManager manager = context.getApplicationContext().getSystemService(WifiManager.class);
            WifiInfo current = manager == null ? null : manager.getConnectionInfo();
            if (current == null) return scoped;
            if (Build.VERSION.SDK_INT < 31) return current;
            if (ipv4 != 0 && Integer.reverseBytes(current.getIpAddress()) == ipv4) return current;
            if (scoped != null && scoped.getNetworkId() >= 0 && current.getNetworkId() == scoped.getNetworkId())
                return current;
        } catch (RuntimeException unavailable) {
        }
        return scoped;
    }

    private static void writeIdentity(byte[] out, String ssid, String bssid) {
        if (ssid != null && ssid.length() > 2 && ssid.startsWith("\"") && ssid.endsWith("\"")) {
            byte[] name = ssid.substring(1, ssid.length() - 1).getBytes(StandardCharsets.UTF_8);
            if (name.length <= 32) {
                out[5] = (byte) name.length;
                System.arraycopy(name, 0, out, 6, name.length);
            }
        }
        if (bssid == null || bssid.length() != 17 || "02:00:00:00:00:00".equals(bssid)) return;
        byte[] mac = new byte[6];
        for (int i = 0; i < 6; i++) {
            int pos = i * 3;
            int hi = Character.digit(bssid.charAt(pos), 16);
            int lo = Character.digit(bssid.charAt(pos + 1), 16);
            if (hi < 0 || lo < 0 || (i > 0 && bssid.charAt(pos - 1) != ':')) return;
            mac[i] = (byte) (hi * 16 + lo);
        }
        if ((mac[0] & 1) == 0) System.arraycopy(mac, 0, out, 38, mac.length);
    }
}
