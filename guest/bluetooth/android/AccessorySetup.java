// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;

public final class AccessorySetup extends Activity {
    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.VERTICAL);
        actions.setGravity(Gravity.CENTER);
        Button scan = new Button(this);
        scan.setText("iOS Wi-Fi 扫描权限");
        scan.setOnClickListener(v -> WifiScanPermission.show(this));
        actions.addView(scan);
        if (Build.VERSION.SDK_INT >= 34) {
            Button button = new Button(this);
            button.setText("车机 Wi-Fi");
            button.setOnClickListener(v -> AccessorySession.show(this));
            actions.addView(button);
        }
        setContentView(actions);
    }

    @Override public void onRequestPermissionsResult(int code, String[] names, int[] results) {
        super.onRequestPermissionsResult(code, names, results);
        if (code == WifiScanPermission.REQUEST) {
            WifiScanPermission.result(this);
            if (checkSelfPermission(android.Manifest.permission.ACCESS_FINE_LOCATION) == 0
                    && checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT) == 0)
                startForegroundService(new android.content.Intent(this, BleService.class).setAction("wifi"));
        }
        if (code == 874 && results.length == 1 && results[0] == 0) AccessorySession.requestHotspot(this);
    }
}
