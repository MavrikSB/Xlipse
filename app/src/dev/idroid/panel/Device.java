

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
            65_000_000_000L, 16f / 9f, 1920);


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


    long downloadTotal() {
        long n = 0;
        for (long s : sizes) n += s;
        return n;
    }





    boolean ios() {
        return this == PHONE || this == PAD;
    }


    boolean wifiBridge() {
        return ios() || this == MAC;
    }


    String deviceTree() {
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
        return new Device[] {PHONE, PAD, MAC, WATCH};
    }


    boolean installed(Context c) {
        File home = subdirectory == null ? c.getFilesDir() : new File(c.getFilesDir(), subdirectory);
        return new File(home, "root/sbin/launchd").exists();
    }


    static PhoneDisplay phoneDisplay(Context c, int points, int quality) {
        android.hardware.display.DisplayManager dm = c.getSystemService(android.hardware.display.DisplayManager.class);
        android.view.Display d = dm.getDisplay(android.view.Display.DEFAULT_DISPLAY);
        android.view.Display.Mode mode = d == null ? null : d.getMode();
        int w = mode == null ? 0 : mode.getPhysicalWidth();
        int h = mode == null ? 0 : mode.getPhysicalHeight();
        android.os.PowerManager power = c.getSystemService(android.os.PowerManager.class);
        return new PhoneDisplay(points, quality, power != null && power.isPowerSaveMode(),
                Math.min(w, h), Math.max(w, h));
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
        android.view.Display disp = MacExternalDisplay.pickBootDisplay(c);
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


    static int[] macPanelGeometry(Context c) {
        android.view.Display external = MacExternalDisplay.pickBootDisplay(c);
        int[] dm = external != null ? displayMetrics(c, external) : macLocalDisplayMetrics(c);
        return MacDesktop.resolvePanelGeometry(
                MacDesktopPrefs.load(c), external != null, MacResolutionCap.current(c).maxWidth,
                dm[0], dm[1], dm[2]);
    }





    CharSequence words(CharSequence text) {
        if (this == PHONE || text == null) return text;
        android.text.SpannableStringBuilder b = new android.text.SpannableStringBuilder(text);
        String[][] swaps = {{PHONE.name, name}, {PHONE.kind, kind}, {PHONE.system, system}};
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
        Device d = current;
        if (d != null) return d;
        d = PHONE;
        try {
            String name = new String(Files.readAllBytes(choice(c).toPath()), StandardCharsets.UTF_8).trim();
            for (Device x : values()) if (x.model.equals(name)) d = x;
        } catch (IOException e) {

        }
        current = d;
        return d;
    }


    static void select(Context c, Device d) {
        try {
            if (d == PHONE) Files.deleteIfExists(choice(c).toPath());
            else Files.write(choice(c).toPath(), d.model.getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) {
            android.util.Log.w("iDroid", "cannot keep the choice of device", e);
            return;
        }
        current = d;
    }
}
