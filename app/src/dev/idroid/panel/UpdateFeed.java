// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.w3c.dom.NodeList;
import org.xml.sax.InputSource;

import java.io.ByteArrayInputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;

import javax.xml.parsers.DocumentBuilder;
import javax.xml.parsers.DocumentBuilderFactory;

final class UpdateFeed {
    static final class Entry {
        final String link, title, html;

        Entry(String link, String title, String html) {
            this.link = link;
            this.title = title;
            this.html = html;
        }
    }

    final List<Entry> entries = new ArrayList<>();

    static UpdateFeed read(InputStream in) throws Exception {
        DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
        factory.setExpandEntityReferences(false);
        feature(factory, "http://apache.org/xml/features/disallow-doctype-decl", true);
        feature(factory, "http://xml.org/sax/features/external-general-entities", false);
        feature(factory, "http://xml.org/sax/features/external-parameter-entities", false);
        feature(factory, "http://apache.org/xml/features/nonvalidating/load-external-dtd", false);
        DocumentBuilder builder = factory.newDocumentBuilder();
        builder.setEntityResolver((id, system) -> new InputSource(new ByteArrayInputStream(new byte[0])));
        Document document = builder.parse(new InputSource(in));
        UpdateFeed feed = new UpdateFeed();
        Element root = document.getDocumentElement();
        if (root == null) return feed;
        NodeList entries = root.getElementsByTagName("entry");
        for (int i = 0; i < entries.getLength() && i < 20; i++) {
            Element e = (Element) entries.item(i);
            String link = null;
            NodeList links = e.getElementsByTagName("link");
            for (int j = 0; j < links.getLength(); j++) {
                Element l = (Element) links.item(j);
                if ("alternate".equals(l.getAttribute("rel"))) link = l.getAttribute("href");
            }
            feed.entries.add(new Entry(link, text(e, "title"), text(e, "content")));
        }
        return feed;
    }

    private static void feature(DocumentBuilderFactory factory, String name, boolean value) {
        try {
            factory.setFeature(name, value);
        } catch (Exception ignored) {
        }
    }

    private static String text(Element e, String name) {
        NodeList nodes = e.getElementsByTagName(name);
        return nodes.getLength() == 0 ? "" : nodes.item(0).getTextContent().trim();
    }

    Entry of(String tag) {
        for (Entry e : entries) if (UpdateSite.isPage(e.link, tag)) return e;
        return null;
    }

    static String notes(String html, boolean chinese) {
        String[] halves = html == null ? new String[0] : html.split("(?i)<hr[^>]*>");
        String part = halves.length > 0 ? halves[0] : "";
        if (halves.length > 1) for (String h : halves) if (hasHan(plain(h)) == chinese) part = h;
        return plain(part);
    }

    private static String plain(String html) {
        final String line = "\u0001", bullet = "\u0002";
        String t = html.replaceAll("(?i)<br\\s*/?>", line)
                .replaceAll("(?i)<li\\s*>", " " + bullet)
                .replaceAll("(?i)</(p|li|ul|ol|h[1-6]|div|pre|blockquote)>", line)
                .replaceAll("<[^>]+>", "")
                .replace("&nbsp;", " ").replace("&lt;", "<").replace("&gt;", ">")
                .replace("&quot;", "\"").replace("&#39;", "'").replace("&amp;", "&")
                .replaceAll("[ \\t\\r\\n]+", " ")
                .replace(bullet, "• ")
                .replaceAll("•\\s+", "• ");
        StringBuilder out = new StringBuilder();
        for (String l : t.split(line)) {
            String s = l.trim();
            if (s.isEmpty() && (out.length() == 0 || out.toString().endsWith("\n\n"))) continue;
            out.append(s).append('\n');
        }
        return out.toString().trim();
    }

    static boolean hasHan(String s) {
        for (int i = 0; i < s.length(); i++)
            if (Character.UnicodeScript.of(s.charAt(i)) == Character.UnicodeScript.HAN) return true;
        return false;
    }
}
