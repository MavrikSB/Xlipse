// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.location.LocationManager;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.widget.Toast;

public final class WifiScanPermission {
    private WifiScanPermission() {}
    public static final int REQUEST = 875;

    static boolean granted(android.content.Context c) {
        return c.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED
                && c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_WIFI);
    }

    public static void show(Activity activity) {
        if (activity.isFinishing() || activity.isDestroyed()) return;
        if (activity.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                != PackageManager.PERMISSION_GRANTED) {
            new AlertDialog.Builder(activity).setTitle("Show nearby Wi-Fi in iOS")
                    .setMessage("Android needs precise location to read the Wi-Fi name and nearby networks. Xlipse refreshes scans on demand and keeps them briefly in its private folder for iOS to read.")
                    .setNegativeButton("Cancel", null)
                    .setNeutralButton("App settings", (d, w) -> open(activity, new Intent(
                            Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                            Uri.fromParts("package", activity.getPackageName(), null))))
                    .setPositiveButton("Allow", (d, w) -> activity.requestPermissions(new String[]{
                            Manifest.permission.ACCESS_COARSE_LOCATION,
                            Manifest.permission.ACCESS_FINE_LOCATION}, REQUEST))
                    .show();
            return;
        }
        LocationManager manager = activity.getSystemService(LocationManager.class);
        if (Build.VERSION.SDK_INT >= 28 && manager != null && !manager.isLocationEnabled()) {
            new AlertDialog.Builder(activity).setTitle("Location is off")
                    .setMessage("Turn on Android location to read nearby Wi-Fi.")
                    .setNegativeButton("Cancel", null)
                    .setPositiveButton("Location settings", (d, w) -> open(activity, new Intent(Settings.ACTION_LOCATION_SOURCE_SETTINGS)))
                    .show();
            return;
        }
        Toast.makeText(activity, "Wi-Fi allowed. Restart iOS to show it in iOS.", Toast.LENGTH_SHORT).show();
    }

    static void result(Activity activity) {
        if (activity.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED) show(activity);
        else Toast.makeText(activity, "No precise location permission; nearby networks unavailable", Toast.LENGTH_LONG).show();
    }

    private static void open(Activity activity, Intent intent) {
        try {
            activity.startActivity(intent);
        } catch (android.content.ActivityNotFoundException | SecurityException unavailable) {
            Toast.makeText(activity, "Turn the permission on in Android settings", Toast.LENGTH_LONG).show();
        }
    }
}
