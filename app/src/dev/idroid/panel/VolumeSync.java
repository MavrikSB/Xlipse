// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

final class VolumeSync {
    private VolumeSync() { }

    static int toStep(float volume, int maxVolume) {
        if (maxVolume <= 0) return 0;
        int step = Math.round(volume * maxVolume);
        if (step < 0) return 0;
        if (step > maxVolume) return maxVolume;
        return step;
    }

    static float quantize(float volume, int maxVolume) {
        if (maxVolume <= 0) return volume;
        return toStep(volume, maxVolume) / (float) maxVolume;
    }

    static boolean hasChanged(float current, float sent, int maxVolume) {
        if (sent < 0) return true;
        if (maxVolume <= 0) return current != sent;
        return Math.abs(current - sent) > 0.55f / maxVolume;
    }
}
