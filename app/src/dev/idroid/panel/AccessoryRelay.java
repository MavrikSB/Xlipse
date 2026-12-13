// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.net.Network;
import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.*;
import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

final class AccessoryRelay implements Closeable {
    private final Network network;
    private final InetSocketAddress peer;
    private final SecretKeySpec key;
    private final byte[] record = new byte[32];
    private final ServerSocket server;
    private final Set<Socket> active = new HashSet<>();
    private volatile boolean closed;
    private final SecureRandom random = new SecureRandom();

    AccessoryRelay(File home, Network network, int index, InetAddress address, int port) throws IOException {
        byte[] secret = Files.readAllBytes(new File(home, "key").toPath());
        if (secret.length != 64) throw new IOException("Unprovisioned companion");
        key = new SecretKeySpec(secret, "HmacSHA256");
        Arrays.fill(secret, (byte) 0);
        this.network = network;
        if (address instanceof Inet6Address && address.isLinkLocalAddress())
            address = Inet6Address.getByAddress(null, address.getAddress(), index);
        peer = new InetSocketAddress(address, port);
        byte[] ip = address.getAddress();
        server = new ServerSocket(0, 4, InetAddress.getByName(ip.length == 4 ? "127.0.0.1" : "::1"));
        random.nextBytes(record);
        ByteBuffer b = ByteBuffer.wrap(record);
        b.putInt(0x49445232).put((byte) ip.length).put(ip);
        b.position(21);
        b.putShort((short) port).putInt(index).putShort((short) server.getLocalPort());
        try {
            register(record);
            new Thread(this::serve, "car-accessory").start();
        } catch (IOException | RuntimeException ex) {
            server.close();
            throw ex;
        }
    }

    private byte[] mac(int role, byte[] nonce, byte[] data) throws IOException {
        try {
            Mac h = Mac.getInstance("HmacSHA256");
            h.init(key);
            h.update((byte) role);
            h.update(nonce);
            return h.doFinal(data);
        } catch (GeneralSecurityException e) { throw new IOException(e); }
    }

    private static byte[] read(DataInputStream in) throws IOException {
        byte[] bytes = new byte[32];
        in.readFully(bytes);
        return bytes;
    }

    private void register(byte[] route) throws IOException {
        try (Socket s = new Socket()) {
            s.connect(new InetSocketAddress("127.0.0.1", 37852), 800);
            s.setSoTimeout(1200);
            DataInputStream in = new DataInputStream(s.getInputStream());
            byte[] nonce = read(in);
            s.getOutputStream().write(route);
            s.getOutputStream().write(mac(3, nonce, route));
            if (!MessageDigest.isEqual(read(in), mac(4, nonce, route))) throw new IOException("Route refused");
        }
    }

    private void serve() {
        while (!closed) {
            try {
                Socket client = server.accept();
                synchronized (active) {
                    if (closed || active.size() >= 16) { client.close(); continue; }
                    active.add(client);
                }
                new Thread(() -> forward(client), "car-stream").start();
            } catch (IOException e) { break; }
        }
    }

    private void forward(Socket client) {
        Socket target = null;
        try (Socket local = client) {
            client.setSoTimeout(1800);
            DataInputStream in = new DataInputStream(client.getInputStream());
            OutputStream out = client.getOutputStream();
            byte[] first = read(in), second = new byte[32];
            random.nextBytes(second);
            out.write(second);
            out.write(mac(5, first, record));
            if (!MessageDigest.isEqual(read(in), mac(6, first, second)) || closed) return;
            target = network.getSocketFactory().createSocket();
            synchronized (active) {
                if (closed) return;
                active.add(target);
            }
            target.connect(peer, 2400);
            target.setTcpNoDelay(true);
            client.setSoTimeout(0);
            out.write(1);
            final Socket remote = target;
            Thread upstream = new Thread(() -> copy(local, remote), "car-out");
            upstream.start();
            copy(remote, local);
            upstream.join();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } catch (IOException | RuntimeException ignored) {
        } finally {
            if (target != null) try { target.close(); } catch (IOException ignored) {}
            synchronized (active) { active.remove(client); active.remove(target); }
        }
    }

    private static void copy(Socket src, Socket dst) {
        try {
            InputStream in = src.getInputStream();
            OutputStream out = dst.getOutputStream();
            byte[] buffer = new byte[32768];
            int n;
            while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
            dst.shutdownOutput();
        } catch (IOException e) {
            try { dst.close(); } catch (IOException ignored) {}
            try { src.close(); } catch (IOException ignored) {}
        }
    }

    @Override public void close() {
        if (closed) return;
        closed = true;
        try { server.close(); } catch (IOException ignored) {}
        synchronized (active) {
            for (Socket socket : active) try { socket.close(); } catch (IOException ignored) {}
        }
        byte[] retired = record.clone();
        Arrays.fill(retired, 23, 29, (byte) 0);
        try { register(retired); } catch (IOException ignored) {}
    }
}
