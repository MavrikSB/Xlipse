// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.util.ArrayList;
import java.util.List;
import java.util.Queue;
import java.util.concurrent.ConcurrentLinkedQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

public final class RichTapWorkerTest {
    private static final Queue<Throwable> fatal = new ConcurrentLinkedQueue<>();

    private final List<Thread> threads = new ArrayList<>();
    private final ExecutorService executor = Executors.newSingleThreadExecutor(r -> {
        Thread t = Executors.defaultThreadFactory().newThread(r);
        t.setDaemon(true);
        synchronized (threads) { threads.add(t); }
        return t;
    });
    private final AtomicInteger started = new AtomicInteger();
    private volatile Throwable thrown;

    private final AtomicInteger reports = new AtomicInteger();
    private final RichTapWorker guard = new RichTapWorker(executor, e -> reports.incrementAndGet());
    private int fallbacks;

    private void start() {
        Throwable t = thrown;
        executor.execute(() -> {
            if (t instanceof Error) throw (Error) t;
            if (t != null) throw (RuntimeException) t;
            started.incrementAndGet();
        });
    }

    private void tap() {
        if (guard.failed()) {
            fallbacks++;
            return;
        }
        guard.arm();
        start();
    }

    private void end() throws InterruptedException {
        executor.shutdown();
        if (!executor.awaitTermination(2, TimeUnit.SECONDS)) throw new AssertionError("player still busy");
        List<Thread> all;
        synchronized (threads) { all = new ArrayList<>(threads); }
        for (Thread t : all) t.join();
    }

    private void expect(String what, int started, int reports, int fallbacks, boolean failed) {
        if (!fatal.isEmpty()) throw new AssertionError(what + ": reached the default handler: " + fatal);
        if (this.started.get() != started || this.reports.get() != reports || this.fallbacks != fallbacks
                || guard.failed() != failed)
            throw new AssertionError(what + ": " + this.started + " started, " + this.reports + " reports, "
                    + this.fallbacks + " fallbacks, failed " + guard.failed());
    }

    private static void working() throws InterruptedException {
        RichTapWorkerTest t = new RichTapWorkerTest();
        for (int i = 0; i < 3; i++) t.tap();
        t.end();
        t.expect("working player", 3, 0, 0, false);
    }

    private static void failing() throws InterruptedException {
        RichTapWorkerTest t = new RichTapWorkerTest();
        t.tap();
        t.thrown = new NullPointerException("from the vibrator service");
        t.tap();
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(2);
        while ((!t.guard.failed() || t.reports.get() == 0) && fatal.isEmpty() && System.nanoTime() < deadline)
            Thread.sleep(1);
        t.expect("failing start", 1, 1, 0, true);
        t.thrown = null;
        t.tap();
        t.tap();
        t.end();
        t.expect("after the failure", 1, 1, 2, true);
    }

    private static void queued() throws InterruptedException {
        RichTapWorkerTest t = new RichTapWorkerTest();
        CountDownLatch gate = new CountDownLatch(1);
        t.executor.execute(() -> {
            try { gate.await(); } catch (InterruptedException e) { throw new AssertionError(e); }
        });
        t.thrown = new NullPointerException("from the vibrator service");
        for (int i = 0; i < 3; i++) t.tap();
        gate.countDown();
        t.end();
        t.expect("queued starts", 0, 1, 0, true);
        if (t.threads.size() < 3) throw new AssertionError(t.threads.size() + " threads");
    }

    private static void drained(boolean throwing) throws InterruptedException, ExecutionException {
        RichTapWorkerTest t = new RichTapWorkerTest();
        AtomicBoolean cancelled = new AtomicBoolean();
        t.tap();
        t.guard.arm();
        t.executor.execute(() -> {
            try { Thread.sleep(50); } catch (InterruptedException e) { throw new AssertionError(e); }
            cancelled.set(true);
            if (throwing) throw new IllegalStateException("from the vibrator service");
        });
        t.guard.drain();
        if (!cancelled.get()) throw new AssertionError("drained before the cancel");
        t.end();
        t.expect("drained", 1, throwing ? 1 : 0, 0, throwing);
    }

    private static void unrelated() throws InterruptedException {
        RichTapWorkerTest t = new RichTapWorkerTest();
        Error error = new OutOfMemoryError("on the worker");
        t.thrown = error;
        t.tap();
        t.end();
        RuntimeException other = new IllegalStateException("on another thread");
        Thread elsewhere = new Thread(() -> { throw other; });
        elsewhere.start();
        elsewhere.join();
        if (fatal.size() != 2 || !fatal.contains(error) || !fatal.contains(other))
            throw new AssertionError("unrelated failures were kept from the default handler: " + fatal);
        fatal.clear();
        t.expect("unrelated failures", 0, 0, 0, false);
    }

    public static void main(String[] args) throws InterruptedException, ExecutionException {
        Thread.UncaughtExceptionHandler before = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((thread, e) -> fatal.add(e));
        try {
            working();
            failing();
            queued();
            drained(false);
            drained(true);
            unrelated();
        } finally {
            Thread.setDefaultUncaughtExceptionHandler(before);
        }
        RichTapWorker none = new RichTapWorker(null, e -> { throw new AssertionError(e); });
        none.arm();
        none.drain();
        if (none.failed()) throw new AssertionError("failed without a worker");
        System.out.println("RichTapWorker OK");
    }
}
