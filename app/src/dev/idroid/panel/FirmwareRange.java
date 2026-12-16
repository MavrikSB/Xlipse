
package dev.idroid.panel;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;


final class FirmwareRange {
    private static final Pattern RANGE = Pattern.compile("bytes +([0-9]+)-([0-9]+)/([0-9]+|\\*)",
            Pattern.CASE_INSENSITIVE);
    private static final Pattern UNSATISFIED = Pattern.compile("bytes +\\*/([0-9]+)",
            Pattern.CASE_INSENSITIVE);



    static String requestHeader(long from, long to) {
        if (from < 0 || to < from)
            throw new IllegalArgumentException("invalid firmware byte range: " + from + "-" + to);
        return "bytes=" + from + "-" + to;
    }


    static long tailStart(long size, int maxBytes) {
        if (size <= 0 || maxBytes <= 0)
            throw new IllegalArgumentException("invalid firmware tail: size=" + size + " max=" + maxBytes);
        return Math.max(0L, size - maxBytes);
    }



    static String singleContentRange(Map<String, List<String>> headers) {
        String value = null;
        for (Map.Entry<String, List<String>> field : headers.entrySet()) {
            if (!"Content-Range".equalsIgnoreCase(field.getKey())) continue;
            if (value != null || field.getValue().size() != 1) return null;
            value = field.getValue().get(0);
        }
        return value;
    }


    static boolean sameArchive(String header, long size, long from, long to) throws IOException {
        if (from < 0 || to < from)
            throw new IllegalArgumentException("invalid firmware byte range: " + from + "-" + to);
        Matcher range = RANGE.matcher(header == null ? "" : header.trim());
        if (!range.matches()) throw new IOException("invalid firmware Content-Range");
        try {
            if (!"*".equals(range.group(3)) && Long.parseLong(range.group(3)) != size) return false;
            if (Long.parseLong(range.group(1)) != from || Long.parseLong(range.group(2)) != to)
                throw new IOException("unexpected firmware byte range");
            return true;
        } catch (NumberFormatException e) {
            throw new IOException("invalid firmware Content-Range", e);
        }
    }


    static boolean unsatisfiedSameArchive(String header, long size) {
        Matcher range = UNSATISFIED.matcher(header == null ? "" : header.trim());
        if (!range.matches()) return true;
        try {
            return Long.parseLong(range.group(1)) == size;
        } catch (NumberFormatException e) {
            return true;
        }
    }



    static byte[] metadata(InputStream in, int count) throws IOException {
        byte[] data = new byte[count];
        new DataInputStream(in).readFully(data);
        return data;
    }
}
