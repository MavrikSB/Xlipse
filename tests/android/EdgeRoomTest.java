// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

public final class EdgeRoomTest {
    private static void check(String what, int want, int got) {
        if (want != got) throw new AssertionError(what + ": want " + want + ", got " + got);
    }

    public static void main(String[] args) {
        int dp = 3;

        check("24 dp bar", 24 * dp + 4 * dp, EdgeRoom.top(24 * dp, 4 * dp));
        check("36 dp bar", 36 * dp + 4 * dp, EdgeRoom.top(36 * dp, 4 * dp));
        check("48 dp bar", 48 * dp + 4 * dp, EdgeRoom.top(48 * dp, 4 * dp));
        check("no bar", 0, EdgeRoom.top(0, 4 * dp));
        check("no slop", 24 * dp, EdgeRoom.top(24 * dp, 0));

        check("40 dp zone", 40 * dp, EdgeRoom.bottom(40 * dp, 40 * dp, 16 * dp));
        check("24 dp zone", 24 * dp, EdgeRoom.bottom(24 * dp, 24 * dp, 16 * dp));
        check("system zone where none is mandatory", 32 * dp, EdgeRoom.bottom(0, 32 * dp, 16 * dp));
        check("nothing reported", 16 * dp, EdgeRoom.bottom(0, 0, 16 * dp));
        check("nothing reported, no fallback", 0, EdgeRoom.bottom(0, 0, 0));

        for (int zone = 8 * dp; zone <= 96 * dp; zone += 2) {
            if (EdgeRoom.bottom(zone, 0, 16 * dp) < zone) {
                throw new AssertionError("a " + zone + " px zone is not cleared");
            }
        }

        System.out.println("EdgeRoomTest passed: both strips are the zones the system reports");
    }
}
