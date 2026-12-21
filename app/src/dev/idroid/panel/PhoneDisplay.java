// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;


final class PhoneDisplay {
    static final String PREFS = "phone-display", WIDTH = "points", SCALE = "scale";
    static final String PIXEL_PERFECT = "pixel-perfect";
    static final int AUTO = -1;



    static final int[] WIDTHS = {320, 346, 360, 390, 406, 460, 520};
    private final int shortSide, longSide;
    final int requestedWidth, points, quality, scale, width, height;

    PhoneDisplay(int requested, int quality) {
        this(requested, quality, false);
    }

    PhoneDisplay(int requested, int quality, boolean saving) {
        this(requested, quality, saving, 0, 0);
    }

    PhoneDisplay(int requested, int quality, boolean saving, int shortSide, int longSide) {
        this.shortSide = shortSide;
        this.longSide = longSide;
        this.quality = quality == AUTO || quality == 2 ? quality : 3;
        scale = this.quality == AUTO ? (saving ? 2 : 3) : this.quality;
        if (requested == AUTO) {
            requestedWidth = AUTO;
            points = autoPoints(shortSide, longSide, scale);
        } else {
            int valid = 390;
            for (int w : WIDTHS) if (w == requested) valid = w;
            requestedWidth = valid;
            points = valid;
        }
        width = points * scale;



        float ratio = shortSide > 0 ? (float) longSide / shortSide : 0;
        if (ratio < 844f / 390 || ratio > 21f / 9) ratio = 844f / 390;
        height = 2 * Math.round(points * ratio / 2) * scale;
    }

    
    enum AutoFit { NATIVE, FITS, MIN_WIDTH, FALLBACK }

    







    static int autoPoints(int shortSide, int longSide, int scale) {
        if (!phoneAspect(shortSide, longSide) || scale <= 0) return 390;
        int best = WIDTHS[0];
        for (int w : WIDTHS) {
            if (w <= 390 && w * scale <= shortSide) best = w;
        }
        return best;
    }

    private static boolean phoneAspect(int shortSide, int longSide) {
        if (shortSide <= 0 || longSide <= 0) return false;
        float ratio = (float) longSide / shortSide;
        return ratio >= 844f / 390 && ratio <= 21f / 9;
    }

    String spec() { return mode() + "@" + scale; }

    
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

    
    boolean nativeFit() { return shortSide > 0 && width == shortSide && height == longSide; }

    





    AutoFit autoFit() {
        if (nativeFit()) return AutoFit.NATIVE;
        if (shortSide > 0 && longSide > 0 && width <= shortSide && height <= longSide) {
            return AutoFit.FITS;
        }
        if (phoneAspect(shortSide, longSide) && points == WIDTHS[0]) {
            return AutoFit.MIN_WIDTH;
        }
        return AutoFit.FALLBACK;
    }
    String mode() { return width + "x" + height; }
}
