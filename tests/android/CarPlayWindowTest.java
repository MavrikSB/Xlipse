// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

public final class CarPlayWindowTest {
    private static final long WINDOW_MS = 45_000;
    private static final long ASK_MS = 5_400;

    private static void check(boolean ok) {
        if (!ok) throw new AssertionError();
    }

    public static void main(String[] args) {
        CarPlayWindow window = new CarPlayWindow();
        check(!window.open(0));

        window.renew(1_000, WINDOW_MS);
        check(window.open(1_000));
        check(window.open(1_000 + WINDOW_MS - 1));
        check(!window.open(1_000 + WINDOW_MS));

        window.close();
        window.renew(10_000, WINDOW_MS);
        long now = 10_000;
        for (int i = 0; i < 111; ++i) {
            now += ASK_MS;
            check(window.open(now));
            window.renew(now, WINDOW_MS);
        }
        check(window.open(now + WINDOW_MS - 1));
        check(!window.open(now + WINDOW_MS));

        window.close();
        check(!window.open(now + 1));

        window.renew(now + 2, WINDOW_MS);
        check(window.open(now + 2));
    }
}
