// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public final class BluetoothRfcommTest {
    private static final int SABM = 0x3f;
    private static final int UA = 0x73;
    private static final int DM = 0x1f;
    private static final int DISC = 0x53;
    private static final int UIH = 0xef;

    private static int checks;
    private static int failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) {
            System.err.println("FAIL " + what);
            failures++;
        } else {
            System.out.println("ok " + what);
        }
    }

    private static int fcs(byte[] frame, int len) {
        int crc = 0xff;
        for (int i = 0; i < len; i++) {
            crc ^= frame[i] & 0xff;
            for (int b = 0; b < 8; b++) {
                crc = (crc >>> 1) ^ ((crc & 1) != 0 ? 0xe0 : 0);
            }
        }
        return (~crc) & 0xff;
    }

    private static byte[] buildFrame(int dlci, boolean cr, int type, byte... payload) {
        return buildFrameWithCredit(dlci, cr, type, -1, payload);
    }

    private static byte[] buildFrameWithCredit(int dlci, boolean cr, int type, int credit, byte... payload) {
        boolean uih = (type & ~0x10) == UIH;
        boolean hasCredit = credit >= 0;
        int len = payload.length;
        int hdr = len < 128 ? 3 : 4;
        byte[] frame = new byte[hdr + (hasCredit ? 1 : 0) + len + 1];
        frame[0] = (byte) ((dlci << 2) | (cr ? 2 : 0) | 1);
        frame[1] = (byte) type;
        frame[2] = (byte) ((len << 1) | (hdr == 3 ? 1 : 0));
        if (hdr == 4) frame[3] = (byte) (len >> 7);
        int off = hdr;
        if (hasCredit) frame[off++] = (byte) credit;
        System.arraycopy(payload, 0, frame, off, len);
        frame[frame.length - 1] = (byte) fcs(frame, uih ? 2 : hdr);
        return frame;
    }

    private static boolean validFcs(byte[] frame) {
        if (frame.length < 4) return false;
        int type = frame[1] & 0xff;
        boolean uih = (type & ~0x10) == UIH;
        int hdr = (frame[2] & 1) != 0 ? 3 : 4;
        return (frame[frame.length - 1] & 0xff) == fcs(frame, uih ? 2 : hdr);
    }

    private static int dlciOf(byte[] frame) {
        return (frame[0] & 0xff) >>> 2;
    }

    private static int typeOf(byte[] frame) {
        return frame[1] & 0xff;
    }

    private static byte[] payloadOf(byte[] frame) {
        int hdr = (frame[2] & 1) != 0 ? 3 : 4;
        int credit = (typeOf(frame) == (UIH | 0x10) && dlciOf(frame) != 0) ? 1 : 0;
        return Arrays.copyOfRange(frame, hdr + credit, frame.length - 1);
    }

    private static void expectIOException(RunnableWithIO action, String what) {
        try {
            action.run();
            check(false, what);
        } catch (IOException expected) {
            check(true, what);
        }
    }

    @FunctionalInterface
    private interface RunnableWithIO {
        void run() throws IOException;
    }

    private static final class MockAccessory implements BluetoothRfcomm.Accessory {
        final BluetoothRfcomm.GuestPort port;
        final List<byte[]> received = new ArrayList<>();
        boolean closed;
        boolean failSend;

        MockAccessory(BluetoothRfcomm.GuestPort port) {
            this.port = port;
        }

        @Override public void send(byte[] data) throws IOException {
            if (failSend) throw new IOException("accessory gone");
            received.add(data);
        }

        @Override public void close() {
            closed = true;
        }
    }

    private static void testResponderHandshakeDataAndCredits() throws IOException {
        List<byte[]> sent = new ArrayList<>();
        List<MockAccessory> opened = new ArrayList<>();
        BluetoothRfcomm rfcomm = new BluetoothRfcomm(port -> {
            MockAccessory a = new MockAccessory(port);
            opened.add(a);
            return a;
        }, sent::add);

        rfcomm.receive(buildFrame(0, true, SABM), 200);
        check(sent.size() == 1 && dlciOf(sent.get(0)) == 0 && typeOf(sent.get(0)) == UA && validFcs(sent.get(0)),
                "responder answers SABM(0) with valid UA(0)");

        byte[] pnCmd = {(byte) 0x83, 17, 2, (byte) 0xf0, 7, 0, 120, 0, 0, 2};
        rfcomm.receive(buildFrame(0, true, UIH, pnCmd), 200);
        check(sent.size() == 2 && dlciOf(sent.get(1)) == 0 && typeOf(sent.get(1)) == UIH && validFcs(sent.get(1)),
                "responder replies to PN command with UIH");
        byte[] pnRsp = payloadOf(sent.get(1));
        check((pnRsp[0] & 0xff) == 0x81 && pnRsp[2] == 2 && (pnRsp[3] & 0xff) == 0xe0 && (pnRsp[6] & 0xff) == 120,
                "PN response negotiates DLCI 2 credit flow and frameSize");

        rfcomm.receive(buildFrame(2, true, SABM), 200);
        check(opened.size() == 1 && dlciOf(sent.get(2)) == 2 && typeOf(sent.get(2)) == UA && validFcs(sent.get(2)),
                "responder opens accessory and answers SABM(2) with UA(2)");
        MockAccessory acc = opened.get(0);

        expectIOException(() -> rfcomm.receive(buildFrame(2, true, UIH, new byte[]{1, 2}), 200),
                "data before MSC ready is rejected");

        byte[] mscCmd = {(byte) 0xe3, 7, (byte) ((2 << 2) | 3), (byte) 0x8d, 0x01};
        rfcomm.receive(buildFrame(0, true, UIH, mscCmd), 200);
        check(sent.size() == 5 && (payloadOf(sent.get(3))[0] & 0xff) == 0xe1 &&
              (payloadOf(sent.get(4))[0] & 0xff) == 0xe3,
                "5-byte MSC command gets response and triggers local MSC command");

        byte[] outbound = new byte[150];
        Arrays.fill(outbound, (byte) 0x42);
        acc.port.send(outbound);
        check(sent.size() == 5, "outbound data waits until MSC response marks link ready");

        byte[] mscRsp = {(byte) 0xe1, 5, (byte) ((2 << 2) | 3), (byte) 0x8d};
        rfcomm.receive(buildFrame(0, true, UIH, mscRsp), 200);
        check(sent.size() == 7 && payloadOf(sent.get(5)).length == 120 && payloadOf(sent.get(6)).length == 30 &&
              validFcs(sent.get(5)) && validFcs(sent.get(6)),
                "MSC response drains queued data split by negotiated frameSize");

        byte[] inbound = {9, 8, 7, 6};
        rfcomm.receive(buildFrame(2, true, UIH, inbound), 200);
        check(acc.received.size() == 1 && Arrays.equals(acc.received.get(0), inbound) &&
              sent.size() == 8 && typeOf(sent.get(7)) == (UIH | 0x10) && validFcs(sent.get(7)),
                "inbound UIH delivers payload and replies with 1 credit grant");

        rfcomm.receive(buildFrameWithCredit(2, true, UIH | 0x10, 255), 200);
        rfcomm.receive(buildFrameWithCredit(2, true, UIH | 0x10, 10), 200);
        check(acc.received.size() == 1, "zero-length credit grants do not deliver empty packets");
        int beforeSat = sent.size();
        for (int i = 0; i < 256; i++) {
            acc.port.send(new byte[]{(byte) i});
        }
        check(sent.size() - beforeSat == 255, "credits saturate at 255 and leave the 256th chunk queued");
        rfcomm.receive(buildFrameWithCredit(2, true, UIH | 0x10, 1), 200);
        check(sent.size() - beforeSat == 256, "granting 1 credit drains the queued 256th chunk");
        int postCreditIdx = sent.size();

        expectIOException(() -> rfcomm.receive(buildFrame(2, true, UIH, new byte[121]), 200),
                "payload exceeding negotiated frameSize is rejected");

        byte[] unknown = {(byte) 0x43, 1};
        rfcomm.receive(buildFrame(0, true, UIH, unknown), 200);
        check(sent.size() == postCreditIdx + 1 && (payloadOf(sent.get(postCreditIdx))[0] & 0xff) == 0x11 &&
              (payloadOf(sent.get(postCreditIdx))[2] & 0xff) == 0x43,
                "unknown control command gets NSC response");

        acc.port.disconnected();
        check(acc.closed && dlciOf(sent.get(postCreditIdx + 1)) == 2 && typeOf(sent.get(postCreditIdx + 1)) == DISC,
                "accessory disconnect closes accessory and sends DISC(2)");

        byte[] lateMsc = {(byte) 0xe3, 5, (byte) ((2 << 2) | 3), (byte) 0x8d};
        rfcomm.receive(buildFrame(0, true, UIH, lateMsc), 200);
        check(sent.size() == postCreditIdx + 3 && (payloadOf(sent.get(postCreditIdx + 2))[0] & 0xff) == 0xe1,
                "in-flight MSC command during DISC teardown receives MSC response");

        rfcomm.receive(buildFrame(0, true, UIH, mscRsp), 200);
        check(sent.size() == postCreditIdx + 3, "late MSC response during DISC teardown is ignored");

        expectIOException(() -> acc.port.send(new byte[]{1}), "stale GuestPort send throws IOException");

        rfcomm.receive(buildFrame(0, true, DISC), 200);
        check(dlciOf(sent.get(postCreditIdx + 3)) == 0 && typeOf(sent.get(postCreditIdx + 3)) == UA &&
              validFcs(sent.get(postCreditIdx + 3)),
                "DISC(0) responds with valid UA(0)");
    }

    private static void testClientInitiateAndDelayedUa() throws IOException {
        List<byte[]> sent = new ArrayList<>();
        List<MockAccessory> opened = new ArrayList<>();
        BluetoothRfcomm rfcomm = new BluetoothRfcomm(port -> {
            MockAccessory a = new MockAccessory(port);
            opened.add(a);
            return a;
        }, sent::add);

        expectIOException(() -> rfcomm.initiate(0, 128), "initiate rejects server channel 0");
        expectIOException(() -> rfcomm.initiate(31, 128), "initiate rejects server channel 31");
        expectIOException(() -> rfcomm.initiate(3, 95), "initiate rejects MTU below 96");

        rfcomm.initiate(3, 150);
        check(sent.size() == 1 && dlciOf(sent.get(0)) == 0 && typeOf(sent.get(0)) == SABM &&
              (sent.get(0)[0] & 2) != 0 && validFcs(sent.get(0)),
                "client initiate sends SABM(0) command with C/R set");

        rfcomm.receive(buildFrame(0, true, UA), 150);
        byte[] pn = payloadOf(sent.get(1));
        check((pn[0] & 0xff) == 0x83 && pn[2] == 6 && (pn[6] & 0xff) == 145,
                "UA(0) advances client to PN command on DLCI 6");

        byte[] pnRsp = {(byte) 0x81, 17, 6, (byte) 0xe0, 7, 0, 100, 0, 0, 3};
        rfcomm.receive(buildFrame(0, false, UIH, pnRsp), 150);
        check(dlciOf(sent.get(2)) == 6 && typeOf(sent.get(2)) == SABM && validFcs(sent.get(2)),
                "PN response advances client to SABM(6)");

        rfcomm.receive(buildFrame(6, true, UA), 150);
        check(opened.size() == 1 && (payloadOf(sent.get(3))[0] & 0xff) == 0xe3,
                "UA(6) opens accessory and sends MSC command");

        MockAccessory acc = opened.get(0);
        byte[] mscRsp = {(byte) 0xe1, 5, (byte) ((6 << 2) | 3), (byte) 0x8d};
        rfcomm.receive(buildFrame(0, false, UIH, mscRsp), 150);
        acc.failSend = true;
        rfcomm.receive(buildFrame(6, false, UIH, new byte[]{1, 2, 3}), 150);
        check(acc.closed && dlciOf(sent.get(4)) == 6 && typeOf(sent.get(4)) == DISC,
                "accessory IOException during receive disconnects and sends DISC(6)");

        rfcomm.receive(buildFrame(6, true, UA), 150);
        check(sent.size() == 5, "delayed UA(6) after DISC is ignored");

        acc.port.disconnected();
        check(sent.size() == 5, "duplicate disconnected() is a no-op");
    }

    private static void testFactoryRefusalAndMalformedFrames() throws IOException {
        List<byte[]> sent = new ArrayList<>();
        BluetoothRfcomm rfcomm = new BluetoothRfcomm(port -> {
            throw new IOException("unavailable");
        }, sent::add);

        byte[] sabm = buildFrame(0, true, SABM);
        byte[] badFcs = sabm.clone();
        badFcs[badFcs.length - 1] ^= 0xff;
        expectIOException(() -> rfcomm.receive(badFcs, 200), "corrupted FCS rejected");
        byte[] badEa = sabm.clone();
        badEa[0] &= ~1;
        badEa[badEa.length - 1] = (byte) fcs(badEa, 3);
        expectIOException(() -> rfcomm.receive(badEa, 200), "cleared EA bit rejected despite valid FCS");
        expectIOException(() -> rfcomm.receive(new byte[]{1, 2, 3}, 200), "short frame rejected");

        rfcomm.receive(sabm, 200);
        byte[] pnCmd = {(byte) 0x83, 17, 2, (byte) 0xf0, 7, 0, 100, 0, 0, 1};
        rfcomm.receive(buildFrame(0, true, UIH, pnCmd), 200);
        rfcomm.receive(buildFrame(2, true, SABM), 200);
        check(dlciOf(sent.get(2)) == 2 && typeOf(sent.get(2)) == DM && validFcs(sent.get(2)),
                "Factory IOException refuses DLCI 2 with DM while keeping ACL alive");
    }

    private static void testReaderPumpChunksAndEof() throws IOException {
        List<byte[]> chunks = new ArrayList<>();
        int[] eofCount = {0};
        BluetoothRfcomm.GuestPort port = new BluetoothRfcomm.GuestPort() {
            @Override public void send(byte[] data) {
                chunks.add(data);
            }
            @Override public void disconnected() {
                eofCount[0]++;
            }
        };
        byte[] payload = new byte[1500];
        for (int i = 0; i < payload.length; i++) payload[i] = (byte) i;
        BluetoothRfcomm.Reader reader = new BluetoothRfcomm.Reader(new ByteArrayInputStream(payload), port);
        reader.run();
        reader.pump();
        check(chunks.size() == 2 && chunks.get(0).length == 1024 && chunks.get(1).length == 476 &&
              eofCount[0] == 1, "Reader.pump delivers split chunks and EOF once");
        reader.pump();
        check(eofCount[0] == 1, "second Reader.pump does not duplicate EOF");
    }

    public static void main(String[] args) throws IOException {
        testResponderHandshakeDataAndCredits();
        testClientInitiateAndDelayedUa();
        testFactoryRefusalAndMalformedFrames();
        testReaderPumpChunksAndEof();
        if (failures != 0) {
            System.err.println(failures + " failure(s) out of " + checks + " checks");
            System.exit(1);
        }
        System.out.println("BluetoothRfcommTest: " + checks + "/" + checks + " checks passed");
    }
}
