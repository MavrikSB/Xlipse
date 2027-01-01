// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.function.BooleanSupplier;

final class FileWrites {
    private final Map<String, Integer> writers = new HashMap<>();
    private final Set<String> placeholders = new HashSet<>();

    synchronized void opened(String key) {
        if (key == null) return;
        Integer count = writers.get(key);
        writers.put(key, count == null ? 1 : count + 1);
    }

    synchronized void closed(String key) {
        release(key, true);
    }

    synchronized void failed(String key) {
        release(key, false);
    }

    private void release(String key, boolean saved) {
        if (key == null) return;
        Integer count = writers.get(key);
        if (count == null) return;
        if (count > 1) writers.put(key, count - 1);
        else {
            writers.remove(key);
            if (saved) placeholders.remove(key);
        }
    }

    synchronized void made(String key) {
        if (key != null) placeholders.add(key);
    }

    synchronized boolean writing(String key) {
        return key != null && writers.containsKey(key);
    }

    synchronized boolean placeholder(String key) {
        return key != null && placeholders.contains(key);
    }

    private static final int S_IFMT = 0170000, S_IFREG = 0100000;

    static boolean ownFile(int mode) {
        return (mode & S_IFMT) == S_IFREG;
    }

    synchronized boolean deleted(String key, BooleanSupplier unlink) {
        boolean gone = unlink.getAsBoolean();
        if (gone && key != null) placeholders.remove(key);
        return gone;
    }
}
