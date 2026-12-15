// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.Locale;

final class UpdateCheck {
    static final String REPO = "MavrikSB/Xlipse";
    private static final String API = "https://api.github.com/repos/" + REPO + "/releases/";
    static final String BETA_TAG = "beta";
    private static final String PREFS = "update", SKIPPED = "skipped", LATER = "later-version", LATER_UNTIL = "later-until",
            BETA = "beta";
    private static final long LATER_FOR = 24 * 3600 * 1000L;
    private static boolean launched;
    private static Release pending;
    private static java.lang.ref.WeakReference<Activity> showOn = new java.lang.ref.WeakReference<>(null);

    static final class Release {
        final String version, name, notes, download, page;
        final boolean beta;

        Release(String version, String name, String notes, String download, String page, boolean beta) {
            this.version = version;
            this.name = name;
            this.notes = notes;
            this.download = download;
            this.page = page;
            this.beta = beta;
        }
    }

    interface Result {
        void done(Release newer, String error);
    }

    private UpdateCheck() {}

    static void onLaunch(Activity a) {
        if (a == null) return;
        showOn = new java.lang.ref.WeakReference<>(a);
        if (launched) {
            showPending();
            return;
        }
        launched = true;
        final Context app = a.getApplicationContext();
        check(app, (newer, error) -> {
            if (newer == null) return;
            SharedPreferences p = prefs(app);
            if (newer.version.equals(p.getString(SKIPPED, null))) return;
            boolean putOff = newer.beta || newer.version.equals(p.getString(LATER, null));
            if (putOff && System.currentTimeMillis() < p.getLong(LATER_UNTIL, 0)) return;
            pending = newer;
            showPending();
        });
    }

    private static void showPending() {
        Activity a = showOn.get();
        if (pending == null || a == null || a.isFinishing() || a.isDestroyed()) return;
        offer(a, pending, true);
    }

    static boolean beta(Context c) {
        return prefs(c).getBoolean(BETA, false);
    }

    static void setBeta(Context c, boolean on) {
        prefs(c).edit().putBoolean(BETA, on).apply();
    }

    static void check(Context c, Result result) {
        final String current = currentVersion(c);
        final boolean chinese = Locale.getDefault().getLanguage().equals("zh");
        final boolean beta = beta(c);
        Handler main = new Handler(Looper.getMainLooper());
        new Thread(() -> {
            Release newer = null;
            String error = null;
            if (!beta) {
                try {
                    Release latest = fetch("latest", false, current, chinese);
                    if (compare(latest.version, current) > 0) newer = latest;
                } catch (Exception e) {
                    error = reason(e);
                }
            } else {
                int answered = 0;
                for (boolean b : new boolean[]{false, true}) {
                    try {
                        Release r = fetch(b ? "tags/" + BETA_TAG : "latest", b, current, chinese);
                        answered++;
                        if (compareBuild(r.version, current) > 0 && (newer == null || compareBuild(r.version, newer.version) > 0))
                            newer = r;
                    } catch (Exception e) {
                        if (error == null) error = reason(e);
                    }
                }
                if (answered > 0) error = null;
            }
            final Release n = newer;
            final String err = error;
            main.post(() -> result.done(n, err));
        }, "update-check").start();
    }

    private static String reason(Exception e) {
        return e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();
    }

    static void offer(Activity a, Release r, boolean atLaunch) {
        TextView notes = new TextView(a);
        notes.setText(r.notes.isEmpty() ? a.getString(R.string.update_no_notes) : r.notes);
        notes.setTextSize(14);
        notes.setTextColor(a.getColor(R.color.dialog_message));
        notes.setLineSpacing(0f, 1.4f);
        notes.setTextIsSelectable(true);
        int pad = (int) (24 * a.getResources().getDisplayMetrics().density);
        notes.setPadding(pad, pad / 3, pad, 0);
        ScrollView scroll = new ScrollView(a);
        scroll.addView(notes);

        AlertDialog.Builder b = Dialogs.builder(a)
                .setTitle(a.getString(r.beta ? R.string.update_title_beta : R.string.update_title, r.version, currentVersion(a)))
                .setView(scroll);
        if (atLaunch) {
            b.setPositiveButton(R.string.update_download, (d, w) -> {
                pending = null;
                open(a, r.download);
            });
            b.setOnCancelListener(d -> pending = null);
            b.setNegativeButton(R.string.update_later, (d, w) -> {
                pending = null;
                prefs(a).edit().putString(LATER, r.version).putLong(LATER_UNTIL, System.currentTimeMillis() + LATER_FOR).apply();
            });
            if (r.beta) {
                b.setNeutralButton(R.string.update_page, (d, w) -> {
                    pending = null;
                    open(a, r.page);
                });
            } else {
                b.setNeutralButton(R.string.update_skip, (d, w) -> {
                    pending = null;
                    prefs(a).edit().putString(SKIPPED, r.version).apply();
                });
            }
        } else {
            b.setPositiveButton(R.string.update_download, (d, w) -> open(a, r.download));
            b.setNegativeButton(R.string.update_later, null);
            b.setNeutralButton(R.string.update_page, (d, w) -> open(a, r.page));
        }
        b.show();
    }

    static String currentVersion(Context c) {
        try {
            String v = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).versionName;
            return v != null ? v : "0";
        } catch (PackageManager.NameNotFoundException e) {
            return "0";
        }
    }

    static void open(Context c, String url) {
        try {
            c.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (RuntimeException e) {
            android.widget.Toast.makeText(c, url, android.widget.Toast.LENGTH_LONG).show();
        }
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    private static Release fetch(String which, boolean beta, String current, boolean chinese) throws Exception {
        HttpURLConnection h = (HttpURLConnection) new URL(API + which).openConnection();
        h.setConnectTimeout(10_000);
        h.setReadTimeout(15_000);
        h.setRequestProperty("Accept", "application/vnd.github+json");
        h.setRequestProperty("User-Agent", "Xlipse/" + current);
        try {
            int code = h.getResponseCode();
            if (code != 200) throw new java.io.IOException("HTTP " + code);
            JSONObject j = new JSONObject(read(h.getInputStream()));
            String tag = j.getString("tag_name");
            String page = j.optString("html_url", "https://github.com/" + REPO + "/releases/latest");
            String download = page;
            JSONArray assets = j.optJSONArray("assets");
            for (int i = 0; assets != null && i < assets.length(); i++) {
                JSONObject asset = assets.getJSONObject(i);
                if (asset.optString("name").toLowerCase(Locale.ROOT).endsWith(".apk")) {
                    download = asset.optString("browser_download_url", page);
                    break;
                }
            }
            String name = j.optString("name", tag);
            String version = beta ? lastWord(name) : tag;
            if (version.startsWith("v") || version.startsWith("V")) version = version.substring(1);
            if (beta && (version.isEmpty() || !Character.isDigit(version.charAt(0))))
                throw new java.io.IOException("beta without a version: " + name);
            return new Release(version, name, notes(j.optString("body", ""), chinese), download, page, beta);
        } finally {
            h.disconnect();
        }
    }

    private static String lastWord(String s) {
        String t = s.trim();
        return t.substring(t.lastIndexOf(' ') + 1);
    }

    private static String read(InputStream in) throws java.io.IOException {
        try (InputStream i = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = i.read(buf)) > 0; ) out.write(buf, 0, n);
            return out.toString("UTF-8");
        }
    }

    static String notes(String body, boolean chinese) {
        body = body.replace("\r\n", "\n");
        String[] halves = body.split("\n---+\n");
        String part = halves[0];
        if (halves.length > 1) {
            for (String h : halves) {
                if (hasHan(h) == chinese) { part = h; break; }
            }
        }
        StringBuilder out = new StringBuilder();
        for (String line : part.split("\n")) {
            String l = line.trim();
            if (l.matches(">?\\s*\\[![A-Z]+\\]")) continue;
            l = l.replaceFirst("^>\\s?", "")
                    .replaceFirst("^#{1,6}\\s+", "")
                    .replaceFirst("^[-*]\\s+", "• ")
                    .replaceAll("\\[([^\\]]+)\\]\\([^)]+\\)", "$1")
                    .replace("**", "")
                    .replace("`", "");
            if (l.isEmpty() && (out.length() == 0 || out.toString().endsWith("\n\n"))) continue;
            out.append(l).append('\n');
        }
        return out.toString().trim();
    }

    private static boolean hasHan(String s) {
        for (int i = 0; i < s.length(); i++)
            if (Character.UnicodeScript.of(s.charAt(i)) == Character.UnicodeScript.HAN) return true;
        return false;
    }

    static int compare(String a, String b) {
        String[] x = a.split("[^0-9]+"), y = b.split("[^0-9]+");
        for (int i = 0; i < Math.max(x.length, y.length); i++) {
            long p = i < x.length && !x[i].isEmpty() ? Long.parseLong(x[i]) : 0;
            long q = i < y.length && !y[i].isEmpty() ? Long.parseLong(y[i]) : 0;
            if (p != q) return p < q ? -1 : 1;
        }
        return 0;
    }

    private static String release(String version) {
        int dash = version.indexOf('-');
        return dash < 0 ? version : version.substring(0, dash);
    }

    static int compareBuild(String a, String b) {
        int c = compare(a, b);
        return c != 0 ? c : Long.compare(commitsAfter(a), commitsAfter(b));
    }

    private static long commitsAfter(String version) {
        String[] parts = version.split("-");
        return parts.length > 1 && parts[1].matches("[0-9]{1,18}") ? Long.parseLong(parts[1]) : 0;
    }
}
