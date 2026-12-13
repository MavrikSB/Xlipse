// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.widget.Toast;

public final class BleSetup extends Activity {
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        if (state == null && getIntent().getBooleanExtra("usb",false)) {
            try { UsbRadio.find(this).request(this); }
            catch (java.io.IOException | SecurityException e) {
                Toast.makeText(this, "未找到可用的 USB 蓝牙控制器", Toast.LENGTH_LONG).show();
            }
        }
        if (state == null) requestPermissions(new String[]{
                "android.permission.BLUETOOTH_SCAN", "android.permission.BLUETOOTH_CONNECT"}, 1);
    }

    @Override public void onRequestPermissionsResult(int request, String[] names, int[] results) {
        if (results.length == 2 && results[0] == 0 && results[1] == 0) {
            startForegroundService(new Intent(this, BleService.class));
        } else {
            Toast.makeText(this, "请允许访问附近的设备", Toast.LENGTH_LONG).show();
        }
        finish();
    }
}
