// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.telephony.PhoneStateListener;
import android.telephony.ServiceState;
import android.telephony.SignalStrength;
import android.telephony.SubscriptionInfo;
import android.telephony.SubscriptionManager;
import android.telephony.TelephonyDisplayInfo;
import android.telephony.TelephonyManager;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.List;

@SuppressWarnings("deprecation")
final class CellularLink {
    static final int MAGIC = 0x4c434449;
    static final int REQUEST = 42;
    private static final String KEY = "cellular-status";
    private static final int SIMS = 2;
    private static final long SETTLE_MS = 200;
    private static final int STATUS_NONE = 0, STATUS_NO_SERVICE = 2, STATUS_CONNECTED = 5;

    private static CellularLink running;

    private final Context app;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Runnable publish = this::publish;
    private final TelephonyManager telephony;
    private final SubscriptionManager subscriptions;
    private final ConnectivityManager connectivity;
    private List<Sim> sims;
    private boolean mobileData;

    private final SubscriptionManager.OnSubscriptionsChangedListener subscriptionListener =
            new SubscriptionManager.OnSubscriptionsChangedListener() {
                @Override
                public void onSubscriptionsChanged() {
                    readSims();
                }
            };
    private final ConnectivityManager.NetworkCallback networkCallback = new ConnectivityManager.NetworkCallback() {
        @Override
        public void onCapabilitiesChanged(Network network, NetworkCapabilities capabilities) {
            mobileData = capabilities.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR);
            changed();
        }

        @Override
        public void onLost(Network network) {
            mobileData = false;
            changed();
        }
    };

    private final class Sim extends PhoneStateListener {
        final int id;
        final TelephonyManager manager;
        String carrier;
        ServiceState service;
        int bars, type;

        Sim(int id) {
            this.id = id;
            manager = telephony.createForSubscriptionId(id);
            manager.listen(this, LISTEN_SERVICE_STATE | LISTEN_SIGNAL_STRENGTHS
                    | (Build.VERSION.SDK_INT >= 30 ? LISTEN_DISPLAY_INFO_CHANGED : LISTEN_DATA_CONNECTION_STATE));
        }

        @Override
        public void onServiceStateChanged(ServiceState state) {
            service = state;
            changed();
        }

        @Override
        public void onSignalStrengthsChanged(SignalStrength strength) {
            bars = Math.max(0, Math.min(4, strength.getLevel()));
            changed();
        }

        @Override
        public void onDisplayInfoChanged(TelephonyDisplayInfo info) {
            type = CellularMapping.type(info.getNetworkType(), info.getOverrideNetworkType());
            changed();
        }

        @Override
        public void onDataConnectionStateChanged(int state, int networkType) {
            type = CellularMapping.type(networkType, 0);
            changed();
        }

        int status() {
            if (service.getState() == ServiceState.STATE_IN_SERVICE || type != 0) return STATUS_CONNECTED;
            return service.getState() == ServiceState.STATE_POWER_OFF ? STATUS_NONE : STATUS_NO_SERVICE;
        }
    }

    private CellularLink(Context app) {
        this.app = app;
        telephony = app.getSystemService(TelephonyManager.class);
        subscriptions = app.getSystemService(SubscriptionManager.class);
        connectivity = app.getSystemService(ConnectivityManager.class);
        connectivity.registerDefaultNetworkCallback(networkCallback, main);
        subscriptions.addOnSubscriptionsChangedListener(subscriptionListener);
    }

    static boolean supported(Context c) {
        return Device.current(c) == Device.PHONE
                && c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_TELEPHONY);
    }

    static boolean optedIn(Context c) {
        return supported(c) && c.getSharedPreferences("panel", Context.MODE_PRIVATE).getBoolean(KEY, false);
    }

    static boolean granted(Context c) {
        return c.checkSelfPermission(Manifest.permission.READ_PHONE_STATE) == PackageManager.PERMISSION_GRANTED;
    }

    static void toggle(Activity a, boolean on) {
        if (on && !granted(a)) {
            a.requestPermissions(new String[] {Manifest.permission.READ_PHONE_STATE}, REQUEST);
            return;
        }
        a.getSharedPreferences("panel", Context.MODE_PRIVATE).edit().putBoolean(KEY, on).apply();
        if (!on) {
            stop();
            clear(a);
        }
    }

    static void start(Context c) {
        if (running != null || !optedIn(c)) return;
        if (granted(c)) running = new CellularLink(c.getApplicationContext());
        else clear(c);
    }

    static void stop() {
        if (running == null) return;
        running.connectivity.unregisterNetworkCallback(running.networkCallback);
        running.subscriptions.removeOnSubscriptionsChangedListener(running.subscriptionListener);
        running.drop(running.sims);
        running = null;
    }

    private static void clear(Context c) {
        BatteryLink.post(c, record().array());
    }

    private static ByteBuffer record() {
        return ByteBuffer.allocate(4 + SIMS * (3 + CellularMapping.CARRIER_BYTES))
                .order(ByteOrder.LITTLE_ENDIAN).putInt(MAGIC);
    }

    private void readSims() {
        if (running != this) return;
        List<Sim> before = sims == null ? new ArrayList<>() : sims;
        sims = new ArrayList<>();
        List<SubscriptionInfo> active = subscriptions.getActiveSubscriptionInfoList();
        for (int i = 0; active != null && i < active.size() && i < SIMS; i++) {
            SubscriptionInfo info = active.get(i);
            Sim sim = null;
            for (Sim s : before) if (s.id == info.getSubscriptionId()) sim = s;
            if (sim == null) sim = new Sim(info.getSubscriptionId());
            CharSequence carrier = info.getCarrierName();
            sim.carrier = carrier == null ? "" : carrier.toString();
            sims.add(sim);
        }
        before.removeAll(sims);
        drop(before);
        changed();
    }

    private void drop(List<Sim> gone) {
        if (gone != null) for (Sim s : gone) s.manager.listen(s, PhoneStateListener.LISTEN_NONE);
    }

    private void changed() {
        main.removeCallbacks(publish);
        main.postDelayed(publish, SETTLE_MS);
    }

    private void publish() {
        if (running != this || sims == null) return;
        ByteBuffer b = record();
        int data = mobileData ? SubscriptionManager.getDefaultDataSubscriptionId() : -1;
        for (Sim sim : sims) {
            if (sim.service == null) return;
            int status = sim.status();
            if (status == STATUS_NONE) continue;
            b.put((byte) status).put((byte) sim.bars).put((byte) (sim.id == data ? sim.type : 0));
            b.put(CellularMapping.carrier(sim.carrier));
        }
        BatteryLink.post(app, b.array());
    }
}
