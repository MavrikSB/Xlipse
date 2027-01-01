// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class TorchLinkState {
    static final int STATUS_MAGIC = 0x53544449;
    static final int FLAG_AVAILABLE = 1 << 0;
    static final int FLAG_ON = 1 << 1;
    static final int FLAG_HAS_FLASH = 1 << 2;
    static final int FLAG_KNOWN = 1 << 3;

    static final int RELEASE_NOOP = 0;
    static final int RELEASE_OFF_NO_CB = 1;
    static final int RELEASE_OFF_EXPECT_CB = 2;

    private boolean hardwareKnown;
    private boolean hasFlash;
    private int maxStrength;
    private boolean available;
    private boolean on;
    private int strength;
    private boolean ownedOn;
    private boolean plannedOn;
    private boolean pendingOff;
    private int pendingLocalOffs;
    private long ownershipEpoch;
    private boolean cameraReady;
    private boolean cameraOn;
    private boolean cameraDesiredOn;
    private boolean cameraDesiredFromStandalone;
    private boolean cameraProvisional;
    private boolean cameraProvisionalOff;
    private boolean pendingRestartOn;
    private long settledEpoch;

    static int levelToStrength(float level, int maxStrength) {
        if (maxStrength <= 1) return 1;
        float clamped = Math.max(0.0f, Math.min(1.0f, level));
        return Math.max(1, Math.min(maxStrength, Math.round(clamped * maxStrength)));
    }

    static float strengthToLevel(boolean on, int strength, int maxStrength) {
        if (!on || maxStrength <= 0) return 0.0f;
        if (maxStrength <= 1) return 1.0f;
        int clamped = Math.max(1, Math.min(maxStrength, strength));
        return (float) clamped / (float) maxStrength;
    }

    void configureHardware(boolean hasFlash, int maxStrength) {
        this.hardwareKnown = true;
        this.hasFlash = hasFlash;
        this.maxStrength = hasFlash ? Math.max(1, maxStrength) : 0;
        available = hasFlash;
        on = false;
        strength = 0;
        ownedOn = false;
        plannedOn = false;
        pendingOff = false;
        pendingLocalOffs = 0;
        ownershipEpoch = 0;
        settledEpoch = 0;
    }

    void setCamera(boolean ready) {
        cameraReady = ready;
        cameraOn = false;
        cameraDesiredOn = false;
        cameraDesiredFromStandalone = false;
        cameraProvisional = false;
        cameraProvisionalOff = false;
        pendingRestartOn = false;
    }

    boolean beginCameraTakeover() {
        boolean carryOn = ownedOn || (cameraReady && cameraDesiredOn) || pendingRestartOn;
        boolean fromStandalone = ownedOn && !(cameraReady && cameraOn) && !pendingRestartOn;
        boolean confirmedOn = ownedOn || (cameraReady && cameraOn);
        cameraReady = true;
        cameraOn = carryOn && confirmedOn;
        cameraDesiredOn = carryOn;
        cameraDesiredFromStandalone = fromStandalone;
        cameraProvisional = true;
        cameraProvisionalOff = false;
        pendingRestartOn = false;
        return carryOn;
    }

    boolean cameraConfigured() {
        if (cameraProvisional) {
            if (pendingOff) revokeInheritedCameraTorch();
            cameraProvisional = false;
            cameraProvisionalOff = false;
            cameraDesiredFromStandalone = false;
            ownedOn = false;
            plannedOn = false;
            pendingOff = false;
            on = false;
            strength = 0;
            ownershipEpoch++;
        }
        return cameraReady && cameraDesiredOn;
    }

    void onCameraTorchRequested(boolean wantOn) {
        cameraDesiredOn = wantOn;
        cameraDesiredFromStandalone = false;
        if (cameraProvisional) cameraProvisionalOff = !wantOn;
    }

    boolean isCurrentCameraRequest(boolean wantOn) {
        return cameraReady && cameraDesiredOn == wantOn;
    }

    private void revokeInheritedCameraTorch() {
        if (!cameraProvisional || !cameraDesiredFromStandalone) return;
        cameraDesiredOn = false;
        cameraDesiredFromStandalone = false;
        cameraOn = false;
    }

    boolean endCamera() {
        boolean releaseStandalone = cameraProvisional && cameraProvisionalOff && ownedOn;
        pendingRestartOn = !(cameraProvisional && ownedOn) && cameraDesiredOn;
        cameraReady = false;
        cameraOn = false;
        cameraDesiredOn = false;
        cameraDesiredFromStandalone = false;
        cameraProvisional = false;
        cameraProvisionalOff = false;
        return releaseStandalone;
    }

    void setCameraOn(boolean on) {
        cameraOn = cameraReady && on;
    }

    boolean isAvailable() {
        return available;
    }

    boolean isOn() {
        return on;
    }

    int strength() {
        return strength;
    }

    boolean isOwnedOn() {
        return ownedOn;
    }

    long onLocalOnSucceeded(int targetStrength) {
        pendingRestartOn = false;
        available = true;
        on = true;
        strength = targetStrength;
        plannedOn = true;
        ownedOn = true;
        pendingOff = false;
        return ++ownershipEpoch;
    }

    boolean beginLocalOff(boolean hasCallbackHandler) {
        pendingRestartOn = false;
        cameraDesiredOn = false;
        cameraDesiredFromStandalone = false;
        ownedOn = false;
        pendingOff = false;
        boolean expectOffCb = hasCallbackHandler && (plannedOn || (on && pendingLocalOffs == 0));
        if (expectOffCb) pendingLocalOffs++;
        plannedOn = false;
        ownershipEpoch++;
        return expectOffCb;
    }

    void finishLocalOff() {
        on = false;
        strength = 0;
    }

    int beginReleaseIfOwned(boolean hasCallbackHandler, boolean hasHardware) {
        pendingRestartOn = false;
        cameraDesiredOn = false;
        cameraDesiredFromStandalone = false;
        boolean shouldTurnOff = ownedOn && hasHardware;
        ownedOn = false;
        pendingOff = false;
        if (!shouldTurnOff) return RELEASE_NOOP;
        boolean expectOffCb = hasCallbackHandler && (plannedOn || (on && pendingLocalOffs == 0));
        if (expectOffCb) pendingLocalOffs++;
        plannedOn = false;
        ownershipEpoch++;
        return expectOffCb ? RELEASE_OFF_EXPECT_CB : RELEASE_OFF_NO_CB;
    }

    void finishReleaseOff() {
        on = false;
        strength = 0;
    }

    void failReleaseOff(boolean rollbackOffCb) {
        if (rollbackOffCb && pendingLocalOffs > 0) pendingLocalOffs--;
    }

    void failLocalOp(boolean cameraUnavailable, boolean rollbackOffCb) {
        if (cameraUnavailable) available = false;
        on = false;
        strength = 0;
        ownedOn = false;
        plannedOn = false;
        pendingOff = false;
        if (rollbackOffCb && pendingLocalOffs > 0) pendingLocalOffs--;
        ownershipEpoch++;
    }

    void onTorchModeUnavailable() {
        if (pendingOff) revokeInheritedCameraTorch();
        cameraProvisional = false;
        cameraProvisionalOff = false;
        cameraDesiredFromStandalone = false;
        available = false;
        on = false;
        strength = 0;
        if (ownedOn) {
            if (settledEpoch == ownershipEpoch) {
                ownedOn = false;
                plannedOn = false;
            } else {
                pendingOff = true;
            }
        } else {
            plannedOn = false;
        }
    }

    boolean onTorchModeChanged(boolean enabled, int curStrength) {
        if (!cameraReady && (enabled || on)) {
            pendingRestartOn = false;
        }
        if (!enabled && pendingLocalOffs > 0 && plannedOn && on) {
            pendingLocalOffs--;
            available = true;
            return false;
        }
        available = true;
        on = enabled;
        strength = enabled ? curStrength : 0;
        if (!enabled) {
            if (pendingLocalOffs > 0) {
                pendingLocalOffs--;
            } else if (ownedOn) {
                if (settledEpoch == ownershipEpoch) {
                    ownedOn = false;
                    plannedOn = false;
                    revokeInheritedCameraTorch();
                } else {
                    pendingOff = true;
                }
            } else {
                plannedOn = false;
            }
        } else if (ownedOn) {
            pendingOff = false;
        }
        return true;
    }

    void onTorchStrengthLevelChanged(int newStrengthLevel) {
        int clamped = Math.max(0, Math.min(maxStrength, newStrengthLevel));
        if (!cameraReady && (clamped > 0 || on)) {
            pendingRestartOn = false;
        }
        available = true;
        strength = clamped;
        on = clamped > 0;
        if (ownedOn) {
            if (on) {
                pendingOff = false;
            } else if (settledEpoch == ownershipEpoch) {
                ownedOn = false;
                plannedOn = false;
                revokeInheritedCameraTorch();
            } else {
                pendingOff = true;
            }
        } else if (!on) {
            plannedOn = false;
        }
    }

    void onOwnershipBarrier(long epoch) {
        if (epoch > settledEpoch) settledEpoch = epoch;
        if (epoch == ownershipEpoch && ownedOn && pendingOff) {
            ownedOn = false;
            plannedOn = false;
            pendingOff = false;
            revokeInheritedCameraTorch();
        }
    }

    byte[] encodeStatus() {
        ByteBuffer b = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN);
        int flags = 0;
        if (hardwareKnown) flags |= FLAG_KNOWN;
        if (hasFlash) flags |= FLAG_HAS_FLASH;
        boolean lit = cameraReady ? cameraOn : on;
        if (hasFlash && (cameraReady || available)) flags |= FLAG_AVAILABLE;
        if (hasFlash && lit) flags |= FLAG_ON;
        float level = cameraReady ? (hasFlash && lit ? 1.0f : 0.0f)
                : strengthToLevel(hasFlash && lit, strength, maxStrength);
        b.putInt(STATUS_MAGIC);
        b.putInt(flags);
        b.putInt(hasFlash ? maxStrength : 0);
        b.putFloat(level);
        return b.array();
    }
}
