// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.util.List;

final class CameraSelection<T> {
    enum Request { INVENTORY, FRONT, BACK, WIDE, PREFER_WIDE }

    private final Request request;
    T front, back, wide;

    CameraSelection(Request request) { this.request = request; }

    boolean needs(boolean frontFacing, boolean hasWideZoom) {
        if (frontFacing) return front == null && (request == Request.FRONT || request == Request.INVENTORY);
        if (request == Request.FRONT) return false;
        if (request == Request.BACK) return back == null;
        if (request != Request.WIDE && back == null) return true;
        return wide == null && hasWideZoom;
    }

    void add(T camera, boolean frontFacing, boolean hasWideZoom) {
        if (frontFacing) {
            if (front == null) front = camera;
        } else {
            if (back == null) back = camera;
            if (wide == null && hasWideZoom) wide = camera;
        }
    }

    boolean complete() {
        switch (request) {
            case INVENTORY: return front != null && back != null && wide != null;
            case FRONT: return front != null;
            case BACK: return back != null;
            default: return wide != null;
        }
    }

    T selected() {
        switch (request) {
            case FRONT: return front;
            case BACK: return back;
            case WIDE: return wide;
            case PREFER_WIDE: return wide != null ? wide : back;
            default: throw new IllegalStateException("inventory has no single camera");
        }
    }

    static final class Lens {
        final String id;
        final float factor;
        final float closestDiopters;
        final boolean standalone;
        final boolean hasFlash;

        Lens(String id, float factor, float closestDiopters, boolean standalone, boolean hasFlash) {
            this.id = id;
            this.factor = factor;
            this.closestDiopters = closestDiopters;
            this.standalone = standalone;
            this.hasFlash = hasFlash;
        }
    }

    static float relativeField(float focal, float width, float height) {
        if (!(focal > 0 && width > 0 && height > 0)
                || !Float.isFinite(focal) || !Float.isFinite(width) || !Float.isFinite(height)) return 0;
        return focal / Math.max(width, height);
    }

    static float maximum(List<Lens> lenses) {
        float max = 1;
        for (Lens lens : lenses) max = Math.max(max, lens.factor);
        return max;
    }

    static Lens selectLens(List<Lens> lenses, float requested, Lens active, float focusDiopters) {
        return selectLens(lenses, requested, active, focusDiopters, false);
    }

    static Lens selectLens(List<Lens> lenses, float requested, Lens active, float focusDiopters,
                           boolean requireFlash) {
        if (!Float.isFinite(requested) || requested <= 1) return null;
        Lens best = null;
        for (Lens lens : lenses) {
            if (requireFlash && !lens.hasFlash) continue;
            if (lens.closestDiopters > 0 && focusDiopters > lens.closestDiopters * 1.1f) continue;
            float threshold = lens == active ? lens.factor * 0.98f : lens.factor;
            if (requested >= threshold && (best == null || lens.factor > best.factor))
                best = lens;
        }
        return best;
    }

    static Float effectiveZoomRatio(Float baseZoom, Float guestZoom, Float minZoom, Float maxZoom) {
        if (guestZoom == null) return baseZoom;
        if (minZoom == null || maxZoom == null || maxZoom < minZoom || maxZoom <= 0f) return baseZoom;
        if (!Float.isFinite(guestZoom) || guestZoom <= 0f) return baseZoom;
        float base = baseZoom != null && Float.isFinite(baseZoom) && baseZoom > 0f ? baseZoom : 1.0f;
        float target = base * guestZoom;
        return Math.max(minZoom, Math.min(maxZoom, target));
    }

    static float maxGuestZoom(Float baseZoom, Float minZoom, Float maxZoom) {
        if (minZoom == null || maxZoom == null || maxZoom < minZoom || maxZoom <= 0f) return 1.0f;
        float base = baseZoom != null && Float.isFinite(baseZoom) && baseZoom > 0f ? baseZoom : 1.0f;
        float relativeMax = maxZoom / base;
        return Float.isFinite(relativeMax) && relativeMax > 1.0f ? relativeMax : 1.0f;
    }

    static int advertisedMaxFrameRate(boolean constrainedMemory, int[] lowers, int[] uppers,
                                      long previewMinFrameDurationNs,
                                      long pairedYuvStillMinFrameDurationNs) {
        if (constrainedMemory) return 30;
        if (previewMinFrameDurationNs <= 0 || previewMinFrameDurationNs > 17_000_000L) return 30;
        if (pairedYuvStillMinFrameDurationNs < 0 || pairedYuvStillMinFrameDurationNs > 17_000_000L) return 30;
        if (lowers == null || uppers == null || lowers.length != uppers.length) return 30;
        for (int i = 0; i < uppers.length; i++) {
            if (lowers[i] > 0 && uppers[i] >= lowers[i] && uppers[i] == 60) return 60;
        }
        return 30;
    }

    static <T> T rearCapabilitySource(boolean preferWide, T back, T wide) {
        return preferWide && wide != null ? wide : back;
    }

    static int selectFpsRangeIndex(int[] lowers, int[] uppers, int requestedMin, int requestedMax) {
        if (requestedMax != 60) return -1;
        if (lowers == null || uppers == null || lowers.length != uppers.length) return -1;
        int minReq = requestedMin > 0 ? Math.min(requestedMin, 60) : 15;
        int best = -1;
        int bestLowerPenalty = Integer.MAX_VALUE;
        for (int i = 0; i < lowers.length; i++) {
            int lo = lowers[i], hi = uppers[i];
            if (lo <= 0 || hi < lo || hi != 60) continue;
            int lowerPenalty;
            if (lo == minReq) {
                lowerPenalty = 0;
            } else if (lo < minReq) {
                lowerPenalty = (minReq - lo);
            } else {
                lowerPenalty = (lo - minReq) + 500;
            }
            if (best < 0 || lowerPenalty < bestLowerPenalty) {
                best = i;
                bestLowerPenalty = lowerPenalty;
            }
        }
        return best;
    }
}
