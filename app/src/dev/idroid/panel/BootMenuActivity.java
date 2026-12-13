// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Bundle;
import android.view.Gravity;
import android.view.MotionEvent;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;

public final class BootMenuActivity extends Activity {
    static final String CHOSEN = "dev.xlipse.panel.CHOSEN";
    private static final int SECONDS = 5;
    private Ui ui;
    private Device preferred;
    private TextView countdown;
    private int left = SECONDS;
    private boolean waiting = true, chosen;

    static List<Device> installed(Context c) {
        List<Device> out = new ArrayList<>();
        for (Device d : Device.listed()) if (d.installed(c)) out.add(d);
        return out;
    }

    static boolean show(Activity from, Bundle saved) {
        Intent launch = from.getIntent();
        if (saved != null || launch == null || !Intent.ACTION_MAIN.equals(launch.getAction())
                || launch.getBooleanExtra(CHOSEN, false) || Kernel.started()) return false;
        if (installed(from).isEmpty()) return false;
        from.startActivity(new Intent(from, BootMenuActivity.class)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
        from.finish();
        return true;
    }

    private final Runnable tick = new Runnable() {
        public void run() {
            if (!waiting || chosen) return;
            if (left <= 0) {
                boot(preferred);
                return;
            }
            countdown.setText(getString(R.string.boot_auto, preferred.system, left));
            left--;
            countdown.postDelayed(this, 1000);
        }
    };

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        ui = new Ui(this);
        List<Device> systems = installed(this);
        if (systems.isEmpty()) {
            boot(Device.current(this));
            return;
        }
        preferred = systems.contains(Device.current(this)) ? Device.current(this) : systems.get(0);
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setGravity(Gravity.CENTER_HORIZONTAL);
        body.setPadding(ui.dp(24), ui.dp(72), ui.dp(24), ui.dp(24));
        TextView title = ui.label(body, getString(R.string.boot_title), 28, ui.textPrimary);
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        countdown = ui.label(body, "", 15, ui.textSecondary);
        countdown.setPadding(0, ui.dp(8), 0, ui.dp(24));
        for (Device d : systems) body.addView(option(d), optionParams());
        TextView settings = ui.label(body, getString(R.string.boot_settings), 16, ui.accent);
        settings.setGravity(Gravity.CENTER);
        settings.setPadding(ui.dp(16), ui.dp(14), ui.dp(16), ui.dp(14));
        settings.setBackground(new RippleDrawable(ColorStateList.valueOf(0x33ffffff), null,
                new android.graphics.drawable.ColorDrawable(0xffffffff)));
        settings.setOnClickListener(v -> startActivity(new Intent(this, SettingsActivity.class)));
        LinearLayout.LayoutParams sp = optionParams();
        sp.topMargin = ui.dp(12);
        settings.setLayoutParams(sp);
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(ui.bg);
        scroll.setFillViewport(true);
        scroll.addView(body);
        setContentView(scroll);
        tick.run();
    }

    private LinearLayout option(Device d) {
        boolean main = d == preferred;
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(ui.dp(18), ui.dp(16), ui.dp(18), ui.dp(16));
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(ui.card);
        shape.setCornerRadius(ui.dp(16));
        if (main) shape.setStroke(ui.dp(2), ui.accent);
        row.setBackground(new RippleDrawable(ColorStateList.valueOf(0x33ffffff), shape, null));
        row.setClickable(true);
        row.setOnClickListener(v -> boot(d));
        TextView name = ui.label(row, d.system, 18, ui.textPrimary);
        name.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        ui.label(row, d.name + " · " + d.system + " " + d.version, 13, ui.textSecondary);
        if (main) ui.label(row, getString(R.string.boot_last), 13, ui.accent).setPadding(0, ui.dp(6), 0, 0);
        return row;
    }

    private LinearLayout.LayoutParams optionParams() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                Math.min(ui.dp(420), getResources().getDisplayMetrics().widthPixels - ui.dp(48)),
                LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = ui.dp(12);
        return lp;
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent e) {
        if (waiting && e.getActionMasked() == MotionEvent.ACTION_DOWN) {
            waiting = false;
            countdown.removeCallbacks(tick);
            countdown.setText(R.string.boot_pick);
        }
        return super.dispatchTouchEvent(e);
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (!chosen && countdown != null) {
            waiting = false;
            countdown.removeCallbacks(tick);
            countdown.setText(R.string.boot_pick);
        }
    }

    private void boot(Device d) {
        if (chosen) return;
        chosen = true;
        Context app = getApplicationContext();
        Runnable open = () -> {
            startActivity(new Intent(app, MainActivity.class).putExtra(CHOSEN, true)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK));
            finish();
            overridePendingTransition(0, 0);
        };
        if (d == Device.current(this)) {
            open.run();
            return;
        }
        new Thread(() -> {
            Kernel.switchTo(app, d);
            runOnUiThread(open);
        }, "boot menu").start();
    }
}
