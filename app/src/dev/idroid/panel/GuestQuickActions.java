// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.app.Dialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.ConnectivityManager;
import android.net.NetworkCapabilities;
import android.os.Build;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

final class GuestQuickActions {
    static final String ACTION = "dev.idroid.panel.GUEST_QUICK_ACTIONS";
    private final MainActivity activity;
    private final PanelView panel;
    private final Ui ui;
    private final SharedPreferences prefs;
    private final SharedPreferences.OnSharedPreferenceChangeListener changed = (p, key) -> {
        if (QuickButton.ENABLED.equals(key)) updateButton();
    };
    private QuickButton floating;
    private boolean active;
    private Dialog dialog;
    private boolean restarting;

    GuestQuickActions(MainActivity activity, PanelView panel) {
        this.panel = panel;
        this.activity = activity;
        ui = new Ui(activity);
        prefs = activity.getSharedPreferences("panel", Context.MODE_PRIVATE);
    }

    void setActive(boolean active) {
        this.active = active;
        if (active) prefs.registerOnSharedPreferenceChangeListener(changed);
        else {
            prefs.unregisterOnSharedPreferenceChangeListener(changed);
            close();
        }
        updateButton();
    }

    private void updateButton() {
        boolean show = active && !restarting && dialog == null && prefs.getBoolean(QuickButton.ENABLED, false);
        if (show && floating == null) {
            floating = new QuickButton(activity, prefs, floatingBackground(), this::show, panel::home);
            floating.attach(activity.findViewById(android.R.id.content));
        }
        if (floating != null) floating.setVisibility(show ? View.VISIBLE : View.GONE);
    }

    private void close() {
        if (dialog != null) dialog.dismiss();
        dialog = null;
    }

    private int dp(int size) {
        return ui.dp(size);
    }

    private static final int SURFACE = 0xf51c1c1e, TILE = 0xff2c2c2e, TILE_PRESSED = 0x33ffffff;

    private static GradientDrawable fill(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(radius);
        return g;
    }

    private GradientDrawable floatingBackground() {
        GradientDrawable g = fill(0xe62c2c2e, dp(24));
        g.setStroke(dp(1), 0x1fffffff);
        return g;
    }

    private LinearLayout tile(LinearLayout row, int icon, int label, int tint) {
        return tile(new LinearLayout(activity), row, icon, label, tint);
    }

    private LinearLayout tile(LinearLayout t, LinearLayout row, int icon, int label, int tint) {
        t.setGravity(Gravity.CENTER_VERTICAL);
        t.setPadding(dp(14), 0, dp(10), 0);
        t.setBackground(new RippleDrawable(ColorStateList.valueOf(TILE_PRESSED), fill(TILE, dp(16)), null));
        t.setClickable(true);
        t.setFocusable(true);
        t.setContentDescription(activity.getString(label));
        ImageView i = new ImageView(activity);
        i.setImageResource(icon);
        i.setColorFilter(tint);
        t.addView(i, new LinearLayout.LayoutParams(dp(20), dp(20)));
        TextView name = new TextView(activity);
        name.setText(label);
        name.setTextSize(14);
        name.setTextColor(ui.textPrimary);
        name.setMaxLines(2);
        LinearLayout.LayoutParams np = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1);
        np.leftMargin = dp(12);
        t.addView(name, np);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(60), 1);
        lp.setMargins(dp(4), dp(4), dp(4), dp(4));
        row.addView(t, lp);
        return t;
    }

    private LinearLayout row(LinearLayout parent) {
        LinearLayout row = new LinearLayout(activity);
        parent.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        return row;
    }

    private LinearLayout button(LinearLayout row, int icon, int label, Runnable action) {
        LinearLayout b = tile(row, icon, label, ui.textPrimary);
        b.setOnClickListener(v -> { close(); action.run(); });
        return b;
    }

    private void unavailable() {
        Toast.makeText(activity, R.string.nav_unavailable, Toast.LENGTH_SHORT).show();
    }

    private void guest(char command) {
        if (!Installer.quickAction(activity, (byte)command)) unavailable();
    }

    private void mediaOutput() {
        try {
            if (android.media.MediaRouter2.getInstance(activity).showSystemOutputSwitcher()) return;
        } catch (SecurityException denied) {
            
        }
        unavailable();
    }


    private NetworkCapabilities capabilities() {
        ConnectivityManager cm = activity.getSystemService(ConnectivityManager.class);
        return cm.getNetworkCapabilities(cm.getActiveNetwork());
    }

    private String network(NetworkCapabilities n) {
        if (n == null) return activity.getString(R.string.nav_offline);
        String transport = n.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ? "Wi-Fi"
                : n.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) ? activity.getString(R.string.nav_mobile)
                : n.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET) ? activity.getString(R.string.nav_ethernet) : activity.getString(R.string.nav_network);
        if (n.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) transport += " · VPN";
        return transport + " · " + activity.getString(n.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)
                ? R.string.nav_online : R.string.nav_limited);
    }

    void show() {
        if (restarting || (dialog != null && dialog.isShowing())) return;
        dialog = new Dialog(activity);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(12), dp(18), dp(12), dp(12));
        TextView title = new TextView(activity);
        title.setText(R.string.nav_title);
        title.setTextSize(17);
        title.setTypeface(android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL));
        title.setTextColor(ui.textPrimary);
        title.setPadding(dp(6), 0, dp(6), 0);
        box.addView(title);
        TextView net = new TextView(activity);
        net.setTextSize(13);
        net.setTextColor(ui.textSecondary);
        net.setCompoundDrawablePadding(dp(8));
        net.setPadding(dp(6), dp(4), dp(6), dp(10));
        box.addView(net);
        Runnable refresh = new Runnable() {
            public void run() {
                NetworkCapabilities n = capabilities();
                int dot = n == null ? ui.error
                        : n.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) ? ui.ok : ui.warn;
                GradientDrawable d = fill(dot, dp(4));
                d.setSize(dp(8), dp(8));
                net.setCompoundDrawablesRelativeWithIntrinsicBounds(d, null, null, null);
                net.setText("Android · " + network(n));
                net.postDelayed(this, 2000);
            }
        };
        refresh.run();
        dialog.setOnDismissListener(d -> {
            net.removeCallbacks(refresh);
            if (d == dialog) dialog = null;
            updateButton();
        });
        LinearLayout navigation = row(box);
        button(navigation, R.drawable.ic_tray_back, R.string.nav_back, () -> {
            if (panel.backStart(0, panel.getHeight() / 2f)) panel.backEnd(true);
        });
        button(navigation, R.drawable.ic_tray_switcher, R.string.nav_switcher, panel::appSwitcher);
        LinearLayout top = row(box);
        button(top, R.drawable.nav_home, R.string.nav_home, activity::pressHome);
        LinearLayout control = button(top, R.drawable.nav_control, R.string.nav_control, () -> guest('C'));
        control.setContentDescription(activity.getString(R.string.nav_control_hint));
        control.setOnLongClickListener(v -> { close(); guest('N'); return true; });
        LinearLayout middle = row(box);
        button(middle, R.drawable.nav_assist, R.string.nav_enable_assist, () -> guest('E'));
        button(middle, R.drawable.nav_wifi, R.string.nav_wifi, () -> guest('W'));
        button(middle, R.drawable.nav_location, R.string.nav_location, () -> guest('L'));
        if (Build.VERSION.SDK_INT >= 34)
            button(row(box), R.drawable.nav_output, R.string.nav_output, this::mediaOutput);
        LinearLayout bottom = row(box);
        button(bottom, R.drawable.nav_switch, R.string.nav_switch,
                () -> activity.startActivity(new Intent(activity, SettingsActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)));
        tile(new HoldPower(), row(box), R.drawable.nav_restart, R.string.nav_restart, ui.error);
        android.widget.ScrollView scroll = new android.widget.ScrollView(activity);
        scroll.addView(box);
        dialog.setContentView(scroll);
        Window w = dialog.getWindow();
        w.setBackgroundDrawable(fill(SURFACE, dp(24)));
        w.setLayout(Math.min(dp(320), activity.getResources().getDisplayMetrics().widthPixels - dp(32)),
                android.view.ViewGroup.LayoutParams.WRAP_CONTENT);
        dialog.show();
        updateButton();
    }

    private void restart() {
        if (restarting) return;
        restarting = true;
        close();
        Context app = activity.getApplicationContext();
        new Thread(() -> {
            Kernel.restartPhone(app);
            activity.runOnUiThread(() -> {
                if (!activity.isFinishing() && !activity.isDestroyed()) activity.recreate();
            });
        }, "restart guest").start();
    }

    private final class HoldPower extends LinearLayout {
        private static final long HOLD_MS = 1200;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private long since;
        private final Runnable fire = () -> {
            if (since == 0 || !isShown()) return;
            cancel();
            performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
            restart();
        };

        HoldPower() {
            super(activity);
            setOnClickListener(v -> new android.app.AlertDialog.Builder(activity)
                    .setMessage(R.string.nav_confirm_restart)
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(R.string.nav_restart, (d, which) -> restart()).show());
        }

        @Override public CharSequence getContentDescription() {
            return activity.getString(R.string.nav_restart_hint);
        }

        private void cancel() {
            since = 0;
            removeCallbacks(fire);
            setPressed(false);
            invalidate();
        }

        @Override protected void onDetachedFromWindow() { cancel(); super.onDetachedFromWindow(); }

        @Override public boolean onTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    since = SystemClock.uptimeMillis();
                    drawableHotspotChanged(e.getX(), e.getY());
                    setPressed(true);
                    postDelayed(fire, HOLD_MS);
                    invalidate();
                    break;
                case MotionEvent.ACTION_MOVE:
                    if (e.getX() < 0 || e.getY() < 0 || e.getX() >= getWidth() || e.getY() >= getHeight()) cancel();
                    break;
                case MotionEvent.ACTION_UP:
                    boolean tap = since != 0;
                    cancel();
                    if (tap) performClick();
                    break;
                default: cancel();
            }
            return true;
        }

        @Override protected void dispatchDraw(Canvas c) {
            super.dispatchDraw(c);
            if (since == 0) return;
            float f = Math.min(1f, (SystemClock.uptimeMillis() - since) / (float) HOLD_MS);
            float h = dp(3), inset = dp(14), y = getHeight() - dp(7);
            paint.setColor(ui.error);
            c.drawRoundRect(inset, y - h, inset + (getWidth() - 2 * inset) * f, y, h / 2, h / 2, paint);
            postInvalidateOnAnimation();
        }
    }
}
