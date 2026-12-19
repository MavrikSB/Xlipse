

package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.Configuration;






final class ThemePrefs {
    static final int SYSTEM = 0;
    static final int LIGHT = 1;
    static final int DARK = 2;

    private static final String PREFS = "panel";
    private static final String KEY = "ui_mode";

    private ThemePrefs() {
    }

    static int mode(Context context) {
        return prefs(context).getInt(KEY, SYSTEM);
    }

    static void setMode(Context context, int mode) {
        prefs(context).edit().putInt(KEY, mode).apply();
    }

    static boolean isDark(Context context) {
        int night = context.getResources().getConfiguration().uiMode
                & Configuration.UI_MODE_NIGHT_MASK;
        if (mode(context) == LIGHT) return false;
        if (mode(context) == DARK) return true;
        return night == Configuration.UI_MODE_NIGHT_YES;
    }

    static Context wrap(Context base) {
        int mode = mode(base);
        if (mode == SYSTEM) return base;



        Configuration override = new Configuration();
        int baseUiMode = base.getResources().getConfiguration().uiMode;
        override.uiMode = (baseUiMode & Configuration.UI_MODE_TYPE_MASK)
                | (mode == LIGHT ? Configuration.UI_MODE_NIGHT_NO : Configuration.UI_MODE_NIGHT_YES);
        return base.createConfigurationContext(override);
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }
}
