// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

enum Device {
    PHONE("iPhone14,7", "iPhone 14", "iPhone", "iOS", "27.2.1", "24B156", null,
            "https://updates.cdn-apple.com/2026FallFCS/c88fcdd7-5c0b-4f57-81f3-42fc081327fc/"
                    + "iPhone14,7_27.2.1_24B156_Restore.ipsw",
            11435790353L,
            new String[] {
                    "Firmware/all_flash/DeviceTree.d27ap.im4p",
                    "141-08824-252.dmg",
                    "141-09773-235.dmg.aea",
                    "141-10327-223.dmg.aea"
            },
            new long[] {51588L, 8965061L, 2415919104L, 8388608000L},
            new long[] {14_487_942_246L, 6_388_701_698L, 10_000_000L, 10_000_000L, 300_000_000L},
            50_000_000_000L, 1170f / 2532f, 1170),
    PHONE_18("iPhone14,7", "iPhone 14", "iPhone", "iOS", "18.6.2", "22G100", "phone18",
            "https://updates.cdn-apple.com/2025SummerFCS/fullrestores/093-20981/FB2735B0-A2A2-43AB-8483-331E776BF71F/"
                    + "iPhone14,7_18.6.2_22G100_Restore.ipsw",
            9178153651L,
            new String[] {
                    "Firmware/all_flash/DeviceTree.d27ap.im4p",
                    "043-18958-102.dmg",
                    "043-19195-102.dmg.aea",
                    "043-19442-102.dmg.aea"
            },
            new long[] {50882L, 8216807L, 1677721600L, 6979321856L},
            new long[] {11_800_000_000L, 4_350_000_000L, 10_000_000L, 10_000_000L, 300_000_000L},
            39_000_000_000L, 1170f / 2532f, 1170),
    VISION("RealityDevice14,1", "Apple Vision Pro", "Apple Vision Pro", "visionOS", "27.2.1", "24N124", "vision",
            "https://updates.cdn-apple.com/2026FallFCS/6dde6100-c105-462d-81cc-99bdbd84de8b/"
                    + "Apple_Vision_Pro_27.2.1_24N124_Restore.ipsw",
            13021336589L,
            new String[] {"Firmware/all_flash/DeviceTree.n301ap.im4p", "141-17569-169.dmg.aea"},
            new long[] {47094L, 12348030976L},
            new long[] {20_858_159_603L, 0L, 10_000_000L, 10_000_000L, 300_000_000L},
            45_000_000_000L, 16f / 9f, 1920),
    WATCH("Watch7,1", "Apple Watch Series 9", "Apple Watch", "watchOS", "27.2", "24S118", "watch",
            "https://updates.cdn-apple.com/2026FallFCS/fullrestores/142-48899/8300757E-0764-4393-ACB8-F3B486BF7D19/"
                    + "Watch7,1_27.2_24S118_Restore.ipsw",
            5578255034L,
            new String[] {"Firmware/all_flash/DeviceTree.n207sap.im4p", "141-08453-168.dmg.aea"},
            new long[] {39628L, 5033164800L},
            new long[] {11_201_016_522L, 0L, 10_000_000L, 10_000_000L, 300_000_000L},
            24_000_000_000L, 352f / 430f, 352),
    PAD("iPad14,1", "iPad mini (6th generation)", "iPad", "iPadOS", "27.2.1", "24B156", "pad",
            "https://updates.cdn-apple.com/2026FallFCS/3817acb0-03ca-45b0-9e74-e37622c5d7a6/"
                    + "iPad_Fall_2021_27.2.1_24B156_Restore.ipsw",
            11076975641L,
            new String[] {
                    "Firmware/all_flash/DeviceTree.j310ap.im4p",
                    "141-08824-252.dmg",
                    "141-09336-234.dmg.aea",
                    "141-10472-224.dmg.aea"
            },
            new long[] {40094L, 8965061L, 2415919104L, 8053063680L},
            new long[] {14_487_942_246L, 6_388_701_698L, 10_000_000L, 10_000_000L, 300_000_000L},
            50_000_000_000L, 1488f / 2266f, 1488),
    MAC("MacBookAir10,1", "MacBook Air", "Mac", "macOS", "27.2.1", "26B131", "mac",
            "https://updates.cdn-apple.com/2026FallFCS/c202a724-db7e-4d56-917b-110aa0226507/"
                    + "UniversalMac_27.2.1_26B131_Restore.ipsw",
            25595954706L,
            new String[] {
                    "Firmware/all_flash/DeviceTree.j313ap.im4p",
                    "141-12233-179.dmg",
                    "141-12293-176.dmg.aea",
                    "141-12228-174.dmg.aea"
            },
            new long[] {43125L, 32865328L, 2415919104L, 11274289152L},
            new long[] {18_000_000_000L, 6_440_000_000L, 10_000_000L, 10_000_000L, 300_000_000L},
            65_000_000_000L, 16f / 9f, 1920),
    HOMEVIEW("HomeAccessory17,1", "Apple HomeView", "HomeView", "HomeView Software", "27.3", "24V669", "homeview",
            "https://updates.cdn-apple.com/2026FallFCS/3f1c29a3-3ef4-4b35-b4fd-c3db59a4fe11/"
                    + "HomeAccessory17,1,HomeAccessory17,2_27.3_24V669_Restore.ipsw",
            8534079936L,
            new String[] {"Firmware/all_flash/DeviceTree.j490ap.im4p", "141-74088-081.dmg.aea"},
            new long[] {48783L, 7449083904L},
            new long[] {13_322_605_482L, 0L, 10_000_000L, 10_000_000L, 300_000_000L},
            29_000_000_000L, 1f, 1088),
    TV("AppleTV14,1", "Apple TV 4K", "Apple TV", "tvOS", "27.3", "24K312", "tv",
            "https://updates.cdn-apple.com/2026FallFCS/a93d10cd-4d00-446a-9de2-b795e2d4c68e/"
                    + "com_apple_MobileAsset_SoftwareUpdate/"
                    + "e5684ea174d0f327dbd3b8ecb297520eb0aa24f6d6d0a79facce1273800e80b3.aea",
            4966055936L,
            new String[] {"e5684ea174d0f327dbd3b8ecb297520eb0aa24f6d6d0a79facce1273800e80b3.aea"},
            new long[] {4966055936L},
            new long[] {11_990_000_000L, 0L, 10_000_000L, 10_000_000L, 300_000_000L},
            26_000_000_000L, 16f / 9f, 3840);

    final String model, name, kind, system, version, build;
    private final String subdirectory;
    final String ipswUrl;
    final long ipswSize;
    final String[] members;
    final long[] sizes;
    final long[] installWeights;
    final long storageNeeded;
    final float aspect;
    final int panelWidth;

    Device(String model, String name, String kind, String system, String version, String build, String subdirectory, String ipswUrl,
           long ipswSize, String[] members, long[] sizes, long[] installWeights, long storageNeeded, float aspect, int panelWidth) {
        this.model = model;
        this.name = name;
        this.kind = kind;
        this.system = system;
        this.version = version;
        this.build = build;
        this.subdirectory = subdirectory;
        this.ipswUrl = ipswUrl;
        this.ipswSize = ipswSize;
        this.members = members;
        this.sizes = sizes;
        this.installWeights = installWeights;
        this.storageNeeded = storageNeeded;
        this.aspect = aspect;
        this.panelWidth = panelWidth;
    }

    String key() {
        return this == PHONE_18 ? model + "@" + version : model;
    }

    long downloadTotal() {
        long n = 0;
        for (long s : sizes) n += s;
        return n;
    }

    boolean ios() {
        return iphone() || this == PAD;
    }

    boolean iphone() {
        return this == PHONE || this == PHONE_18;
    }

    boolean latest() {
        return this != PHONE_18;
    }

    String title() {
        return latest() ? name : name + " (" + system + " " + version + ")";
    }

    boolean tvos() {
        return this == TV || this == HOMEVIEW;
    }

    boolean supportsIpa() {
        return ios() || this == TV;
    }

    boolean wifiBridge() {
        return ios() || this == MAC;
    }

    boolean ota() {
        return this == TV;
    }

    String deviceTree() {
        if (ota()) return "DeviceTree.j255ap.im4p";
        return members[0].substring(members[0].lastIndexOf('/') + 1);
    }

    String appCryptex() {
        for (String m : members) if (m.endsWith(".dmg")) return m;
        return null;
    }

    File home(Context c) {
        if (subdirectory == null) return c.getFilesDir();
        File d = new File(c.getFilesDir(), subdirectory);
        d.mkdirs();
        return d;
    }

    static Device[] listed() {
        return new Device[] {PHONE, PAD, MAC, WATCH, PHONE_18, TV, HOMEVIEW, VISION};
    }

    boolean installed(Context c) {
        File home = subdirectory == null ? c.getFilesDir() : new File(c.getFilesDir(), subdirectory);
        return new File(home, "root/sbin/launchd").exists();
    }

    String installedBuild(Context c) {
        File home = subdirectory == null ? c.getFilesDir() : new File(c.getFilesDir(), subdirectory);
        File plist = new File(home, "root/System/Library/CoreServices/SystemVersion.plist");
        try {
            String xml = new String(java.nio.file.Files.readAllBytes(plist.toPath()), java.nio.charset.StandardCharsets.UTF_8);
            java.util.regex.Matcher m = java.util.regex.Pattern
                    .compile("<key>ProductBuildVersion</key>\\s*<string>([^<]+)</string>").matcher(xml);
            return m.find() ? m.group(1).trim() : null;
        } catch (java.io.IOException | RuntimeException e) {
            return null;
        }
    }

    static PhoneDisplay phoneDisplay(Context c, int points, int quality) {
        if (!current(c).latest()) points = PhoneDisplay.IPHONE_14;
        android.hardware.display.DisplayManager dm = c.getSystemService(android.hardware.display.DisplayManager.class);
        android.view.Display d = dm.getDisplay(android.view.Display.DEFAULT_DISPLAY);
        android.view.Display.Mode mode = d == null ? null : d.getMode();
        int w = mode == null ? 0 : mode.getPhysicalWidth();
        int h = mode == null ? 0 : mode.getPhysicalHeight();
        android.os.PowerManager power = c.getSystemService(android.os.PowerManager.class);
        int shortSide = Math.min(w, h);
        int longSide = Math.max(w, h);
        int navigation = mode == null ? 0 : navigationRoom(c, d, longSide);
        boolean immersive = c.getSharedPreferences(PhoneDisplay.PREFS, Context.MODE_PRIVATE)
                .getBoolean(PhoneDisplay.IMMERSIVE, false);
        boolean prefer2x = quality == PhoneDisplay.AUTO
                && ((power != null && power.isPowerSaveMode())
                        || DeviceTier.preferLightDisplay(Setup.totalMemory(c), shortSide,
                                Gpu.rememberedSmallFloor(c), DeviceTier.isMidLowCpu()));
        return new PhoneDisplay(points, quality, prefer2x,
                shortSide, longSide, navigation, immersive);
    }

    static boolean offersImmersive(Context c) {
        return phoneDisplay(c, PhoneDisplay.AUTO, 3).tall()
                || c.getSharedPreferences(PhoneDisplay.PREFS, Context.MODE_PRIVATE)
                        .getBoolean(PhoneDisplay.IMMERSIVE, false);
    }

    @SuppressWarnings("deprecation")
    static String cameraHole(Context c, PhoneDisplay display) {
        android.content.SharedPreferences panel = c.getSharedPreferences("panel", Context.MODE_PRIVATE);
        if (android.os.Build.VERSION.SDK_INT < 29 || panel.getBoolean(MainActivity.STATUS_ROOM, false)) return null;
        android.view.Display d = c.getSystemService(android.hardware.display.DisplayManager.class)
                .getDisplay(android.view.Display.DEFAULT_DISPLAY);
        android.view.DisplayCutout cutout = d == null ? null : d.getCutout();
        if (cutout == null) return null;
        java.util.List<android.graphics.Rect> rects = cutout.getBoundingRects();
        if (rects.size() != 1) return null;
        android.graphics.Point real = new android.graphics.Point();
        d.getRealSize(real);
        if (real.x <= 0 || real.y <= 0) return null;
        android.graphics.RectF hole = new android.graphics.RectF();
        android.graphics.Path path = android.os.Build.VERSION.SDK_INT >= 31 ? cutout.getCutoutPath() : null;
        boolean rectangle = false;
        if (path != null) {
            android.graphics.Region region = new android.graphics.Region();
            if (region.setPath(path, new android.graphics.Region(0, 0, real.x, real.y))) {
                hole.set(region.getBounds());
                rectangle = region.isRect();
            } else {
                hole.set(rects.get(0));
            }
        } else {
            hole.set(rects.get(0));
        }
        int width = display == null ? 1170 : display.width, height = display == null ? 2532 : display.height;
        if (width < Math.min(real.x, real.y) && c.getSharedPreferences(PhoneDisplay.PREFS, Context.MODE_PRIVATE)
                .getBoolean(PhoneDisplay.PIXEL_PERFECT, false)) return null;
        return PhoneDisplay.cameraHole(width, height, display == null ? 3 : display.scale,
                navigationRoom(c, d, Math.max(real.x, real.y)), d.getRotation(), real.x, real.y,
                hole.left, hole.top, hole.right, hole.bottom, rectangle);
    }

    private static int navigationRoom(Context c, android.view.Display display, int longSide) {
        return android.os.Build.VERSION.SDK_INT >= 30
                && c.getSharedPreferences("panel", Context.MODE_PRIVATE).getBoolean(MainActivity.NAV_BAR, false)
                ? navigationHeight(c, display, longSide) : 0;
    }

    @android.annotation.TargetApi(30)
    private static int navigationHeight(Context c, android.view.Display display, int longSide) {
        try {
            Context window = c instanceof android.app.Activity && c.getDisplay() != null
                    && c.getDisplay().getDisplayId() == display.getDisplayId() ? c
                    : c.createDisplayContext(display).createWindowContext(
                            android.view.WindowManager.LayoutParams.TYPE_APPLICATION, null);
            android.view.WindowMetrics metrics = window.getSystemService(android.view.WindowManager.class)
                    .getMaximumWindowMetrics();
            android.graphics.Rect bounds = metrics.getBounds();
            android.graphics.Insets nav = metrics.getWindowInsets().getInsetsIgnoringVisibility(
                    android.view.WindowInsets.Type.navigationBars());
            int extent = Math.max(bounds.width(), bounds.height());
            int bar = Math.max(nav.bottom, Math.max(nav.left, nav.right));
            return extent > 0 ? Math.round((float) bar * longSide / extent) : 0;
        } catch (IllegalArgumentException | IllegalStateException unavailable) {
            return 0;
        }
    }

    @SuppressWarnings("deprecation")
    private static int[] displayMetrics(Context c, android.view.Display disp) {
        android.util.DisplayMetrics dm = new android.util.DisplayMetrics();
        int rawW, rawH;
        if (disp != null) {
            disp.getRealMetrics(dm);
            android.view.Display.Mode mode = disp.getMode();
            if (mode != null && mode.getPhysicalWidth() > 0 && mode.getPhysicalHeight() > 0) {
                rawW = mode.getPhysicalWidth();
                rawH = mode.getPhysicalHeight();
            } else {
                rawW = dm.widthPixels;
                rawH = dm.heightPixels;
            }
        } else {
            dm = c.getResources().getDisplayMetrics();
            rawW = dm.widthPixels;
            rawH = dm.heightPixels;
        }
        return new int[] {rawW, rawH, dm.densityDpi};
    }

    static int[] macTargetDisplayMetrics(Context c) {
        android.hardware.display.DisplayManager dman = c.getSystemService(android.hardware.display.DisplayManager.class);
        android.view.Display disp = ExternalDisplay.pickBootDisplay(c);
        if (disp == null && dman != null) disp = dman.getDisplay(android.view.Display.DEFAULT_DISPLAY);
        return displayMetrics(c, disp);
    }

    static int[] macLocalDisplayMetrics(Context c) {
        android.hardware.display.DisplayManager dman = c.getSystemService(android.hardware.display.DisplayManager.class);
        android.view.Display disp = dman != null ? dman.getDisplay(android.view.Display.DEFAULT_DISPLAY) : null;
        return displayMetrics(c, disp);
    }

    enum MacResolutionCap {
        AUTO(0),
        W1920(1920),
        W1600(1600),
        W1440(1440),
        W1280(1280);

        private static final String PREF = "mac_local_max_width";
        final int maxWidth;

        MacResolutionCap(int maxWidth) {
            this.maxWidth = maxWidth;
        }

        static MacResolutionCap fromMaxWidth(int maxWidth) {
            for (MacResolutionCap cap : values()) if (cap.maxWidth == maxWidth) return cap;
            return AUTO;
        }

        static MacResolutionCap current(Context c) {
            String saved = c.getSharedPreferences("panel", Context.MODE_PRIVATE).getString(PREF, AUTO.name());
            try { return valueOf(saved); }
            catch (IllegalArgumentException e) { return AUTO; }
        }

        void save(Context c) {
            c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit().putString(PREF, name()).apply();
        }
    }

    enum MacOrientation {
        LANDSCAPE(R.string.settings_mac_orientation_landscape),
        PORTRAIT(R.string.settings_mac_orientation_portrait);

        private static final String PREF = "mac_local_orientation";
        final int label;

        MacOrientation(int label) {
            this.label = label;
        }

        static MacOrientation current(Context c) {
            String saved = c.getSharedPreferences("panel", Context.MODE_PRIVATE).getString(PREF, LANDSCAPE.name());
            try { return valueOf(saved); }
            catch (IllegalArgumentException e) { return LANDSCAPE; }
        }

        void save(Context c) {
            c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit().putString(PREF, name()).apply();
        }
    }

    static int[] macPanelGeometry(Context c) {
        android.view.Display external = ExternalDisplay.pickBootDisplay(c);
        int[] dm = external != null ? displayMetrics(c, external) : macLocalDisplayMetrics(c);
        boolean portrait = external == null && MacOrientation.current(c) == MacOrientation.PORTRAIT;
        return MacDesktop.resolvePanelGeometry(
                MacDesktopPrefs.load(c), external != null, MacResolutionCap.current(c).maxWidth,
                dm[0], dm[1], dm[2], portrait);
    }

    CharSequence words(CharSequence text) {
        if (iphone() || text == null) return text;
        android.text.SpannableStringBuilder b = new android.text.SpannableStringBuilder(text);
        String[][] swaps = {{PHONE.name, name}, {PHONE.kind, kind}, {PHONE.system, system}, {"IPSW", ota() ? "OTA" : "IPSW"}};
        for (String[] swap : swaps)
            for (int at = 0; (at = b.toString().indexOf(swap[0], at)) >= 0; at += swap[1].length())
                b.replace(at, at + swap[0].length(), swap[1]);
        return b;
    }

    private static volatile Device current;

    private static File choice(Context c) {
        return new File(c.getFilesDir(), "device");
    }

    static Device current(Context c) {
        if (WatchActivity.companion) return WATCH;
        Device d = current;
        if (d != null) return d;
        current = selected(c);
        return current;
    }

    static Device selected(Context c) {
        Device d = PHONE;
        try {
            String name = new String(Files.readAllBytes(choice(c).toPath()), StandardCharsets.UTF_8).trim();
            for (Device x : values()) if (x.key().equals(name)) d = x;
        } catch (IOException e) {
        }
        return d;
    }

    static void select(Context c, Device d) {
        try {
            if (d == PHONE) Files.deleteIfExists(choice(c).toPath());
            else Files.write(choice(c).toPath(), d.key().getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            android.util.Log.w("iDroid", "cannot keep the choice of device", e);
            return;
        }
        current = d;
    }
}
