// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Application;
import android.content.Context;
import android.content.res.Resources;





public final class IdroidApp extends Application {
    private volatile String localizedTag = "";
    private volatile Context localized;

    @Override
    public void onCreate() {
        super.onCreate();
        HostPrivilege.init(this);
    }

    @Override
    public Resources getResources() {
        String tag = AppLanguage.saved(this);
        if (tag.isEmpty()) return super.getResources();
        Context c = localized;
        if (c == null || !tag.equals(localizedTag)) {
            synchronized (this) {
                if (localized == null || !tag.equals(localizedTag)) {
                    localized = AppLanguage.wrap(getBaseContext(), tag);
                    localizedTag = tag;
                }
                c = localized;
            }
        }
        return c.getResources();
    }
}
