// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;

final class FirmwareConnectionChooser {
    private FirmwareConnectionChooser() { }

    static int get(Context c) {
        return FirmwareConnections.sanitize(c.getSharedPreferences("panel", Context.MODE_PRIVATE)
                .getInt(FirmwareConnections.KEY, FirmwareConnections.DEFAULT));
    }

    static String label(Context c, int count) {
        count = FirmwareConnections.sanitize(count);
        return count == 1 ? c.getString(R.string.settings_download_connections_one)
                : c.getString(R.string.settings_download_connections_many, count);
    }
}
