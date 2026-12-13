// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.net.Network;
import java.io.File;
import java.net.InetAddress;
import java.net.NetworkInterface;

public final class AccessoryRouteTest {
    private static void check(String state, String iface) throws Exception {
        int code = new ProcessBuilder("./route-test", state, iface).inheritIO().start().waitFor();
        if (code != 0) throw new AssertionError("route-test " + code);
    }

    public static void main(String[] args) throws Exception {
        Network network = Network.fromNetworkHandle(Long.parseLong(args[0]));
        int index = NetworkInterface.getByName(args[1]).getIndex();
        java.lang.reflect.Constructor<AccessoryRoute> ctor = AccessoryRoute.class.getDeclaredConstructor(
                File.class, Network.class, int.class, InetAddress.class, int.class);
        ctor.setAccessible(true);
        try (AccessoryRoute route = ctor.newInstance(new File("."), network, index,
                InetAddress.getByName("192.0.2.1"), 7000)) {
            check("1", args[1]);
        }
        check("0", args[1]);
    }
}
