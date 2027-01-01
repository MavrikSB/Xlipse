// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Application;
import android.content.Context;
import android.content.res.Resources;
import android.os.Build;

public final class IdroidApp extends Application {
    private volatile String localizedTag = "";
    private volatile Context localized;

    @Override
    public void onCreate() {
        super.onCreate();
        HostPrivilege.init(this);
        if (Build.VERSION.SDK_INT >= 28 && getPackageName().equals(getProcessName()))
            SystemDeletion.resume(this);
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
