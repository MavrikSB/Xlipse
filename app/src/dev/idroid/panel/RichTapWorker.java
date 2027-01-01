// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import java.util.concurrent.ExecutionException;
import java.util.concurrent.Executor;
import java.util.concurrent.FutureTask;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;

final class RichTapWorker implements Thread.UncaughtExceptionHandler {
    private final Executor worker;
    private final Consumer<Throwable> report;
    private final AtomicBoolean failed = new AtomicBoolean();

    RichTapWorker(Executor worker, Consumer<Throwable> report) {
        this.worker = worker;
        this.report = report;
    }

    void arm() {
        if (worker != null) worker.execute(() -> Thread.currentThread().setUncaughtExceptionHandler(this));
    }

    void drain() throws InterruptedException, ExecutionException {
        if (worker == null) return;
        FutureTask<Void> last = new FutureTask<>(() -> { }, null);
        worker.execute(last);
        last.get();
    }

    boolean failed() { return failed.get(); }

    @Override
    public void uncaughtException(Thread t, Throwable e) {
        if (!(e instanceof RuntimeException) && !(e instanceof LinkageError)) {
            t.getThreadGroup().uncaughtException(t, e);
            return;
        }
        if (failed.compareAndSet(false, true)) report.accept(e);
    }
}
