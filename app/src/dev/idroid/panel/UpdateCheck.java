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
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Locale;

final class UpdateCheck {
    static final String REPO = UpdateSite.REPO;
    private static final String API = "https://api.github.com/repos/" + REPO + "/releases/";
    static final String BETA_TAG = UpdateSite.BETA_TAG;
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
        final boolean chinese = AppLanguage.locale(c).getLanguage().equals("zh");
        final boolean beta = beta(c);
        Handler main = new Handler(Looper.getMainLooper());
        new Thread(() -> {
            Release newer = null;
            String error = null;
            boolean ofApi = false;
            try {
                newer = site(c, current, chinese, beta);
            } catch (IOException | RuntimeException e) {
                ofApi = true;
                android.util.Log.w("iDroid", "update check: the site's answer is not read (" + e + "); the API is asked");
                try {
                    newer = api(current, chinese, beta);
                } catch (Limited x) {
                    error = c.getString(R.string.update_rate_limited);
                } catch (Exception x) {
                    error = reason(x);
                }
            }
            android.util.Log.i("iDroid", "update check: " + (newer == null ? "the latest" : newer.version + " is newer")
                    + (ofApi ? " (asked of the API)" : " (asked of the site)"));
            if (error != null) android.util.Log.w("iDroid", "update check: " + error);
            final Release n = newer;
            final String err = error;
            main.post(() -> result.done(n, err));
        }, "update-check").start();
    }

    private static Release site(Context c, String current, boolean chinese, boolean beta) throws IOException {
        String tag = UpdateSite.tagOf(redirect(UpdateSite.latest(), current));
        String version = UpdateSite.versionOfTag(tag);
        if (version == null || version.isEmpty()) throw new IOException("the latest release is not named");
        Release newer = null;
        if (compare(version, current) > 0) {
            Cached cached = kept(c, tag);
            UpdateFeed.Entry e = cached == null ? null : cached.entry;
            if (e == null) {
                FeedAnswer answer = feed(c, null, current);
                e = answer == null ? null : answer.feed.of(tag);
                if (e != null) keep(c, tag, e, answer.etag);
            }
            newer = release(version, e == null ? "" : UpdateFeed.notes(e.html, chinese), tag, false, current);
        }
        if (beta) {
            Cached before = kept(c, BETA_TAG);
            FeedAnswer answer = feed(c, before == null ? null : before.etag, current);
            UpdateFeed.Entry e = answer != null ? answer.feed.of(BETA_TAG) : before == null ? null : before.entry;
            if (answer == null && e == null) {
                answer = feed(c, null, current);
                e = answer == null ? null : answer.feed.of(BETA_TAG);
            }
            if (answer != null && e != null) keep(c, BETA_TAG, e, answer.etag);
            Release build = e == null ? null : build(e, current, chinese);
            if (build != null && compareBuild(build.version, current) > 0
                    && (newer == null || compareBuild(build.version, newer.version) > 0)) newer = build;
        }
        if (newer != null) {
            String apk = newer.download;
            if (apk.endsWith(".apk") && !exists(apk, current)) newer = new Release(newer.version, newer.name, newer.notes, newer.page, newer.page, newer.beta);
        }
        return newer;
    }

    private static Release build(UpdateFeed.Entry e, String current, boolean chinese) throws IOException {
        String version = UpdateSite.versionOfTitle(e.title);
        if (version.isEmpty() || !Character.isDigit(version.charAt(0)))
            throw new IOException("beta without a version: " + e.title);
        return release(version, UpdateFeed.notes(e.html, chinese), BETA_TAG, true, current);
    }

    private static Release release(String version, String notes, String tag, boolean beta, String current) {
        return new Release(version, "Xlipse " + version, notes, UpdateSite.asset(tag), UpdateSite.page(tag), beta);
    }

    private static boolean exists(String url, String current) {
        try {
            HttpURLConnection h = open(url, current);
            h.setRequestMethod("HEAD");
            try {
                return h.getResponseCode() == 200;
            } finally {
                h.disconnect();
            }
        } catch (IOException e) {
            return false;
        }
    }

    private static String redirect(String url, String current) throws IOException {
        HttpURLConnection h = open(url, current);
        h.setInstanceFollowRedirects(false);
        try {
            int code = h.getResponseCode();
            if (code != 302 && code != 301 && code != 307) throw new IOException("HTTP " + code);
            return h.getHeaderField("Location");
        } finally {
            h.disconnect();
        }
    }

    private static final class FeedAnswer {
        final UpdateFeed feed;
        final String etag;

        FeedAnswer(UpdateFeed feed, String etag) {
            this.feed = feed;
            this.etag = etag;
        }
    }

    private static FeedAnswer feed(Context c, String etag, String current) throws IOException {
        HttpURLConnection h = open(UpdateSite.feed(), current);
        if (etag != null) h.setRequestProperty("If-None-Match", etag);
        try {
            int code = h.getResponseCode();
            if (code == 304 && etag != null) return null;
            if (code != 200) throw new IOException("HTTP " + code);
            UpdateFeed feed;
            try (InputStream in = h.getInputStream()) {
                byte[] body = UpdateVersion.readBoundedBytes(in, UpdateVersion.MAX_RESPONSE_BYTES);
                feed = UpdateFeed.read(new ByteArrayInputStream(body));
            } catch (IOException e) {
                throw e;
            } catch (Exception e) {
                throw new IOException("the feed is not read", e);
            }
            String answer = h.getHeaderField("ETag");
            return new FeedAnswer(feed, answer);
        } finally {
            h.disconnect();
        }
    }

    private static final Object cacheLock = new Object();

    private static final class Cached {
        final UpdateFeed.Entry entry;
        final String etag;

        Cached(UpdateFeed.Entry entry, String etag) {
            this.entry = entry;
            this.etag = etag;
        }
    }

    private static Cached kept(Context c, String tag) throws IOException {
        String name = UpdateVersion.cacheFileName(tag);
        if (name == null) return null;
        synchronized (cacheLock) {
            Path p = new File(new File(Kernel.home(c), "update-feed"), name).toPath();
            if (!Files.isRegularFile(p, LinkOption.NOFOLLOW_LINKS)) return null;
            if (Files.size(p) > UpdateVersion.MAX_CACHE_BYTES) return null;
            String all;
            try (InputStream in = Files.newInputStream(p, LinkOption.NOFOLLOW_LINKS)) {
                all = UpdateVersion.readBounded(in, UpdateVersion.MAX_CACHE_BYTES);
            } catch (UpdateVersion.TooLargeException ignored) {
                return null;
            }
            int etag = all.indexOf('\n'), title = all.indexOf('\n', etag + 1), link = all.indexOf('\n', title + 1);
            if (etag < 0 || title < 0 || link < 0) return null;
            return new Cached(new UpdateFeed.Entry(all.substring(title + 1, link), all.substring(etag + 1, title), all.substring(link + 1)),
                    all.substring(0, etag));
        }
    }

    private static void keep(Context c, String tag, UpdateFeed.Entry e, String etag) throws IOException {
        String name = UpdateVersion.cacheFileName(tag);
        if (name == null) throw new IOException("invalid update tag");
        synchronized (cacheLock) {
            Path dir = new File(Kernel.home(c), "update-feed").toPath();
            Files.createDirectories(dir);
            Path target = dir.resolve(name);
            String payload = UpdateVersion.singleLine(etag) + "\n"
                    + UpdateVersion.singleLine(e.title) + "\n"
                    + UpdateVersion.singleLine(e.link) + "\n"
                    + (e.html == null ? "" : e.html);
            byte[] bytes = payload.getBytes(java.nio.charset.StandardCharsets.UTF_8);
            if (bytes.length > UpdateVersion.MAX_CACHE_BYTES) return;
            Path next = Files.createTempFile(dir, name + ".", ".new");
            boolean moved = false;
            try {
                Files.write(next, bytes);
                try {
                    Files.move(next, target, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
                } catch (AtomicMoveNotSupportedException ignored) {
                    Files.move(next, target, StandardCopyOption.REPLACE_EXISTING);
                }
                moved = true;
            } finally {
                if (!moved) Files.deleteIfExists(next);
            }
        }
    }

    private static HttpURLConnection open(String url, String current) throws IOException {
        HttpURLConnection h = (HttpURLConnection) new URL(url).openConnection();
        h.setConnectTimeout(10_000);
        h.setReadTimeout(15_000);
        h.setRequestProperty("User-Agent", "Xlipse/" + current);
        return h;
    }

    private static Release api(String current, boolean chinese, boolean beta) throws Exception {
        if (!beta) {
            Release latest = fetch("latest", false, current, chinese);
            return compare(latest.version, current) > 0 ? latest : null;
        }
        Release newer = null;
        Exception failure = null;
        int answered = 0;
        for (boolean b : new boolean[] {false, true}) {
            try {
                Release r = fetch(b ? "tags/" + BETA_TAG : "latest", b, current, chinese);
                answered++;
                if (compareBuild(r.version, current) > 0 && (newer == null || compareBuild(r.version, newer.version) > 0))
                    newer = r;
            } catch (Exception e) {
                if (failure == null) failure = e;
            }
        }
        if (answered == 0 && failure != null) throw failure;
        return newer;
    }

    private static final class Limited extends Exception { }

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
        AlertDialog.Builder b = Dialogs.builder(a)
                .setTitle(a.getString(r.beta ? R.string.update_title_beta : R.string.update_title, r.version, currentVersion(a)))
                .setView(notes);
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
            if ((code == 403 || code == 429) && "0".equals(h.getHeaderField("X-RateLimit-Remaining"))) throw new Limited();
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
            return UpdateVersion.readBounded(i, UpdateVersion.MAX_RESPONSE_BYTES);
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
        return UpdateVersion.compare(a, b);
    }

    static int compareBuild(String a, String b) {
        return UpdateVersion.compareBuild(a, b);
    }
}
