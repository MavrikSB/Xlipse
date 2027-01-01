// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

final class PhoneDisplay {
    static final String PREFS = "phone-display", WIDTH = "points", SCALE = "scale";
    static final String PIXEL_PERFECT = "pixel-perfect", IMMERSIVE = "immersive";
    static final float TALL_MAX = 5f / 2;
    static final int AUTO = -1, IPHONE_14 = -2;
    static final int DEFAULT_WIDTH = AUTO, DEFAULT_SCALE = AUTO;
    static final int[] WIDTHS = {320, 346, 360, 390, 406, 460, 520};
    private final int shortSide, longSide, usableHeight;
    private final boolean fillTall;
    final int requestedWidth, points, quality, scale, width, height;

    PhoneDisplay(int requested, int quality) {
        this(requested, quality, false);
    }

    PhoneDisplay(int requested, int quality, boolean prefer2x) {
        this(requested, quality, prefer2x, 0, 0);
    }

    PhoneDisplay(int requested, int quality, boolean prefer2x, int shortSide, int longSide) {
        this(requested, quality, prefer2x, shortSide, longSide, 0);
    }

    PhoneDisplay(int requested, int quality, boolean prefer2x, int shortSide, int longSide, int navigation) {
        this(requested, quality, prefer2x, shortSide, longSide, navigation, false);
    }

    PhoneDisplay(int requested, int quality, boolean prefer2x, int shortSide, int longSide,
                 int navigation, boolean fillTall) {
        this.shortSide = shortSide;
        this.longSide = longSide;
        this.fillTall = fillTall;
        usableHeight = navigationRoom(shortSide, longSide, navigation, fillTall)
                ? longSide - navigation : longSide;
        this.quality = quality == AUTO || quality == 2 ? quality : 3;
        scale = this.quality == AUTO ? (prefer2x ? 2 : 3) : this.quality;
        if (requested == IPHONE_14) {
            requestedWidth = IPHONE_14;
            points = 390;
        } else if (requested == AUTO) {
            requestedWidth = AUTO;
            points = autoPoints(shortSide, longSide, scale, fillTall);
        } else {
            int valid = 390;
            for (int w : WIDTHS) if (w == requested) valid = w;
            requestedWidth = valid;
            points = valid;
        }
        width = points * scale;
        float ratio = shortSide > 0 ? (float) usableHeight / shortSide : 0;
        if (fillTall && ratio > 21f / 9) ratio = Math.min(ratio, TALL_MAX);
        else if (ratio < 844f / 390 || ratio > 21f / 9) ratio = 844f / 390;
        height = (requested == IPHONE_14 ? 844 : 2 * Math.round(points * ratio / 2)) * scale;
    }

    enum AutoFit { NATIVE, FITS, MIN_WIDTH, FALLBACK }

    static int autoPoints(int shortSide, int longSide, int scale) {
        return autoPoints(shortSide, longSide, scale, false);
    }

    static int autoPoints(int shortSide, int longSide, int scale, boolean fillTall) {
        if (!phoneAspect(shortSide, longSide, fillTall) || scale <= 0) return 390;
        int best = WIDTHS[0];
        for (int w : WIDTHS) {
            if (w <= 390 && w * scale <= shortSide) best = w;
        }
        return best;
    }

    private static boolean phoneAspect(int shortSide, int longSide, boolean fillTall) {
        if (shortSide <= 0 || longSide <= 0) return false;
        float ratio = (float) longSide / shortSide;
        return ratio >= 844f / 390 && ratio <= (fillTall ? TALL_MAX : 21f / 9);
    }

    private static boolean navigationRoom(int shortSide, int longSide, int navigation, boolean fillTall) {
        if (shortSide <= 0 || navigation <= 0 || navigation >= longSide) return false;
        float ratio = (float) longSide / shortSide;
        if (ratio < 844f / 390) return false;
        return fillTall || ratio <= 21f / 9;
    }

    private static final float MAX_CAMERA_CENTRE = 36f;

    static String cameraHole(int width, int height, int scale, int navigation, int turns,
            int panelWidth, int panelHeight, float left, float top, float right, float bottom) {
        return cameraHole(width, height, scale, navigation, turns, panelWidth, panelHeight,
                left, top, right, bottom, false);
    }

    static String cameraHole(int width, int height, int scale, int navigation, int turns,
            int panelWidth, int panelHeight, float left, float top, float right, float bottom,
            boolean rectangle) {
        if (turns > 0) {
            return cameraHole(width, height, scale, navigation, turns - 1, panelHeight, panelWidth,
                    panelHeight - bottom, left, panelHeight - top, right, rectangle);
        }
        if (width <= 0 || height <= 0 || scale <= 0 || panelWidth <= 0 || panelHeight <= panelWidth) return null;
        int area = panelHeight - navigation;
        if (area <= 0) return null;
        float ratio = Math.min((float) panelWidth / width, (float) area / height);
        float point = scale * ratio;
        if (area - height * ratio > 2 * point || panelWidth - width * ratio > 2 * point) return null;
        float across = right - left;
        if (across <= 0) return null;
        boolean window = rectangle && (bottom >= 2 * across
                || bottom - across / 2 > MAX_CAMERA_CENTRE * point);
        float cameraTop = top > 0 ? top : (window ? (bottom - across) / 2 : bottom - across);
        float cameraBottom = top > 0 ? bottom : cameraTop + across;
        float centrePt = (cameraTop + cameraBottom) / 2 / point;
        float heightPt = (cameraBottom - cameraTop) / point;
        if (cameraTop <= 0 || cameraBottom <= cameraTop || across > panelWidth * 0.3f
                || heightPt > 36.67f || Math.max(28f, heightPt + 4f) > 2f * (centrePt - 2f)
                || bottom > panelHeight * 0.08f
                || Math.abs((left + right) / 2 - panelWidth / 2f) > 2 * point) return null;
        return String.format(java.util.Locale.ROOT, "%.2f,%.2f,%.2f",
                centrePt, across / point, heightPt);
    }

    String spec() { return mode() + "@" + scale; }

    static boolean navigationSeam(int width, int height, float fittedWidth) {
        return width > 0 && height > width && height < width * (844f / 390)
                && fittedWidth < width && (width - fittedWidth) * 0.5f <= width / 390f;
    }

    static float surfaceScale(int view, int surface) {
        return view > 0 && surface > 0 && view != surface ? (float) surface / view : 1f;
    }

    static float snapToHostRim(float y, int hostHeight, float top, float bottom, float band) {
        if (y >= hostHeight - band) return bottom;
        if (y <= band) return top;
        return y;
    }

    private static final class Args {
        boolean panel, display;
        String spec;
    }

    private static Args scan(java.util.List<String> args) {
        Args found = new Args();
        for (int i = 0; i < args.size(); ) {
            String option = args.get(i++);
            if (option == null || !option.startsWith("-")) break;
            int width = BootStats.optionWidth(option);
            if (width == 1) continue;
            if (i + width - 1 > args.size()) {
                if ("--phone-display".equals(option)) throw new IllegalArgumentException("Invalid --phone-display");
                break;
            }
            if (width > 2) {
                i += width - 1;
                continue;
            }
            String value = args.get(i++);
            if ("--panel".equals(option)) found.panel = true;
            else if ("--phone-display".equals(option)) {
                found.display = true;
                found.spec = value;
            }
        }
        return found;
    }

    static boolean panel(java.util.List<String> args) {
        return scan(args).panel;
    }

    static boolean overrides(java.util.List<String> args) {
        return scan(args).display;
    }

    PhoneDisplay effective(java.util.List<String> args) {
        Args found = scan(args);
        if (!found.display) return found.panel ? null : standard() ? null : this;
        for (int w : WIDTHS) for (int s = 2; s <= 3; s++) {
            PhoneDisplay candidate = new PhoneDisplay(w, s);
            if (candidate.spec().equals(found.spec)) return candidate;
            candidate = new PhoneDisplay(w, s, false, shortSide, longSide);
            if (candidate.spec().equals(found.spec)) return candidate;
            if (fillTall) {
                candidate = new PhoneDisplay(w, s, false, shortSide, longSide, 0, true);
                if (candidate.spec().equals(found.spec)) return candidate;
            }
            if (usableHeight != longSide) {
                candidate = new PhoneDisplay(w, s, false, shortSide, longSide, longSide - usableHeight);
                if (candidate.spec().equals(found.spec)) return candidate;
                if (fillTall) {
                    candidate = new PhoneDisplay(w, s, false, shortSide, longSide,
                            longSide - usableHeight, true);
                    if (candidate.spec().equals(found.spec)) return candidate;
                }
            }
        }
        throw new IllegalArgumentException("Invalid --phone-display");
    }

    static boolean refreshScale(java.io.File root, int previous, int scale) {
        if (previous == scale) return true;
        java.io.File cache = new java.io.File(root, "private/var/containers/Shared/SystemGroup/"
                + "systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist");
        return cache.delete() || !cache.exists();
    }

    boolean standard() { return width == 1170 && height == 2532; }

    boolean tall() { return shortSide > 0 && (float) longSide / shortSide > 21f / 9; }

    boolean nativeFit() { return shortSide > 0 && width == shortSide && height == usableHeight; }

    AutoFit autoFit() {
        if (!phoneAspect(shortSide, longSide, fillTall)) return AutoFit.FALLBACK;
        if (nativeFit()) return AutoFit.NATIVE;
        if (shortSide > 0 && usableHeight > 0 && width <= shortSide && height <= usableHeight) {
            return AutoFit.FITS;
        }
        if (points == WIDTHS[0]) return AutoFit.MIN_WIDTH;
        return AutoFit.FALLBACK;
    }
    String mode() { return width + "x" + height; }
}
