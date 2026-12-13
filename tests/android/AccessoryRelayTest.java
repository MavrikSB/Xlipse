// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.net.Network;
import java.io.*;
import java.net.*;

public final class AccessoryRelayTest {
    public static void main(String[] args) throws Exception {
        Network network = Network.fromNetworkHandle(Long.parseLong(args[0]));
        int index = NetworkInterface.getByName(args[1]).getIndex();
        InetAddress address = InetAddress.getByName("127.0.0.1");
        try (ServerSocket echo = new ServerSocket(0, 1, address);
             AccessoryRelay route = new AccessoryRelay(new File("."), network, index, address, echo.getLocalPort())) {
            echo.setSoTimeout(9000);
            System.out.println("REGISTERED");
            try (Socket stream = echo.accept()) {
                stream.setSoTimeout(4000);
                int n = new DataInputStream(stream.getInputStream()).readInt();
                new DataOutputStream(stream.getOutputStream()).writeInt(n + 1);
                stream.shutdownOutput();
                if (stream.getInputStream().read() != -1) throw new AssertionError();
            }
        }
        System.out.println("WITHDRAWN");
    }
}
