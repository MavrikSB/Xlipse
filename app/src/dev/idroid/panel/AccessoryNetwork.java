// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.wifi.WifiManager;
import android.net.wifi.WifiNetworkSpecifier;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import java.nio.charset.StandardCharsets;

final class AccessoryNetwork implements AutoCloseable {
    interface Listener {
        void ready(Network network, LinkProperties properties);
        void lost(String reason);
    }

    private final Context context;
    private final ConnectivityManager cm;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Listener listener;
    private Lease current;

    AccessoryNetwork(Context context, Listener listener) {
        this.context = context.getApplicationContext();
        this.cm = this.context.getSystemService(ConnectivityManager.class);
        this.listener = listener;
    }

    void start(String ssid, String password) {
        close();
        if (Build.VERSION.SDK_INT < 31 || cm == null || context.getApplicationInfo().targetSdkVersion < 31) {
            listener.lost("A separate car network needs Android 12 or later");
            return;
        }
        if (ssid == null || ssid.isEmpty() || ssid.indexOf('\0') >= 0
                || ssid.getBytes(StandardCharsets.UTF_8).length > 32
                || password == null || !password.matches("[ -~]{8,63}")) {
            listener.lost("Check the car hotspot name and WPA2 password");
            return;
        }
        String permission = Build.VERSION.SDK_INT >= 33
                ? Manifest.permission.NEARBY_WIFI_DEVICES : Manifest.permission.ACCESS_FINE_LOCATION;
        if (context.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
            listener.lost("Car Wi-Fi permission not granted");
            return;
        }
        try {
            WifiManager wifi = context.getSystemService(WifiManager.class);
            if (wifi == null || !wifi.isStaConcurrencyForLocalOnlyConnectionsSupported()) {
                listener.lost("This phone cannot join a separate car Wi-Fi at the same time");
                return;
            }
            if (!wifi.isWifiEnabled()) {
                listener.lost("Turn on Wi-Fi first");
                return;
            }
            NetworkRequest request = new NetworkRequest.Builder()
                    .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                    .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                    .setNetworkSpecifier(new WifiNetworkSpecifier.Builder()
                            .setSsid(ssid).setWpa2Passphrase(password).build())
                    .build();
            Lease lease = new Lease(cm.getActiveNetwork());
            current = lease;
            cm.registerDefaultNetworkCallback(lease.monitor, main);
            lease.monitorRegistered = true;
            cm.requestNetwork(request, lease, main);
            lease.requested = true;
            main.postDelayed(lease.timeout, 90000);
        } catch (SecurityException denied) {
            close();
            listener.lost("Android refused the car Wi-Fi request; check permissions");
        } catch (RuntimeException failed) {
            close();
            listener.lost("Cannot request a separate car Wi-Fi");
        }
    }

    void observe(Network selected) {
        close();
        try {
            Lease lease = new Lease(null);
            lease.observed = true;
            lease.car = selected;
            current = lease;
            NetworkRequest request = new NetworkRequest.Builder()
                    .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                    .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build();
            cm.registerNetworkCallback(request, lease, main);
            lease.requested = true;
            main.postDelayed(lease.timeout, 10000);
        } catch (RuntimeException denied) {
            close();
            listener.lost("Cannot watch the connected Wi-Fi");
        }
    }

    @Override public void close() {
        if (Looper.myLooper() != main.getLooper()) throw new IllegalStateException("Main thread required");
        Lease lease = current;
        current = null;
        if (lease == null) return;
        main.removeCallbacks(lease.timeout);
        if (lease.requested) unregister(lease);
        if (lease.monitorRegistered) unregister(lease.monitor);
    }

    private void unregister(ConnectivityManager.NetworkCallback callback) {
        try {
            cm.unregisterNetworkCallback(callback);
        } catch (IllegalArgumentException alreadyReleased) {
        }
    }

    private final class Lease extends ConnectivityManager.NetworkCallback {
        final Network previousDefault;
        boolean monitorRegistered, requested, accepted, published, observed;
        Network car;
        LinkProperties links;
        final Runnable timeout = () -> fail("Timed out waiting for the car Wi-Fi");
        final ConnectivityManager.NetworkCallback monitor = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(Network network) {
                if (!network.equals(previousDefault)) fail("Default network changed; car connection stopped");
            }
            @Override public void onLost(Network network) {
                if (network.equals(previousDefault)) fail("Default network lost; car connection stopped");
            }
        };

        Lease(Network previousDefault) {
            this.previousDefault = previousDefault;
        }

        void fail(String reason) {
            if (current != this) return;
            close();
            listener.lost(reason);
        }

        @Override public void onAvailable(Network network) {
            if (current != this || observed) return;
            if (network.equals(previousDefault) || (car != null && !network.equals(car))) {
                fail("Could not keep the separate car network");
                return;
            }
            car = network;
        }

        @Override public void onUnavailable() {
            if (current != this) return;
            requested = false;
            fail("Car hotspot not found or connection cancelled");
        }

        @Override public void onLost(Network network) {
            if (network.equals(car)) fail("Car Wi-Fi disconnected");
        }

        @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) {
            if (current != this || !network.equals(car)) return;
            if (!caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
                    || caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)
                    || (!observed && caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET))) {
                fail("The car network is not a separate Wi-Fi");
                return;
            }
            if (!accepted) {
                accepted = true;
                publish();
            }
        }

        @Override public void onLinkPropertiesChanged(Network network, LinkProperties properties) {
            if (current != this || !network.equals(car) || properties.equals(links)) return;
            if (published && (!links.getInterfaceName().equals(properties.getInterfaceName())
                    || !properties.getLinkAddresses().containsAll(links.getLinkAddresses()))) {
                fail("The car network interface or address changed; reconnect");
                return;
            }
            links = properties;
            publish();
        }

        private void publish() {
            if (published || !accepted || links == null || links.getInterfaceName() == null
                    || links.getLinkAddresses().isEmpty()) return;
            main.removeCallbacks(timeout);
            published = true;
            listener.ready(car, links);
        }
    }
}
