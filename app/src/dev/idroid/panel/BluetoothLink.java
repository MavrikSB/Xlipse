// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Build;
import android.os.Process;
import android.util.Log;
import java.io.File;
import java.io.IOException;

final class BluetoothLink {
  private static final String[] PERMISSIONS = {
      "android.permission.BLUETOOTH_SCAN", "android.permission.BLUETOOTH_CONNECT"};
  private static LocalServerSocket server;

  static boolean available(Context c) {
    return Build.VERSION.SDK_INT >= 31
        && c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_BLUETOOTH_LE);
  }

  static boolean enabled(Context c) {
    return available(c) && CarPlayPhone.read(Kernel.home(c)) != null;
  }

  static void configure(Context c, ProcessBuilder kernel) {
    File home = kernel.directory();
    if (c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_WIFI)) {
      WlanLink.start(c.getApplicationContext(), home);
      kernel.environment().put("IDROID_WIFI", "1");
    }
    String address = CarPlayPhone.read(home);
    if (address == null) return;
    kernel.environment().put("IDROID_PAIRED_PHONE", address);
    kernel.environment().put("IDROID_IAP_IN", "1");
    kernel.environment().put("IDROID_CARPLAY_DISPLAY_UUID", "b7e6c5a0-1111-4000-8000-000000000001");
  }

  static synchronized void start(Activity activity) {
    boolean usb = Kernel.lines(new java.io.File(Kernel.home(activity),"ikernel.args")).contains("--usb-bluetooth");
    if ((!usb && !enabled(activity)) || server != null)
      return;
    Context c = activity.getApplicationContext();
    try {
      server = new LocalServerSocket("dev.idroid.panel.radio." + Process.myUid());
    } catch (IOException e) {
      Log.w("iDroidBLE", "Cannot start panel radio", e);
      return;
    }
    if (usb) {
      try { UsbRadio.find(c).request(c); }
      catch (IOException | SecurityException e) { Log.w("iDroidBLE","USB adapter unavailable",e); }
    } else if (!allowed(c) && !c.getSharedPreferences("radio", 0).getBoolean("asked", false)) {
      c.getSharedPreferences("radio", 0).edit().putBoolean("asked", true).apply();
      activity.requestPermissions(PERMISSIONS, 4531);
    }
    new Thread(() -> serve(c,usb), "panel-radio").start();
  }

  private static boolean allowed(Context c) {
    for (String p : PERMISSIONS)
      if (c.checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED)
        return false;
    return true;
  }

  private static void serve(Context c, boolean usb) {
    while (!Thread.currentThread().isInterrupted()) {
      try (LocalSocket s = server.accept()) {
        if (s.getPeerCredentials().getUid() != Process.myUid())
          continue;
        if (usb) UsbRadio.find(c).run(s.getInputStream(),s.getOutputStream());
        else if (allowed(c)) new Radio(c).run(s.getInputStream(), s.getOutputStream());
      } catch (InterruptedException e) {
        Thread.currentThread().interrupt();
      } catch (IOException | SecurityException e) {
        Log.w("iDroidBLE", "Panel radio session ended", e);
      }
    }
  }
}
