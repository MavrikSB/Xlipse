// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class CameraFlash {
    static final int CMD_STILL_FLASH_OFF = 1;
    static final int CMD_STILL_FLASH_ON = 3;
    static final int CMD_STILL_FLASH_AUTO = 4;
    static final int CMD_ENABLE_SCENE_META = 5;
    static final int CMD_TARGET_FPS = 6;

    static final int FRAME_TAG_SCENE_META = 2;
    static final int SCENE_META_PACKET_BYTES = 1 + 20;

    static final int SCENE_META_AE_STABLE = 1 << 0;
    static final int SCENE_META_AE_LIMITS_REACHED = 1 << 1;
    static final int SCENE_META_DARK_SCENE = 1 << 2;

    private static final double DARK_ENTER_EV100 = 3.5;
    private static final double DARK_EXIT_EV100 = 4.5;

    static final int AE_MODE_ON = 1;
    static final int AE_MODE_ON_AUTO_FLASH = 2;
    static final int AE_MODE_ON_ALWAYS_FLASH = 3;

    static final int FLASH_MODE_OFF = 0;
    static final int FLASH_MODE_SINGLE = 1;
    static final int FLASH_MODE_TORCH = 2;

    static final int AE_STATE_INACTIVE = 0;
    static final int AE_STATE_SEARCHING = 1;
    static final int AE_STATE_CONVERGED = 2;
    static final int AE_STATE_LOCKED = 3;
    static final int AE_STATE_FLASH_REQUIRED = 4;
    static final int AE_STATE_PRECAPTURE = 5;

    private CameraFlash() {}

    static boolean isStillCommand(int cmd) {
        return cmd == CMD_STILL_FLASH_OFF
                || cmd == CMD_STILL_FLASH_ON
                || cmd == CMD_STILL_FLASH_AUTO;
    }

    static int resolveAeMode(int flashMode, boolean torchOn, boolean hasFlash,
                             boolean supportsAeOn, boolean supportsAeAutoFlash,
                             boolean supportsAeAlwaysFlash) {
        if (!torchOn && hasFlash) {
            if (flashMode == CMD_STILL_FLASH_ON && supportsAeAlwaysFlash)
                return AE_MODE_ON_ALWAYS_FLASH;
            if (flashMode == CMD_STILL_FLASH_AUTO && supportsAeAutoFlash)
                return AE_MODE_ON_AUTO_FLASH;
        }
        return supportsAeOn ? AE_MODE_ON : -1;
    }

    static int resolveFlashMode(int flashMode, boolean isStillCapture, boolean torchOn,
                                boolean hasFlash, boolean supportsAeAlwaysFlash) {
        if (!hasFlash) return FLASH_MODE_OFF;
        if (torchOn) return FLASH_MODE_TORCH;
        if (isStillCapture && flashMode == CMD_STILL_FLASH_ON && !supportsAeAlwaysFlash)
            return FLASH_MODE_SINGLE;
        return FLASH_MODE_OFF;
    }

    static boolean needsAePrecapture(int flashMode, boolean torchOn, boolean hasFlash,
                                     boolean supportsAeAutoFlash, boolean supportsAeAlwaysFlash,
                                     int lastAeState, boolean isDarkScene) {
        if (torchOn || !hasFlash) return false;
        if (flashMode == CMD_STILL_FLASH_ON) return supportsAeAlwaysFlash;
        if (flashMode == CMD_STILL_FLASH_AUTO)
            return supportsAeAutoFlash && (isDarkScene || lastAeState != AE_STATE_CONVERGED);
        return false;
    }

    static final class PreviewShotTracker {
        static final int ACTION_SEND_PREVIEW = 0;
        static final int ACTION_SEND_STILL = 1;
        static final int ACTION_STORE_PREVIEW = 2;
        static final int ACTION_STORE_STILL = 3;
        static final int ACTION_DROP = 4;

        private long flashTimestamp;
        private int awaitingFlashMode;
        private Runnable deferredDrain;
        private int plainShots;
        private boolean pendingReservedStill;
        private boolean pendingIsPlainStill;
        private int pendingFlashMode;
        private int readerGen;

        int readerGeneration() {
            return readerGen;
        }

        boolean awaitingFlash() {
            return awaitingFlashMode != 0;
        }

        boolean deferUntilFlashTimestamp(Runnable drain) {
            if (!awaitingFlash() || flashTimestamp != 0) return false;
            deferredDrain = drain;
            return true;
        }

        boolean isBusyForNextFlash() {
            return awaitingFlash() || pendingReservedStill || plainShots > 0;
        }

        void expectFlashShot(int flashMode) {
            awaitingFlashMode = flashMode;
        }

        void setFlashTimestamp(long timestamp) {
            if (!awaitingFlash() || flashTimestamp != 0 || timestamp <= 0) return;
            flashTimestamp = timestamp;
            Runnable drain = deferredDrain;
            deferredDrain = null;
            if (drain != null) drain.run();
        }

        void cancelFlashShot() {
            flashTimestamp = 0;
            awaitingFlashMode = 0;
            deferredDrain = null;
        }

        void requestPlainShot() {
            plainShots++;
        }

        void clearPending(int expectedReaderGen) {
            if (expectedReaderGen != readerGen) return;
            pendingReservedStill = false;
            pendingIsPlainStill = false;
            pendingFlashMode = 0;
        }

        int onReaderClosed(boolean clientSurvives) {
            int restoredFlashMode = 0;
            if (clientSurvives) {
                if (pendingReservedStill) {
                    if (pendingIsPlainStill) {
                        plainShots++;
                    } else if (pendingFlashMode != 0) {
                        restoredFlashMode = pendingFlashMode;
                    }
                } else if (awaitingFlash()) {
                    restoredFlashMode = awaitingFlashMode;
                }
            }
            cancelFlashShot();
            pendingReservedStill = false;
            pendingIsPlainStill = false;
            pendingFlashMode = 0;
            readerGen++;
            return restoredFlashMode;
        }

        int onFrameAcquired(long timestamp, boolean sending) {
            boolean isFlashShot = flashTimestamp != 0 && timestamp == flashTimestamp;
            int matchedFlashMode = awaitingFlashMode;
            if (isFlashShot) cancelFlashShot();
            if (sending) {
                if (pendingReservedStill) {
                    return ACTION_DROP;
                }
                if (isFlashShot) {
                    pendingReservedStill = true;
                    pendingIsPlainStill = false;
                    pendingFlashMode = matchedFlashMode;
                    return ACTION_STORE_STILL;
                }
                if (plainShots > 0) {
                    plainShots--;
                    pendingReservedStill = true;
                    pendingIsPlainStill = true;
                    pendingFlashMode = 0;
                    return ACTION_STORE_STILL;
                }
                return ACTION_STORE_PREVIEW;
            }
            if (isFlashShot) return ACTION_SEND_STILL;
            if (plainShots > 0) {
                plainShots--;
                return ACTION_SEND_STILL;
            }
            return ACTION_SEND_PREVIEW;
        }
    }

    static boolean isAePrecaptureDone(int aeState) {
        return aeState == AE_STATE_CONVERGED
                || aeState == AE_STATE_FLASH_REQUIRED
                || aeState == AE_STATE_LOCKED
                || aeState == AE_STATE_INACTIVE;
    }

    static final class SceneMeta {
        final int flags;
        final int lux;
        final float normalizedSnr;
        final float exposureTimeSec;
        final int agc;
        final boolean measured;

        SceneMeta(int flags, int lux, float normalizedSnr, float exposureTimeSec, int agc) {
            this(flags, lux, normalizedSnr, exposureTimeSec, agc, true);
        }

        SceneMeta(int flags, int lux, float normalizedSnr, float exposureTimeSec, int agc,
                  boolean measured) {
            this.flags = flags;
            this.lux = lux;
            this.normalizedSnr = normalizedSnr;
            this.exposureTimeSec = exposureTimeSec;
            this.agc = agc;
            this.measured = measured;
        }

        boolean isDark() {
            return (flags & SCENE_META_DARK_SCENE) != 0;
        }

        boolean isConfirmedBright() {
            return measured && !isDark();
        }
    }

    static SceneMeta computeSceneMeta(long exposureTimeNs, int iso, float aperture,
                                      int aeState, boolean prevDark) {
        boolean aeStable = aeState == AE_STATE_CONVERGED
                || aeState == AE_STATE_LOCKED
                || aeState == AE_STATE_FLASH_REQUIRED;
        boolean flashRequired = aeState == AE_STATE_FLASH_REQUIRED;
        float fnum = (Float.isFinite(aperture) && aperture > 0.5f && aperture < 32.0f) ? aperture : 1.8f;

        double ev100;
        float expSec;
        int agc;
        boolean measured = exposureTimeNs > 0 && iso > 0;
        if (measured) {
            expSec = (float) (exposureTimeNs * 1e-9);
            double ratio = ((double) fnum * (double) fnum) / Math.max(1e-6, (double) expSec);
            ev100 = (Math.log(ratio) - Math.log(iso / 100.0)) / Math.log(2.0);
            agc = Math.max(256, Math.min(16384, Math.round(256.0f * iso / 100.0f)));
        } else {
            ev100 = flashRequired ? 1.5 : (prevDark ? 2.5 : 7.0);
            expSec = flashRequired ? (1.0f / 30.0f) : (1.0f / 100.0f);
            agc = flashRequired ? 2048 : 256;
        }

        boolean dark;
        if (flashRequired) {
            dark = true;
        } else if (prevDark) {
            dark = ev100 <= DARK_EXIT_EV100;
        } else {
            dark = ev100 < DARK_ENTER_EV100;
        }

        double rawLux = 2.5 * Math.pow(2.0, Math.max(-4.0, Math.min(16.0, ev100)));
        int lux = (int) Math.max(1L, Math.min(100000L, Math.round(rawLux)));
        float snr;
        if (dark) {
            lux = Math.min(lux, 25);
            double norm = Math.max(0.0, Math.min(1.0, (ev100 + 1.0) / (DARK_EXIT_EV100 + 1.0)));
            snr = (float) (2.0 + 6.0 * norm);
        } else {
            lux = Math.max(lux, 150);
            double norm = Math.max(0.0, Math.min(1.0, (ev100 - DARK_ENTER_EV100) / 8.0));
            snr = (float) (28.0 + 32.0 * norm);
        }

        int flags = 0;
        if (aeStable) flags |= SCENE_META_AE_STABLE;
        if (dark) flags |= SCENE_META_DARK_SCENE | SCENE_META_AE_LIMITS_REACHED;
        return new SceneMeta(flags, lux, snr, expSec, agc, measured);
    }

    static boolean shouldSendSceneMeta(SceneMeta previous, SceneMeta current, int framesSinceSend) {
        if (previous == null) return true;
        if (previous.flags != current.flags) return true;
        if (framesSinceSend >= 15) return true;
        int diff = Math.abs(previous.lux - current.lux);
        return diff > Math.max(10, previous.lux / 4);
    }

    static byte[] encodeSceneMeta(SceneMeta meta) {
        ByteBuffer b = ByteBuffer.allocate(SCENE_META_PACKET_BYTES).order(ByteOrder.LITTLE_ENDIAN);
        b.put((byte) FRAME_TAG_SCENE_META);
        b.putInt(meta.flags);
        b.putInt(meta.lux);
        b.putFloat(meta.normalizedSnr);
        b.putFloat(meta.exposureTimeSec);
        b.putInt(meta.agc);
        return b.array();
    }
}
