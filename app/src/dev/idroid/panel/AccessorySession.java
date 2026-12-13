// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.net.LinkProperties;
import android.net.Network;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;
import java.net.InetAddress;
import java.util.LinkedHashMap;
import java.util.Map;

final class AccessorySession implements AccessoryNetwork.Listener, AccessoryDiscovery.Listener {
    private static AccessorySession current;
    private final AccessoryNetwork lease;
    private final AccessoryDiscovery discovery;
    private final File home;
    private final int panelUid;
    private final Map<String, Endpoint> candidates = new LinkedHashMap<>();
    private String status = "Checking the car network…";
    private Network network;
    private LinkProperties link;
    private Runnable release;
    private String selected;
    private Runnable refresh;

    private static final class Endpoint {
        final InetAddress address;
        final int port;
        Endpoint(InetAddress address, int port) { this.address = address; this.port = port; }
    }

    private AccessorySession(Context context, int panelUid) {
        this.panelUid = panelUid;
        home = context.getFilesDir();
        lease = new AccessoryNetwork(context, this);
        discovery = new AccessoryDiscovery(context, this);
    }

    static void show(Activity activity) {
        if (current != null) {
            current.inspect(activity);
            return;
        }
        android.net.ConnectivityManager cm = activity.getSystemService(android.net.ConnectivityManager.class);
        java.util.List<String> items = new java.util.ArrayList<>();
        java.util.List<Network> networks = new java.util.ArrayList<>();
        for (Network n : cm.getAllNetworks()) {
            android.net.NetworkCapabilities caps = cm.getNetworkCapabilities(n);
            LinkProperties lp = cm.getLinkProperties(n);
            if (lp == null || lp.getInterfaceName() == null || caps == null ||
                    !caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_WIFI) ||
                    caps.hasTransport(android.net.NetworkCapabilities.TRANSPORT_VPN)) continue;
            networks.add(n);
            items.add("Use connected Wi-Fi · " + lp.getInterfaceName());
        }
        android.net.wifi.WifiManager wifi = activity.getSystemService(android.net.wifi.WifiManager.class);
        if (wifi != null && wifi.isStaConcurrencyForLocalOnlyConnectionsSupported())
            items.add("Join a car hotspot");
        AlertDialog.Builder dialog = new AlertDialog.Builder(activity).setTitle("Car Wi-Fi")
                .setNegativeButton("Cancel", null);
        if (items.isEmpty()) dialog.setMessage("Connect to the car hotspot in Android first");
        else dialog.setItems(items.toArray(new String[0]), (d, i) -> {
            if (i == networks.size()) { requestHotspot(activity); return; }
            AccessorySession s = begin(activity);
            if (s != null) s.lease.observe(networks.get(i));
        });
        dialog.show();
    }

    private static AccessorySession begin(Activity activity) {
        if (current != null) return null;
        try {
            int uid = activity.getPackageManager().getApplicationInfo(activity.getPackageName(), 0).uid;
            current = new AccessorySession(activity.getApplicationContext(), uid);
            current.inspect(activity);
            return current;
        } catch (android.content.pm.PackageManager.NameNotFoundException missing) {
            android.widget.Toast.makeText(activity, "Xlipse app not found", android.widget.Toast.LENGTH_LONG).show();
            return null;
        }
    }

    static void requestHotspot(Activity activity) {
        String permission = android.Manifest.permission.NEARBY_WIFI_DEVICES;
        if (activity.checkSelfPermission(permission) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
            activity.requestPermissions(new String[]{permission}, 874);
            return;
        }
        LinearLayout fields = column(activity);
        EditText ssid = new EditText(activity);
        ssid.setHint("Car hotspot name");
        ssid.setSingleLine();
        ssid.setSaveEnabled(false);
        fields.addView(ssid);
        EditText password = new EditText(activity);
        password.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        password.setHint("WPA2 password");
        password.setSaveEnabled(false);
        fields.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO_EXCLUDE_DESCENDANTS);
        fields.addView(password);
        new AlertDialog.Builder(activity).setTitle("Connect car Wi-Fi").setView(fields)
            .setNegativeButton("Cancel", null).setPositiveButton("Connect", (dialog, which) -> {
                AccessorySession s = begin(activity);
                if (s != null) s.lease.start(ssid.getText().toString(), password.getText().toString());
                password.setText("");
            }).show();
    }

    private static LinearLayout column(Activity activity) {
        LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * activity.getResources().getDisplayMetrics().density);
        column.setPadding(pad, pad, pad, 0);
        return column;
    }

    private void inspect(Activity activity) {
        LinearLayout list = column(activity);
        android.widget.ScrollView scroll = new android.widget.ScrollView(activity);
        scroll.addView(list);
        AlertDialog dialog = new AlertDialog.Builder(activity).setTitle("Car Wi-Fi").setView(scroll)
                .setNegativeButton("Disconnect", (d,w) -> stop("Disconnected")).setPositiveButton("Close", null).create();
        Runnable render = () -> {
            list.removeAllViews();
            TextView title = new TextView(activity);
            title.setText(status);
            list.addView(title);
            if (selected != null) return;
            for (Map.Entry<String, Endpoint> item : candidates.entrySet()) {
                Endpoint target = item.getValue();
                String name = item.getKey();
                Button choose = new Button(activity);
                choose.setAllCaps(false);
                choose.setText("Choose " + name + "\n" + target.address.getHostAddress() + " · " + target.port);
                choose.setOnClickListener(v -> select(name, target));
                list.addView(choose);
            }
        };
        refresh = render;
        dialog.setOnDismissListener(d -> { if (refresh == render) refresh = null; });
        dialog.show();
        render.run();
    }

    private void update(String message) {
        status = message;
        if (refresh != null) refresh.run();
    }

    private static final java.util.concurrent.Executor worker =
            java.util.concurrent.Executors.newSingleThreadExecutor();
    private final android.os.Handler main = new android.os.Handler(android.os.Looper.getMainLooper());

    private void select(String name, Endpoint endpoint) {
        if (current != this || selected != null || candidates.get(name) != endpoint) return;
        selected = name;
        update("Setting up the car network route…");
        final Runnable[] cleanup = new Runnable[1];
        release = () -> worker.execute(() -> { if (cleanup[0] != null) cleanup[0].run(); });
        worker.execute(() -> {
            try {
                int index = AccessoryRoute.checkedIndex(link, endpoint.address, endpoint.port);
                if (panelUid == android.os.Process.myUid()) {
                    cleanup[0] = new AccessoryRoute(home, network, link, endpoint.address, endpoint.port)::close;
                } else {
                    cleanup[0] = new AccessoryRelay(home, network, index, endpoint.address, endpoint.port)::close;
                }
                main.post(() -> {
                    if (current == this && name.equals(selected) && candidates.get(name) == endpoint)
                        update("Route set for " + name);
                });
            } catch (IOException | RuntimeException e) {
                main.post(() -> {
                    if (current == this && name.equals(selected) && candidates.get(name) == endpoint)
                        stop("Cannot route to the car service");
                });
            }
        });
    }

    public void ready(Network network, LinkProperties properties) {
        if (current != this) return;
        this.network = network;
        link = properties;
        update("Looking for the car's AirPlay service…");
        discovery.start(network);
    }

    public void found(String instance, InetAddress address, int port) {
        if (current != this) return;
        if (!AccessoryRoute.onLink(link, address)) { removed(instance); return; }
        Endpoint previous = candidates.get(instance);
        if (previous != null && previous.address.equals(address) && previous.port == port) return;
        if (instance.equals(selected)) removed(instance);
        candidates.put(instance, new Endpoint(address, port));
        if (selected == null) update("Only choose a car service you recognise");
    }

    public void removed(String instance) {
        if (current != this) return;
        candidates.remove(instance);
        if (instance.equals(selected)) {
            release.run();
            release = null;
            selected = null;
        }
        if (selected == null) update(candidates.isEmpty() ? "Looking for the car's AirPlay service…" : "Only choose a car service you recognise");
    }

    public void lost(String reason) { stop(reason); }
    public void failed(String reason) { stop(reason); }
    private void stop(String reason) {
        if (current != this) return;
        current = null;
        if (release != null) release.run();
        discovery.close();
        lease.close();
        candidates.clear();
        selected = null;
        update(reason);
    }
}
