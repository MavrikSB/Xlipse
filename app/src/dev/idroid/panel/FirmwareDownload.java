// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.NetworkCapabilities;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import java.util.zip.CRC32;
import java.util.zip.Inflater;
import java.util.zip.InflaterInputStream;
import java.util.zip.ZipException;

final class FirmwareDownload {
    private static final String TAG = "iDroid";

    static long total(Context c) {
        return Device.current(c).downloadTotal();
    }

    enum Phase { IDLE, CONNECTING, DOWNLOADING, WAITING, VERIFYING, PAUSED, DONE, FAILED }

    static final class Status {
        volatile Phase phase = Phase.IDLE;
        volatile long total;
        volatile long done;
        volatile double speed;
        volatile int retryIn;
        volatile boolean metered;
        volatile String error;
        volatile boolean noSpace;
    }

    static final Status status = new Status();

    private static final long CHUNK = 32L << 20;

    private final Context context;
    private final Device device;
    private final int rangeConnections;
    private final int connectTimeoutMs;
    private final int readTimeoutMs;
    private final long deadlineNanos;
    private final boolean anyNetwork;
    private volatile boolean stopped;
    private volatile boolean timedOut;
    private final Set<HttpURLConnection> connections = Collections.synchronizedSet(new HashSet<>());
    private String etag;

    FirmwareDownload(Context c, boolean anyNetwork) {
        context = c.getApplicationContext();
        device = Device.current(context);
        rangeConnections = FirmwareConnectionChooser.get(context);
        connectTimeoutMs = 20000;
        readTimeoutMs = 30000;
        deadlineNanos = 0;
        this.anyNetwork = anyNetwork;
    }

    private FirmwareDownload(Device device, int connectTimeoutMs, int readTimeoutMs, long deadlineNanos) {
        this.context = null;
        this.device = device;
        this.rangeConnections = 1;
        this.connectTimeoutMs = connectTimeoutMs;
        this.readTimeoutMs = readTimeoutMs;
        this.deadlineNanos = deadlineNanos;
        this.anyNetwork = true;
    }

    static boolean metered(Context c) {
        try {
            ConnectivityManager cm = c.getSystemService(ConnectivityManager.class);
            NetworkCapabilities caps = cm.getNetworkCapabilities(cm.getActiveNetwork());
            return caps != null && !caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)
                    && (!caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)
                        || caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR));
        } catch (RuntimeException e) {
            return false;
        }
    }

    static File dir(Context c) {
        return new File(Kernel.home(c), "firmware");
    }

    static File dir(Context c, Device device) {
        return new File(device.home(c), "firmware");
    }

    static File file(Context c, String member) {
        return file(dir(c), member);
    }

    private static File file(File dir, String member) {
        return new File(dir, member.substring(member.lastIndexOf('/') + 1));
    }

    private static File part(Context c, String member) {
        return part(dir(c), member);
    }

    private static File part(File dir, String member) {
        return new File(file(dir, member).getPath() + ".part");
    }

    private static File chunks(Context c, String member) {
        return chunks(dir(c), member);
    }

    private static File chunks(File dir, String member) {
        return new File(file(dir, member).getPath() + ".part.chunks");
    }

    private static long chunkSize(long size, int i) {
        return Math.min(size, (i + 1) * CHUNK) - i * CHUNK;
    }

    private static long[] chunksGot(File dir, String member, long size) throws Failed {
        File part = part(dir, member), list = chunks(dir, member);
        long[] got = new long[(int) ((size + CHUNK - 1) / CHUNK)];
        if (!part.exists()) return got;
        long have = part.length();
        if (have > size) return got;
        if (!list.exists()) {
            for (int i = 0; i < got.length; i++) got[i] = Math.max(0, Math.min(chunkSize(size, i), have - i * CHUNK));
            return got;
        }
        String text;
        try {
            text = new String(readAll(list), StandardCharsets.US_ASCII);
        } catch (IOException e) {
            Failed failure = new Failed("cannot read " + list.getName(), isNoSpace(e));
            failure.initCause(e);
            throw failure;
        }
        for (String line : text.substring(0, text.lastIndexOf('\n') + 1).split("\n")) {
            try {
                int plus = line.indexOf('+');
                int i = Integer.parseInt(plus < 0 ? line : line.substring(0, plus));
                if (i < 0 || i >= got.length) continue;
                long n = plus < 0 ? chunkSize(size, i) : Long.parseLong(line.substring(plus + 1));
                if (n >= 0 && n <= chunkSize(size, i)) {
                    got[i] = Math.max(got[i], Math.min(n, have - i * CHUNK));
                }
            } catch (NumberFormatException e) {
            }
        }
        return got;
    }

    private static long bytes(long[] got) {
        long n = 0;
        for (long g : got) n += g;
        return n;
    }

    static boolean hasDownload(Context c) {
        for (String m : Device.current(c).members)
            if (file(c, m).exists() || part(c, m).exists() || chunks(c, m).exists()) return true;
        return false;
    }

    static boolean downloaded(Context c, Device device) {
        File dir = dir(c, device);
        for (String m : device.members) if (!file(dir, m).exists()) return false;
        return true;
    }

    static boolean downloaded(Context c) {
        for (String m : Device.current(c).members) if (!file(c, m).exists()) return false;
        return true;
    }

    static long have(Context c) {
        return have(Device.current(c), dir(c));
    }

    private static long have(Device device, File dir) {
        long n = 0;
        for (int i = 0; i < device.members.length; i++) {
            String m = device.members[i];
            long size = device.sizes[i];
            try {
                n += file(dir, m).exists() ? size : bytes(chunksGot(dir, m, size));
            } catch (Failed unreadable) {
            }
        }
        return n;
    }

    File firmwareDir() {
        if (context == null)
            throw new IllegalStateException("a download built for one member has no firmware directory");
        return dir(context, device);
    }

    static void delete(Context c) {
        for (String m : Device.current(c).members) deleteMember(c, m);
        status.phase = Phase.IDLE;
        status.total = 0;
        status.done = 0;
    }

    static boolean deleteMember(Context c, String member) {
        File list = chunks(c, member);
        File part = part(c, member);
        boolean deleted = true;
        for (File f : new File[] {part, new File(part.getPath() + ".inflated"), list, new File(list.getPath() + ".new"), file(c, member)}) {
            if (!f.delete() && f.exists()) {
                Log.w(TAG, "cannot delete " + f);
                deleted = false;
            }
        }
        return deleted;
    }

    void stop() {
        stopped = true;
        disconnectAll();
    }

    private void disconnectAll() {
        HttpURLConnection[] open;
        synchronized (connections) {
            open = connections.toArray(new HttpURLConnection[0]);
        }
        for (HttpURLConnection c : open) c.disconnect();
    }

    private static synchronized void addDone(long n) {
        status.done += n;
    }

    private static final class Stopped extends IOException { }

    private static final class Failed extends IOException {
        final boolean noSpace;

        Failed(String why, boolean noSpace) {
            super(why);
            this.noSpace = noSpace;
        }
    }

    private static final class Metered extends IOException {
        Metered() {
            super("the network is metered now");
        }
    }

    void run() {
        status.total = device.downloadTotal();
        status.error = null;
        status.noSpace = false;
        status.speed = 0;
        status.done = have(device, firmwareDir());
        int wait = 2;
        while (true) {
            status.phase = Phase.CONNECTING;
            File dir = firmwareDir();
            status.done = have(device, dir);
            try {
                dir.mkdirs();
                List<Member> plan = plan();
                for (Member m : plan) {
                    if (file(dir, m.name).exists()) continue;
                    fetch(m);
                    wait = 2;
                }
                status.phase = Phase.DONE;
                return;
            } catch (Stopped e) {
                status.phase = Phase.PAUSED;
                return;
            } catch (Failed e) {
                Log.e(TAG, "firmware download failed", e);
                status.error = e.getMessage();
                status.noSpace = e.noSpace;
                status.phase = Phase.FAILED;
                return;
            } catch (IOException e) {
                if (stopped) {
                    status.phase = Phase.PAUSED;
                    return;
                }
                if (isNoSpace(e)) {
                    status.error = e.getMessage();
                    status.noSpace = true;
                    status.phase = Phase.FAILED;
                    return;
                }
                Log.w(TAG, "firmware download: " + e + "; again in " + wait + " s");
                status.speed = 0;
                status.metered = e instanceof Metered;
                status.phase = Phase.WAITING;
                for (int s = wait; s > 0 && !stopped; s--) {
                    status.retryIn = s;
                    try {
                        Thread.sleep(1000);
                    } catch (InterruptedException x) {
                        stop();
                    }
                }
                if (stopped) {
                    status.phase = Phase.PAUSED;
                    return;
                }
                wait = Math.min(wait * 2, 30);
            }
        }
    }

    private static boolean isNoSpace(IOException e) {
        String m = String.valueOf(e.getMessage());
        return m.contains("ENOSPC") || m.contains("No space left");
    }

    private static final long NO_CRC = -1;

    static final class Member {
        String name;
        int method;
        long crc, size, compressedSize, header;
        long data;
    }

    private List<Member> plan() throws IOException {
        return plan(null);
    }

    private List<Member> plan(String onlyMember) throws IOException {
        etag = null;
        if (device.ota()) {
            if (!"AEA1".equals(new String(get(0, 4), StandardCharsets.US_ASCII)))
                throw new Failed("not an encrypted Apple Archive", false);
            Member m = new Member();
            m.name = device.members[0];
            m.size = m.compressedSize = device.ipswSize;
            m.crc = NO_CRC;
            return Collections.singletonList(m);
        }
        long tailFrom = FirmwareRange.tailStart(device.ipswSize, 65536);
        byte[] tail = get(tailFrom, (int) (device.ipswSize - tailFrom));
        ByteBuffer b = ByteBuffer.wrap(tail).order(ByteOrder.LITTLE_ENDIAN);
        int eocd = FirmwareRange.findEocd(b);
        if (eocd < 0) throw new Failed("not a zip archive", false);
        long cdSize = b.getInt(eocd + 12) & 0xffffffffL, cdOffset = b.getInt(eocd + 16) & 0xffffffffL;
        if (cdOffset == 0xffffffffL || cdSize == 0xffffffffL) {
            int loc = eocd - 20;
            if (loc < 0 || b.getInt(loc) != 0x07064b50) throw new Failed("no ZIP64 end record", false);
            long z = b.getLong(loc + 8);
            byte[] rec = get(z, 56);
            ByteBuffer r = ByteBuffer.wrap(rec).order(ByteOrder.LITTLE_ENDIAN);
            if (r.getInt(0) != 0x06064b50) throw new Failed("bad ZIP64 end record", false);
            cdSize = r.getLong(40);
            cdOffset = r.getLong(48);
        }
        if (cdSize <= 0 || cdSize > (16 << 20)) throw new Failed("central directory of " + cdSize + " bytes", false);
        if (cdOffset < 0 || cdOffset > device.ipswSize || cdSize > device.ipswSize - cdOffset)
            throw new Failed("central directory outside archive", false);
        ByteBuffer cd = ByteBuffer.wrap(get(cdOffset, (int) cdSize)).order(ByteOrder.LITTLE_ENDIAN);
        Set<String> wanted = new HashSet<>();
        if (onlyMember == null) {
            Collections.addAll(wanted, device.members);
        } else {
            wanted.add(onlyMember);
        }
        List<FirmwareRange.ZipEntryInfo> entries;
        try {
            entries = FirmwareRange.parseCentralDirectory(cd, device.ipswSize, wanted);
        } catch (IOException e) {
            throw new Failed(e.getMessage(), false);
        }
        List<Member> plan = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        for (FirmwareRange.ZipEntryInfo entry : entries) {
            for (int i = 0; i < device.members.length; i++) {
                if (device.members[i].equals(entry.name) && (onlyMember == null || onlyMember.equals(entry.name))) {
                    if (!seen.add(entry.name))
                        throw new Failed("duplicate member " + entry.name, false);
                    if (entry.compressedSize != device.sizes[i] || (entry.method != 0 && entry.method != 8))
                        throw new Failed(entry.name + " is not as expected", false);
                    Member m = new Member();
                    m.name = entry.name;
                    m.method = entry.method;
                    m.crc = entry.crc;
                    m.compressedSize = entry.compressedSize;
                    m.size = entry.size;
                    m.header = entry.header;
                    plan.add(m);
                }
            }
        }
        int expected = onlyMember == null ? device.members.length : 1;
        if (plan.size() != expected) throw new Failed("the archive lacks members Xlipse needs", false);
        java.util.Collections.sort(plan, (x, y) -> Long.compare(x.compressedSize, y.compressedSize));
        for (Member m : plan) {
            ByteBuffer h = ByteBuffer.wrap(get(m.header, 30)).order(ByteOrder.LITTLE_ENDIAN);
            try {
                m.data = FirmwareRange.memberDataOffset(h, m.header, m.compressedSize, device.ipswSize);
            } catch (IOException e) {
                throw new Failed(e.getMessage() + ": " + m.name, false);
            }
        }
        return plan;
    }

    static FirmwareDownload forMember(Device device, int connectTimeoutMs, int readTimeoutMs, long deadlineNanos) {
        return new FirmwareDownload(device, connectTimeoutMs, readTimeoutMs, deadlineNanos);
    }

    boolean isStopped() {
        return stopped;
    }

    boolean isTimedOut() {
        return timedOut;
    }

    void fetchMemberResumable(String memberName, File dest) throws IOException {
        final Object watchLock = new Object();
        final boolean[] watchDone = {false};
        Thread watchdog = null;
        if (deadlineNanos != 0) {
            watchdog = new Thread(() -> {
                boolean expired = false;
                synchronized (watchLock) {
                    while (!watchDone[0]) {
                        long remainingNanos = deadlineNanos - System.nanoTime();
                        if (remainingNanos <= 0) {
                            expired = true;
                            break;
                        }
                        long ms = remainingNanos / 1_000_000L;
                        int ns = (int) (remainingNanos % 1_000_000L);
                        try {
                            watchLock.wait(ms, ns);
                        } catch (InterruptedException e) {
                            return;
                        }
                    }
                }
                if (expired) {
                    timedOut = true;
                    stop();
                }
            }, "idroid-member-deadline");
            watchdog.setDaemon(true);
            watchdog.start();
        }
        File part = new File(dest.getPath() + ".part");
        File inflated = new File(dest.getPath() + ".inflated");
        try {
            checkDeadline();
            if (stopped) throw new Stopped();
            Member m = plan(memberName).get(0);
            if (m.method == 8 && m.size > (256L << 20))
                throw new Failed("deflated member of " + m.size + " bytes", false);
            long have = part.isFile() ? part.length() : 0;
            if (have > m.compressedSize) {
                part.delete();
                have = 0;
            }
            if (have < m.compressedSize) {
                HttpURLConnection c = open(m.data + have, m.data + m.compressedSize - 1);
                try {
                    if (stopped) throw new Stopped();
                    checkDeadline();
                    try (InputStream raw = c.getInputStream();
                         FileOutputStream out = new FileOutputStream(part, have > 0)) {
                        byte[] buf = new byte[65536];
                        while (have < m.compressedSize) {
                            if (stopped) throw new Stopped();
                            checkDeadline();
                            int want = (int) Math.min(buf.length, m.compressedSize - have);
                            int n = raw.read(buf, 0, want);
                            if (n < 0) break;
                            if (stopped) throw new Stopped();
                            if (n > 0) {
                                out.write(buf, 0, n);
                                have += n;
                            }
                            checkDeadline();
                        }
                    }
                } finally {
                    connections.remove(c);
                    c.disconnect();
                }
                if (have != m.compressedSize)
                    throw new IOException(m.name + ": connection ended early (" + have + "/" + m.compressedSize + ")");
            }
            if (m.method == 8) {
                inflated.delete();
                long crc;
                try {
                    crc = inflateToFile(part, inflated, m.size);
                } catch (Failed e) {
                    part.delete();
                    throw e;
                }
                if (crc != m.crc) {
                    part.delete();
                    throw new Failed(m.name + ": wrong checksum", false);
                }
                if (dest.exists()) dest.delete();
                if (!inflated.renameTo(dest)) throw new IOException("cannot rename " + inflated);
                part.delete();
            } else {
                long crc = crc(part);
                if (crc != m.crc) {
                    part.delete();
                    throw new Failed(m.name + ": wrong checksum", false);
                }
                if (dest.exists()) dest.delete();
                if (!part.renameTo(dest)) throw new IOException("cannot rename " + part);
            }
        } catch (IOException | RuntimeException e) {
            inflated.delete();
            if (timedOut) throw new IOException("firmware download timed out", e);
            throw e;
        } finally {
            synchronized (watchLock) {
                watchDone[0] = true;
                watchLock.notifyAll();
            }
            if (watchdog != null) {
                try { watchdog.join(1000); } catch (InterruptedException e) { Thread.currentThread().interrupt(); }
            }
        }
    }

    void fetch(Member m) throws IOException {
        if (m.method == 8 && m.size > (256L << 20))
            throw new Failed("deflated member of " + m.size + " bytes", false);
        File dir = firmwareDir();
        File part = part(dir, m.name), whole = file(dir, m.name), list = chunks(dir, m.name);
        long size = m.compressedSize;
        long[] got = chunksGot(dir, m.name, size);
        long have = bytes(got);
        if (have == 0) {
            part.delete();
            list.delete();
        }
        long free = Setup.freeStorage(context);
        if (!new File(Kernel.home(context), "setup-ignore-space").exists() && free < size - have + (256L << 20))
            throw new Failed("not enough free storage", true);
        if (have < size) {
            List<Integer> todo = new ArrayList<>();
            for (int i = 0; i < got.length; i++) if (got[i] < chunkSize(size, i)) todo.add(i);
            status.phase = Phase.DOWNLOADING;
            if (!list.exists() || part.length() < size) {
                StringBuilder b = new StringBuilder();
                for (int i = 0; i < got.length; i++)
                    if (got[i] == chunkSize(size, i)) b.append(i).append('\n');
                    else if (got[i] > 0) b.append(i).append('+').append(got[i]).append('\n');
                File next = new File(list.getPath() + ".new");
                try (FileOutputStream o = new FileOutputStream(next)) {
                    o.write(b.toString().getBytes(StandardCharsets.US_ASCII));
                    o.getFD().sync();
                }
                if (!next.renameTo(list)) throw new IOException("cannot rename " + next);
            }
            try (RandomAccessFile file = new RandomAccessFile(part, "rw");
                 FileOutputStream log = FirmwareChunkLog.append(list)) {
                if (file.length() != size) file.setLength(size);
                download(m, file.getChannel(), log, todo, got);
            }
        }
        status.phase = Phase.VERIFYING;
        if (m.method == 8) {
            File inflated = new File(part.getPath() + ".inflated");
            try {
                if (inflateToFile(part, inflated, m.size) != m.crc)
                    throw new Failed(m.name + ": wrong checksum", false);
            } catch (Failed corrupt) {
                inflated.delete();
                part.delete();
                list.delete();
                status.done = have(device, dir);
                throw corrupt;
            } catch (IOException e) {
                inflated.delete();
                throw e;
            }
            if (!inflated.renameTo(whole)) {
                inflated.delete();
                throw new Failed("cannot rename " + inflated, false);
            }
            part.delete();
            list.delete();
            Log.i(TAG, "firmware: " + m.name + " downloaded");
            return;
        } else if (m.crc != NO_CRC && crc(part) != m.crc) {
            addDone(-part.length());
            part.delete();
            list.delete();
            throw new IOException(m.name + ": wrong checksum, downloading it again");
        }
        if (!part.renameTo(whole)) throw new Failed("cannot rename " + part, false);
        list.delete();
        Log.i(TAG, "firmware: " + m.name + " downloaded");
    }

    private void download(Member m, FileChannel out, FileOutputStream log, List<Integer> todo, long[] got)
            throws IOException {
        AtomicInteger next = new AtomicInteger();
        AtomicReference<IOException> failure = new AtomicReference<>();
        int n = Math.min(rangeConnections, todo.size());
        Thread[] workers = new Thread[n];
        for (int w = 0; w < n; w++) {
            workers[w] = new Thread(() -> {
                ByteBuffer buf = ByteBuffer.allocate(128 << 10);
                try {
                    for (int k; (k = next.getAndIncrement()) < todo.size(); ) {
                        if (stopped) throw new Stopped();
                        if (failure.get() != null) return;
                        int i = todo.get(k);
                        for (int attempt = 1; ; attempt++) {
                            try {
                                fetchChunk(m, i, got, out, log, buf, failure);
                                break;
                            } catch (Stopped | Failed e) {
                                throw e;
                            } catch (IOException e) {
                                if (attempt == 3 || failure.get() != null) throw e;
                                Log.w(TAG, "firmware chunk " + i + " of " + m.name + ": " + e + "; again");
                                for (long until = System.nanoTime() + attempt * 1_000_000_000L;
                                     System.nanoTime() < until; ) {
                                    if (stopped) throw new Stopped();
                                    if (failure.get() != null) return;
                                    try {
                                        Thread.sleep(50);
                                    } catch (InterruptedException x) {
                                        throw new Stopped();
                                    }
                                }
                            }
                        }
                    }
                } catch (IOException e) {
                    if (failure.compareAndSet(null, e)) disconnectAll();
                } catch (RuntimeException e) {
                    if (failure.compareAndSet(null, new IOException(e))) disconnectAll();
                }
            }, "iDroid-firmware-" + w);
            workers[w].start();
        }
        long sampleAt = System.nanoTime(), sampleDone = status.done;
        for (Thread t : workers) {
            while (t.isAlive()) {
                try {
                    t.join(1000);
                } catch (InterruptedException e) {
                    stop();
                }
                long now = System.nanoTime();
                if (now - sampleAt >= 1_000_000_000L) {
                    double rate = (status.done - sampleDone) * 1e9 / (now - sampleAt);
                    status.speed = status.speed == 0 ? rate : 0.8 * status.speed + 0.2 * rate;
                    sampleAt = now;
                    sampleDone = status.done;
                }
            }
        }
        if (stopped) throw new Stopped();
        IOException e = failure.get();
        if (e != null) throw e;
    }

    private void fetchChunk(Member m, int i, long[] got, FileChannel out, FileOutputStream log, ByteBuffer buf,
                            AtomicReference<IOException> failure) throws IOException {
        long start = got[i];
        long from = i * CHUNK, to = Math.min(m.compressedSize, from + CHUNK), at = from + start;
        if (at >= to) return;
        if (stopped) throw new Stopped();
        if (failure.get() != null) return;
        Exception ended = null;
        try {
            HttpURLConnection c = open(m.data + at, m.data + to - 1);
            try (InputStream in = c.getInputStream()) {
                byte[] bytes = buf.array();
                for (int n; at < to && (n = in.read(bytes, 0, (int) Math.min(bytes.length, to - at))) > 0; ) {
                    if (stopped) throw new Stopped();
                    if (failure.get() != null) return;
                    buf.clear();
                    buf.limit(n);
                    while (buf.hasRemaining()) at += out.write(buf, at);
                    addDone(n);
                }
            } finally {
                connections.remove(c);
                c.disconnect();
            }
            if (stopped) throw new Stopped();
            if (failure.get() == null && at < to) throw new IOException("the connection ended early");
        } catch (IOException | RuntimeException e) {
            ended = e;
            throw e;
        } finally {
            if (at > from + start) {
                try {
                    out.force(false);
                    String line = at == to ? i + "\n" : i + "+" + (at - from) + "\n";
                    synchronized (log) {
                        log.write(line.getBytes(StandardCharsets.US_ASCII));
                        log.getFD().sync();
                    }
                    got[i] = at - from;
                } catch (IOException e) {
                    if (ended == null) throw e;
                    ended.addSuppressed(e);
                }
            }
        }
    }

    private long crc(File f) throws IOException {
        CRC32 crc = new CRC32();
        byte[] buf = new byte[4 << 20];
        try (InputStream in = new FileInputStream(f)) {
            for (int n; (n = in.read(buf)) > 0; ) {
                if (stopped) throw new Stopped();
                checkDeadline();
                crc.update(buf, 0, n);
            }
        }
        return crc.getValue();
    }

    private void checkDeadline() throws IOException {
        if (deadlineNanos != 0 && deadlineNanos - System.nanoTime() <= 0)
            throw new IOException("firmware download timed out");
    }

    private long inflateToFile(File src, File dst, long size) throws IOException {
        CRC32 crc = new CRC32();
        Inflater inf = new Inflater(true);
        long total = 0;
        byte[] buf = new byte[65536];
        try (InputStream in = new InflaterInputStream(new FileInputStream(src), inf, 65536);
             OutputStream out = new FileOutputStream(dst)) {
            for (int n; (n = in.read(buf)) > 0; ) {
                if (stopped) throw new Stopped();
                checkDeadline();
                total += n;
                if (total > size) throw new Failed("deflated member larger than expected", false);
                crc.update(buf, 0, n);
                out.write(buf, 0, n);
            }
        } catch (ZipException | EOFException e) {
            throw new Failed("bad deflated member", false);
        } finally {
            inf.end();
        }
        if (total != size) throw new Failed("short deflated member", false);
        return crc.getValue();
    }

    private static byte[] readAll(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            return readAll(in);
        }
    }

    private static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream all = new ByteArrayOutputStream();
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) all.write(buf, 0, n);
        return all.toByteArray();
    }

    private byte[] get(long from, int count) throws IOException {
        if (from < 0 || count <= 0 || from > device.ipswSize - count)
            throw new Failed("bad archive range", false);
        HttpURLConnection c = open(from, from + count - 1);
        try (InputStream in = c.getInputStream()) {
            return FirmwareRange.metadata(in, count, deadlineNanos);
        } finally {
            connections.remove(c);
            c.disconnect();
        }
    }

    private HttpURLConnection open(long from, long to) throws IOException {
        if (stopped) throw new Stopped();
        if (from < 0 || to < from || to >= device.ipswSize)
            throw new Failed("bad archive range", false);
        if (!anyNetwork && metered(context)) throw new Metered();
        long now = System.nanoTime();
        int connect = FirmwareRange.remainingTimeoutMs(connectTimeoutMs, deadlineNanos, now);
        int read = FirmwareRange.remainingTimeoutMs(readTimeoutMs, deadlineNanos, now);
        String rangeHeader = FirmwareRange.requestHeader(from, to);
        HttpURLConnection c = (HttpURLConnection) new URL(device.ipswUrl).openConnection();
        connections.add(c);
        if (stopped) {
            connections.remove(c);
            throw new Stopped();
        }
        c.setConnectTimeout(connect);
        c.setReadTimeout(read);
        c.setRequestProperty("Accept-Encoding", "identity");
        c.setRequestProperty("Range", rangeHeader);
        if (etag != null) c.setRequestProperty("If-Range", etag);
        int code = -1;
        try {
            code = c.getResponseCode();
            if (code == 200) throw new Failed("the firmware on Apple's server has changed", false);
            if (code == 404 || code == 410) throw new Failed("the firmware is no longer on Apple's server (" + code + ")", false);
            if (code == 416 && !FirmwareRange.unsatisfiedSameArchive(
                    FirmwareRange.singleContentRange(c.getHeaderFields()), device.ipswSize))
                throw new Failed("the firmware on Apple's server is not the expected one", false);
            if (code == 501)
                throw new Failed("HTTP 501: the server does not support this request. Try another network or a local IPSW.", false);
            if (code != 206) throw new IOException("HTTP " + code);
            Map<String, List<String>> headers = c.getHeaderFields();
            if (!FirmwareRange.sameArchive(FirmwareRange.singleContentRange(headers),
                    device.ipswSize, from, to))
                throw new Failed("the firmware on Apple's server is not the expected one", false);
            if (!anyNetwork && metered(context)) throw new Metered();
            if (etag == null) etag = FirmwareRange.strongETag(headers);
            return c;
        } catch (IOException e) {
            connections.remove(c);
            c.disconnect();
            if (code == 501 && from < 0 && device.ipswSize >= -from)
                return open(device.ipswSize + from, device.ipswSize - 1);
            throw e;
        }
    }
}
