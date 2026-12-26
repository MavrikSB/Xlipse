// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.net.URI;
import java.net.URISyntaxException;

final class UpdateSite {
    static final String REPO = "MavrikSB/Xlipse";
    static final String BETA_TAG = "beta";
    private static final String SITE = "https://github.com/" + REPO;

    private UpdateSite() { }

    static String latest() {
        return SITE + "/releases/latest";
    }

    static String feed() {
        return SITE + "/releases.atom";
    }

    static String page(String tag) {
        return SITE + "/releases/tag/" + tag;
    }

    static String asset(String tag) {
        return SITE + "/releases/download/" + tag + "/Xlipse-" + tag.replace('/', '-') + ".apk";
    }

    static String tagOf(String location) {
        if (location == null) return null;
        try {
            URI uri = new URI(location);
            if (uri.isAbsolute()) {
                String authority = uri.getRawAuthority();
                if (!"https".equalsIgnoreCase(uri.getScheme())
                        || authority == null || !authority.matches("[A-Za-z0-9.:]+")
                        || !("github.com".equalsIgnoreCase(authority)
                        || "github.com:443".equalsIgnoreCase(authority))) return null;
            } else if (!location.startsWith("/") || location.startsWith("//")) {
                return null;
            }
            String prefix = "/" + REPO + "/releases/tag/";
            String path = uri.getRawPath();
            if (path == null || !path.startsWith(prefix)) return null;
            String tag = path.substring(prefix.length());
            while (tag.endsWith("/")) tag = tag.substring(0, tag.length() - 1);
            if (tag.isEmpty()) return null;
            String[] rawParts = tag.split("/", -1);
            for (String raw : rawParts) {
                if (raw.isEmpty() || raw.equals(".") || raw.equals("..")) return null;
                if (raw.indexOf('%') >= 0 && raw.toLowerCase(java.util.Locale.ROOT).contains("%2f")) return null;
            }
            String[] parts = uri.getPath().substring(prefix.length()).split("/");
            if (parts.length == 0 || parts.length != rawParts.length) return null;
            for (String part : parts) {
                if (part.isEmpty() || part.equals(".") || part.equals("..")) return null;
                for (int i = 0; i < part.length(); i++) {
                    char c = part.charAt(i);
                    if (c == '\\' || c < 0x20 || c == 0x7f
                            || Character.isWhitespace(c) || Character.isSpaceChar(c)) return null;
                }
            }
            return tag;
        } catch (URISyntaxException e) {
            return null;
        }
    }

    static String versionOfTag(String tag) {
        if (tag == null) return null;
        return tag.startsWith("v") || tag.startsWith("V") ? tag.substring(1) : tag;
    }

    static String versionOfTitle(String title) {
        if (title == null) return "";
        String t = title.trim();
        String last = t.substring(t.lastIndexOf(' ') + 1);
        return last.startsWith("v") || last.startsWith("V") ? last.substring(1) : last;
    }

    static boolean isPage(String link, String tag) {
        return link != null && link.equals(page(tag));
    }
}
