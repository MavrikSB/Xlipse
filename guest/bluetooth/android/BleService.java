// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.*;
import android.bluetooth.*;
import android.bluetooth.le.ScanResult;
import android.content.Intent;
import android.os.*;
import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicBoolean;

public final class BleService extends Service {
    private final Handler main = new Handler(Looper.getMainLooper());
    private final BluetoothScan scan = new BluetoothScan();
    private final Map<String,BluetoothDevice> seen = new ConcurrentHashMap<>();
    private volatile ServerSocket server;
    private volatile Socket client;
    private volatile boolean stopped;
    private final AtomicBoolean wifiRefresh = new AtomicBoolean(true);
    private volatile BluetoothGatt link;
    private volatile String status = "未连接";

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int id) {
        if (intent == null) return START_STICKY;
        if ("wifi".equals(intent.getAction())) {
            updateNotification();
            wifiRefresh.set(true);
        }
        if ("stop".equals(intent.getAction())) {
            stopSelf();
            return START_NOT_STICKY;
        }
        return START_STICKY;
    }

    @Override public void onCreate() {
        super.onCreate();
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel("ble", "iDroid BLE", NotificationManager.IMPORTANCE_LOW));
        updateNotification();
        new Thread(this::serve, "ble-bridge").start();
        new Thread(this::publishWifi, "wifi-state").start();
    }

    private void updateNotification() {
        PendingIntent stop = PendingIntent.getService(this, 0,
                new Intent(this, BleService.class).setAction("stop"), PendingIntent.FLAG_IMMUTABLE);
        boolean scan = checkSelfPermission(android.Manifest.permission.ACCESS_FINE_LOCATION)
                == android.content.pm.PackageManager.PERMISSION_GRANTED;
        int type = android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE;
        if (scan) type |= android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION;
        startForeground(1, new Notification.Builder(this, "ble")
                .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
                .setContentTitle(scan ? "iDroid BLE + Wi-Fi" : "iDroid BLE")
                .addAction(0, "停止", stop).build(), type);
    }

    private void publishWifi() {
        try {
            byte[] key = Files.readAllBytes(new File(getFilesDir(), "key").toPath());
            if (key.length != 64) return;
            javax.crypto.Mac mac = javax.crypto.Mac.getInstance("HmacSHA256");
            mac.init(new javax.crypto.spec.SecretKeySpec(key, "HmacSHA256"));
            Arrays.fill(key, (byte) 0);
            java.security.SecureRandom random = new java.security.SecureRandom();
            int attempts = 0;
            while (!stopped) {
                try (Socket socket = new Socket()) {
                    socket.connect(new InetSocketAddress("127.0.0.1", 37852), 750);
                    socket.setSoTimeout(1000);
                    DataInputStream in = new DataInputStream(socket.getInputStream());
                    OutputStream out = socket.getOutputStream();
                    byte[] nonce = new byte[32], hello = new byte[32], proof = new byte[32];
                    random.nextBytes(hello);
                    WifiScanSnapshot.Snapshot rows = WifiScanSnapshot.readWithRsn(this);
                    byte[] scan = rows.records;
                    hello[4] = (byte) (scan.length / 64);
                    System.arraycopy("WRQ3".getBytes(StandardCharsets.US_ASCII), 0, hello, 0, 4);
                    in.readFully(nonce);
                    mac.update((byte) 7);
                    mac.update(nonce);
                    out.write(hello);
                    out.write(mac.doFinal(hello));
                    in.readFully(proof);
                    mac.update((byte) 8);
                    mac.update(nonce);
                    if (java.security.MessageDigest.isEqual(proof, mac.doFinal(hello))) {
                        byte[] data = Arrays.copyOf(WifiSnapshot.read(this), 64 + 2 * scan.length);
                        try {
                            android.net.wifi.WifiManager wifi = getSystemService(android.net.wifi.WifiManager.class);
                            if (wifi != null) data[60] = (byte) (wifi.isWifiEnabled() ? 1 : 2);
                        } catch (SecurityException unavailable) {
                        }
                        System.arraycopy(scan, 0, data, 64, scan.length);
                        for (int i = 0; i < rows.rsn.length; i++) {
                            byte[] ie = rows.rsn[i];
                            if (ie.length <= 64)
                                System.arraycopy(ie, 0, data, 64 + scan.length + i * 64, ie.length);
                        }
                        byte[] chain = proof;
                        for (int i = 0; i < data.length; i += 32) {
                            mac.update((byte) (9 + i / 32));
                            mac.update(chain);
                            mac.update(data, i, 32);
                            chain = mac.doFinal();
                        }
                        out.write(data);
                        out.write(chain);
                        boolean requested = wifiRefresh.getAndSet(false)
                                || (nonce[0] == 'S' && nonce[1] == 'C' && nonce[2] == 'N' && nonce[3] == '1');
                        if (requested && !stopped) WifiScanSnapshot.refreshIfStale(this, scan);
                        attempts = 12;
                    }
                } catch (IOException unavailable) {
                    mac.reset();
                }
                Thread.sleep(attempts++ < 12 ? 400 : 5000);
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } catch (IOException | java.security.GeneralSecurityException unavailable) {
        }
    }

    private void serve() {
        try (ServerSocket listener = new ServerSocket(37851, 4, InetAddress.getByName("127.0.0.1"))) {
            server = listener;
            String key = new String(Files.readAllBytes(new File(getFilesDir(), "key").toPath()),
                    StandardCharsets.US_ASCII).trim();
            if (key.length() != 64) throw new IOException("invalid key");
            while (!stopped) {
                try (Socket socket = listener.accept()) {
                    client = socket;
                    socket.setSoTimeout(2500);
                    handle(socket.getInputStream(), socket.getOutputStream(), key);
                } catch (IOException e) {
                    if (listener.isClosed()) break;
                } finally { client = null; }
            }
        } catch (Exception e) {
            if (!stopped) android.util.Log.e("iDroidBLE", "Bridge stopped", e);
        } finally { stopSelf(); }
    }

    private void handle(InputStream input, OutputStream output, String key)
            throws IOException, InterruptedException {
        int first = input.read();
        if (first < 0) return;
        if (first == 1) {
            DataInputStream in = new DataInputStream(input);
            byte[] nonces = new byte[64], proof = new byte[32];
            new java.security.SecureRandom().nextBytes(nonces);
            in.readFully(nonces, 0, 32);
            try {
                javax.crypto.Mac mac = javax.crypto.Mac.getInstance("HmacSHA256");
                mac.init(new javax.crypto.spec.SecretKeySpec(key.getBytes(StandardCharsets.US_ASCII), "HmacSHA256"));
                mac.update((byte)1);
                output.write(nonces, 32, 32);
                output.write(mac.doFinal(nonces));
                output.flush();
                in.readFully(proof);
                mac.update((byte)2);
                if (!java.security.MessageDigest.isEqual(proof, mac.doFinal(nonces))) return;
            } catch (java.security.GeneralSecurityException e) {
                throw new IOException(e);
            }
        }
        byte[] request = new byte[128];
        int n = 0;
        if (first != 1) request[n++] = (byte)first;
        while (n < request.length) {
            int b = input.read();
            if (b < 0 || b == 10) break;
            request[n++] = (byte)b;
        }
        String line = new String(request, 0, n, StandardCharsets.US_ASCII);
        if (first != 1 && !line.startsWith(key + " ")) return;
        PrintWriter out = new PrintWriter(new OutputStreamWriter(
                output, StandardCharsets.UTF_8), true);
        String command = first == 1 ? line : line.substring(65);
        if (first == 1 && command.equals("usb-hci")) {
            client.setSoTimeout(0);
            UsbRadio.find(this).run(input,output);
        } else if (first == 1 && command.equals("radio")) {
            client.setSoTimeout(0);
            new Radio(this).run(input, output);
        } else if (command.equals("scan")) discover(out);
        else if (command.equals("status")) out.println(status);
        else if (command.equals("close")) {
            main.post(this::disconnect);
            out.println("已断开");
        } else if (command.startsWith("connect ")) {
            BluetoothDevice device = seen.get(command.substring(8));
            if (device == null) out.println("请重新扫描");
            else {
                status = "连接中";
                main.post(() -> connect(device));
                out.println(status);
            }
        }
    }

    private void discover(PrintWriter out) throws InterruptedException {
        seen.clear();
        Map<String,String> names = new ConcurrentHashMap<>();
        String[] error = new String[1];
        CountDownLatch done = new CountDownLatch(1);
        main.post(() -> {
            if (stopped) return;
            scan.start(this, new BluetoothScan.Listener() {
                public void report(ScanResult result) {
                    String name = result.getScanRecord().getDeviceName();
                    String address = result.getDevice().getAddress();
                    List<ParcelUuid> services = result.getScanRecord().getServiceUuids();
                    if ((name == null || name.isEmpty()) && services != null && !services.isEmpty())
                        name = "BLE · " + services.get(0).toString().substring(0, 8);
                    if (name == null || name.isEmpty() || !result.isConnectable()) return;
                    if (seen.size() >= 128) return;
                    seen.put(address, result.getDevice());
                    names.put(address, name.replaceAll("[\\p{Cntrl}]", " "));
                }
                public void failed(int code) {
                    error[0] = code == BluetoothScan.OFF ? "请打开安卓蓝牙" :
                            code == BluetoothScan.DENIED ? "请允许访问附近的设备" : "扫描失败 " + code;
                    done.countDown();
                }
            });
        });
        try {
            if (done.await(7, TimeUnit.SECONDS)) out.println("!" + error[0]);
            else names.forEach((address, name) -> out.println(address + " " + name));
        } finally { main.post(scan::close); }
    }

    private void disconnect() {
        BluetoothGatt old = link;
        link = null;
        if (old != null) old.close();
        status = "未连接";
    }

    private void connect(BluetoothDevice device) {
        if (stopped) return;
        disconnect();
        status = "连接中";
        try {
            link = device.connectGatt(this, false, new BluetoothGattCallback() {
                @Override public void onConnectionStateChange(BluetoothGatt g, int code, int state) {
                    main.post(() -> {
                        if (g != link) return;
                        if (code == 0 && state == BluetoothProfile.STATE_CONNECTED) {
                            try {
                                if (g.discoverServices()) return;
                            } catch (SecurityException ignored) {}
                        }
                        disconnect();
                        status = "连接已结束 " + code;
                    });
                }
                @Override public void onServicesDiscovered(BluetoothGatt g, int code) {
                    main.post(() -> {
                        if (g != link) return;
                        if (code == 0) status = "已连接 · " + g.getServices().size() + " 项 GATT 服务";
                        else {
                            disconnect();
                            status = "服务发现失败 " + code;
                        }
                    });
                }
            }, BluetoothDevice.TRANSPORT_LE);
            BluetoothGatt pending = link;
            if (pending == null) status = "无法连接";
            else main.postDelayed(() -> {
                if (link == pending && "连接中".equals(status)) {
                    disconnect();
                    status = "连接超时";
                }
            }, 25000);
        } catch (SecurityException e) { status = "缺少蓝牙权限"; }
    }

    @Override public void onDestroy() {
        stopped = true;
        scan.close();
        disconnect();
        try { if (server != null) server.close(); } catch (IOException ignored) {}
        try { if (client != null) client.close(); } catch (IOException ignored) {}
        super.onDestroy();
    }
}
