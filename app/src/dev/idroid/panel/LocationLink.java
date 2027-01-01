// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.Manifest;
import android.app.Activity;
import android.content.Context;
import android.content.pm.PackageManager;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.location.LocationRequest;
import android.os.Build;
import android.os.Bundle;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class LocationLink {
    private static final String TAG = "iDroid";
    static final int MAGIC = 0x434c4449;
    static final int REQUEST = 41;
    private static final long INTERVAL_MS = 1000;
    private static final long HIGH_ACCURACY_HOLD_NS = 3_000_000_000L;
    private static final float HIGH_ACCURACY_MAX_M = 25f;
    private static final float COARSE_REJECT_MIN_M = 60f;
    private static final String ASKED = "location-asked";
    private static final String WIFI_ASKED = "wifi-location-asked";

    static final int DEMAND_OFF = 0;
    static final int DEMAND_BALANCED = 1;
    static final int DEMAND_HIGH = 2;

    private static Context activeApp;
    private static LocationListener listener;
    private static boolean foreground;
    private static int demandLevel;
    private static PanelLink demandOwner;
    private static boolean carPlayNavActive;
    private static boolean highAccuracyActive;
    private static long lastPreciseFixNs;
    private static java.lang.ref.WeakReference<Context> owner;

    private LocationLink() {}

    static long clampFixTimeNs(long fixTimeNs, long nowNs) {
        return (nowNs > 0 && fixTimeNs > nowNs) ? nowNs : fixTimeNs;
    }

    static boolean isValidAccuracy(boolean hasAccuracy, float accuracyM) {
        return hasAccuracy && Float.isFinite(accuracyM) && accuracyM > 0f;
    }

    static float filterAltitude(boolean hasAltitude, double altitudeM) {
        if (!hasAltitude || !Double.isFinite(altitudeM)) return Float.NaN;
        float f = (float) altitudeM;
        return Float.isFinite(f) ? f : Float.NaN;
    }

    static float filterVerticalAccuracy(boolean hasVerticalAccuracy, float verticalAccuracyM) {
        return (hasVerticalAccuracy && Float.isFinite(verticalAccuracyM) && verticalAccuracyM >= 0f)
                ? verticalAccuracyM : -1f;
    }

    static boolean shouldAcceptFix(boolean hasAccuracy, float accuracyM, long fixTimeNs, long lastHighAccNs) {
        if (lastHighAccNs <= 0 || fixTimeNs <= 0) return true;
        if (fixTimeNs < lastHighAccNs) return false;
        if (fixTimeNs - lastHighAccNs > HIGH_ACCURACY_HOLD_NS) return true;
        return isValidAccuracy(hasAccuracy, accuracyM) && accuracyM <= COARSE_REJECT_MIN_M;
    }

    private static boolean carPlayNavigationActive(Context c) {
        return Device.current(c) == Device.PHONE && CarPlay.route() != null;
    }

    static void ask(Activity a) {
        if (granted(a)) return;
        android.content.SharedPreferences prefs = a.getSharedPreferences("panel", Context.MODE_PRIVATE);
        if (prefs.getBoolean(ASKED, false)) return;
        prefs.edit().putBoolean(ASKED, true).apply();
        a.requestPermissions(new String[] {Manifest.permission.ACCESS_FINE_LOCATION,
                Manifest.permission.ACCESS_COARSE_LOCATION}, REQUEST);
    }

    static void askWifi(Activity a) {
        if (a.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED)
            return;
        android.content.SharedPreferences prefs = a.getSharedPreferences("panel", Context.MODE_PRIVATE);
        if (prefs.getBoolean(WIFI_ASKED, false)) return;
        prefs.edit().putBoolean(WIFI_ASKED, true).apply();
        a.requestPermissions(new String[] {Manifest.permission.ACCESS_FINE_LOCATION,
                Manifest.permission.ACCESS_COARSE_LOCATION}, REQUEST);
    }

    static boolean granted(Context c) {
        return c.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED
                || c.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    static synchronized void start(Context c) {
        owner = new java.lang.ref.WeakReference<>(c);
        activeApp = c.getApplicationContext();
        foreground = true;
        reconcileLocked(true, null);
    }

    static synchronized void attach(Context c, PanelLink owner) {
        if (owner.stopped() || demandOwner == owner) return;
        if (c != null && activeApp == null) activeApp = c.getApplicationContext();
        demandOwner = owner;
        if (demandLevel != DEMAND_OFF) {
            demandLevel = DEMAND_OFF;
            reconcileLocked(true, null);
        }
    }

    static synchronized void setDemand(Context c, PanelLink owner, int level) {
        if (owner != demandOwner || (level > DEMAND_OFF && owner.stopped())) return;
        if (c != null && activeApp == null) activeApp = c.getApplicationContext();
        int clamped = level <= 0 ? DEMAND_OFF : (level >= DEMAND_HIGH ? DEMAND_HIGH : DEMAND_BALANCED);
        if (demandLevel == clamped) return;
        demandLevel = clamped;
        reconcileLocked(true, null);
    }

    private static void reconcileLocked(boolean resetFilter, Location fix) {
        if (activeApp == null) return;
        boolean carPlayNav = carPlayNavigationActive(activeApp);
        boolean want = foreground && (demandLevel != DEMAND_OFF || carPlayNav) && granted(activeApp);
        if (!want) {
            removeUpdatesLocked(activeApp, true);
            return;
        }
        if (fix != null) sendLocked(activeApp, fix);
        boolean wantHigh = carPlayNav || demandLevel >= DEMAND_HIGH;
        if (listener == null) {
            startInternal(activeApp, carPlayNav, wantHigh, resetFilter);
        } else if (carPlayNav != carPlayNavActive || wantHigh != highAccuracyActive) {
            removeUpdatesLocked(activeApp, false);
            startInternal(activeApp, carPlayNav, wantHigh, false);
        }
    }

    private static void removeUpdatesLocked(Context app, boolean resetFilter) {
        if (listener == null) return;
        LocationManager lm = app.getSystemService(LocationManager.class);
        if (lm != null) lm.removeUpdates(listener);
        listener = null;
        carPlayNavActive = false;
        highAccuracyActive = false;
        if (resetFilter) lastPreciseFixNs = 0;
    }

    private static void startInternal(Context c, boolean carPlayNav, boolean highAccuracy, boolean resetFilter) {
        if (listener != null || !granted(c)) return;
        Context app = c.getApplicationContext();
        LocationManager lm = app.getSystemService(LocationManager.class);
        if (lm == null) return;
        if (resetFilter) lastPreciseFixNs = 0;
        LocationListener l = new LocationListener() {
            @Override
            public void onLocationChanged(Location loc) {
                onFix(this, loc);
            }

            @Override
            public void onStatusChanged(String provider, int status, Bundle extras) {}

            @Override
            public void onProviderEnabled(String provider) {}

            @Override
            public void onProviderDisabled(String provider) {}
        };
        boolean fine = c.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED;
        boolean hasFused = Build.VERSION.SDK_INT >= 31 && lm.hasProvider(LocationManager.FUSED_PROVIDER);
        java.util.List<String> available = lm.getAllProviders();
        boolean any = false;
        Location best = null;
        boolean fusedOk = false;
        String[][] passes = carPlayNav
                ? new String[][] {
                    hasFused
                            ? (fine
                                    ? new String[] {LocationManager.GPS_PROVIDER, LocationManager.FUSED_PROVIDER}
                                    : new String[] {LocationManager.FUSED_PROVIDER})
                            : LocationProviders.direct(fine, Build.VERSION.SDK_INT),
                    hasFused
                            ? (fine
                                    ? new String[] {LocationManager.NETWORK_PROVIDER}
                                    : LocationProviders.direct(false, Build.VERSION.SDK_INT))
                            : new String[0],
                }
                : new String[][] {
                    LocationProviders.primary(hasFused, fine, Build.VERSION.SDK_INT),
                    LocationProviders.fallback(hasFused, fine, Build.VERSION.SDK_INT),
                };
        for (int pass = 0; pass < passes.length; pass++) {
            String[] providers = passes[pass];
            boolean runCarPlayFallback = pass > 0 && carPlayNav && hasFused && fine && !fusedOk;
            if ((any && !runCarPlayFallback) || providers.length == 0) continue;
            for (String p : providers) {
                if (available == null || !available.contains(p)) continue;
                try {
                    if (Build.VERSION.SDK_INT >= 31) {
                        int quality = (highAccuracy && fine)
                                ? LocationRequest.QUALITY_HIGH_ACCURACY
                                : LocationRequest.QUALITY_BALANCED_POWER_ACCURACY;
                        LocationRequest req = new LocationRequest.Builder(INTERVAL_MS)
                                .setMinUpdateIntervalMillis(INTERVAL_MS)
                                .setQuality(quality)
                                .build();
                        lm.requestLocationUpdates(p, req, app.getMainExecutor(), l);
                    } else {
                        lm.requestLocationUpdates(p, INTERVAL_MS, 0f, l, Looper.getMainLooper());
                    }
                    any = true;
                    if (LocationManager.FUSED_PROVIDER.equals(p)) fusedOk = true;
                    if (resetFilter) {
                        Location known = lm.getLastKnownLocation(p);
                        if (known != null && (best == null || known.getElapsedRealtimeNanos() > best.getElapsedRealtimeNanos()))
                            best = known;
                    }
                } catch (SecurityException | IllegalArgumentException e) {
                    Log.w(TAG, "no location updates from " + p, e);
                }
            }
        }
        if (best != null) sendLocked(app, best);
        if (any) {
            activeApp = app;
            listener = l;
            carPlayNavActive = carPlayNav;
            highAccuracyActive = highAccuracy;
        }
    }

    static synchronized void onCarPlayRouteChanged() {
        reconcileLocked(false, null);
    }

    private static synchronized void onFix(LocationListener current, Location loc) {
        if (listener == current) reconcileLocked(false, loc);
    }

    static synchronized void stopFor(Context c) {
        Context o = owner == null ? null : owner.get();
        if (o != null && o != c) return;
        stop(c);
    }

    static synchronized void stop(Context c) {
        owner = null;
        foreground = false;
        Context app = activeApp != null ? activeApp : (c != null ? c.getApplicationContext() : null);
        if (app != null) removeUpdatesLocked(app, true);
    }

    private static void sendLocked(Context app, Location loc) {
        if (loc == null) return;
        long fixNs = clampFixTimeNs(loc.getElapsedRealtimeNanos(), SystemClock.elapsedRealtimeNanos());
        boolean rawHasAcc = loc.hasAccuracy();
        float rawAcc = rawHasAcc ? loc.getAccuracy() : 0f;
        boolean hasAcc = isValidAccuracy(rawHasAcc, rawAcc);
        float acc = hasAcc ? rawAcc : 65f;
        if (!shouldAcceptFix(hasAcc, acc, fixNs, lastPreciseFixNs)) return;
        if (hasAcc && acc <= HIGH_ACCURACY_MAX_M && fixNs > lastPreciseFixNs) {
            lastPreciseFixNs = fixNs;
        }
        ByteBuffer b = ByteBuffer.allocate(48).order(ByteOrder.LITTLE_ENDIAN);
        b.putInt(MAGIC);
        b.putDouble(loc.getLatitude());
        b.putDouble(loc.getLongitude());
        boolean hasAlt = loc.hasAltitude();
        b.putFloat(filterAltitude(hasAlt, hasAlt ? loc.getAltitude() : Double.NaN));
        b.putFloat(acc);
        boolean hasVertAcc = Build.VERSION.SDK_INT >= 26 && loc.hasVerticalAccuracy();
        b.putFloat(filterVerticalAccuracy(hasVertAcc, hasVertAcc ? loc.getVerticalAccuracyMeters() : -1f));
        boolean hasSpeed = loc.hasSpeed();
        float rawSpeed = hasSpeed ? loc.getSpeed() : -1f;
        b.putFloat(MotionAxes.filterSpeed(hasSpeed, rawSpeed));
        b.putFloat(MotionAxes.filterCourse(loc.hasBearing(), loc.hasBearing() ? loc.getBearing() : -1f,
                hasSpeed, rawSpeed));
        b.putLong(fixNs);
        BatteryLink.post(app, b.array());
    }
}
