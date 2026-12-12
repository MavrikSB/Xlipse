// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.LinearLayout;
import android.widget.TextView;

public final class UnsupportedActivity extends Activity {
    static boolean turnAway(Activity from) {
        if (Setup.xclipse() != null) return false;
        from.startActivity(new Intent(from, UnsupportedActivity.class).addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_ACTIVITY_NEW_TASK));
        from.finish();
        return true;
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        int pad = Math.round(32 * getResources().getDisplayMetrics().density);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);
        root.setPadding(pad, pad, pad, pad);
        root.setBackgroundColor(0xFF000000);
        TextView title = new TextView(this);
        title.setText(R.string.unsupported_title);
        title.setTextColor(0xFFF5F5F7);
        title.setTextSize(24);
        title.setGravity(Gravity.CENTER);
        TextView body = new TextView(this);
        body.setText(getString(R.string.unsupported_body, Build.MANUFACTURER + " " + Build.MODEL));
        body.setTextColor(0xFF8E8E93);
        body.setTextSize(15);
        body.setGravity(Gravity.CENTER);
        body.setPadding(0, pad / 2, 0, 0);
        root.addView(title);
        root.addView(body);
        setContentView(root);
    }
}
