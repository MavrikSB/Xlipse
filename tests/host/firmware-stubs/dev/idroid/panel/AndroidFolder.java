// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

class AndroidFolder {
    static Runnable before = () -> { };
    static void stop(Device device) { before.run(); }
}
