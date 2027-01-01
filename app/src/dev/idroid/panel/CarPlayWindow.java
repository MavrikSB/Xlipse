// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class CarPlayWindow {
    private long until;

    synchronized void renew(long now, long lengthMs) {
        until = now + lengthMs;
    }

    synchronized boolean open(long now) {
        return until != 0 && now < until;
    }

    synchronized void close() {
        until = 0;
    }
}
