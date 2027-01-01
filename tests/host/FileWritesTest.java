// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.util.concurrent.CountDownLatch;

public final class FileWritesTest {
    private static void check(boolean ok, String msg) {
        if (!ok) throw new AssertionError(msg);
    }

    public static void main(String[] args) throws InterruptedException {
        FileWrites failed = new FileWrites();
        failed.made("8:42");
        failed.opened("8:42");
        failed.failed("8:42");
        check(!failed.writing("8:42"), "a failed open leaves no descriptor");
        check(failed.placeholder("8:42"), "a failed open is not a save: the mark stays");
        failed.opened("8:42");
        check(failed.writing("8:42") && failed.placeholder("8:42"), "the retry is being written");
        failed.closed("8:42");
        check(!failed.writing("8:42"), "the retry closed");
        check(!failed.placeholder("8:42"), "a completed save ends the mark");

        FileWrites neverOpened = new FileWrites();
        neverOpened.made("8:49");
        neverOpened.failed("8:49");
        check(neverOpened.placeholder("8:49"), "no descriptor, no save, the mark stays");

        FileWrites saved = new FileWrites();
        saved.made("8:41");
        saved.opened("8:41");
        check(saved.writing("8:41"), "a descriptor is open");
        check(saved.placeholder("8:41"), "still only made while it is being written");
        saved.closed("8:41");
        check(!saved.writing("8:41"), "no descriptor is open");
        check(!saved.placeholder("8:41"), "saved into: no longer only made");

        FileWrites waiting = new FileWrites();
        waiting.made("8:43");
        check(!waiting.writing("8:43"), "nothing is writing it");
        check(waiting.placeholder("8:43"), "made, not yet saved into");

        FileWrites two = new FileWrites();
        two.made("8:44");
        two.opened("8:44");
        two.opened("8:44");
        two.closed("8:44");
        check(two.writing("8:44"), "one descriptor is still open");
        check(two.placeholder("8:44"), "still being written");
        two.closed("8:44");
        check(!two.writing("8:44"), "no descriptor is open");
        check(!two.placeholder("8:44"), "saved into: no longer only made");

        FileWrites unknown = new FileWrites();
        unknown.made("8:45");
        unknown.closed("8:45");
        check(unknown.placeholder("8:45"), "a made file nobody opened is still waiting");
        unknown.closed(null);
        unknown.opened(null);
        unknown.made(null);
        check(!unknown.writing(null) && !unknown.placeholder(null), "no identity, no state");

        FileWrites deleted = new FileWrites();
        deleted.made("8:46");
        check(deleted.deleted("8:46", () -> true), "the file is reported gone");
        check(!deleted.placeholder("8:46"), "a deleted file leaves no mark");

        FileWrites kept = new FileWrites();
        kept.made("8:47");
        check(!kept.deleted("8:47", () -> false), "a failed delete is reported");
        check(kept.placeholder("8:47"), "a failed delete keeps the mark");

        FileWrites other = new FileWrites();
        other.made("8:50");
        check(!other.deleted("8:50", () -> false), "an unconfirmed delete is reported");
        check(other.placeholder("8:50"), "a mark whose own entry survived stays");

        check(FileWrites.ownFile(0100644), "a regular file");
        check(!FileWrites.ownFile(0120777), "a symbolic link");
        check(!FileWrites.ownFile(0040755), "a folder");
        check(!FileWrites.ownFile(0010644), "a named pipe");

        final FileWrites race = new FileWrites();
        race.made("8:48");
        final CountDownLatch inside = new CountDownLatch(1);
        final CountDownLatch release = new CountDownLatch(1);
        Thread deleter = new Thread(() -> race.deleted("8:48", () -> {
            inside.countDown();
            try {
                release.await();
            } catch (InterruptedException ignored) {
            }
            return true;
        }), "deleter");
        deleter.setDaemon(true);
        deleter.start();
        inside.await();
        Thread maker = new Thread(() -> race.made("8:48"), "maker");
        maker.setDaemon(true);
        maker.start();
        try {
            maker.join(300);
            check(maker.isAlive(), "a registration waits for the delete's critical section");
        } finally {
            release.countDown();
        }
        deleter.join(2000);
        maker.join(2000);
        check(race.placeholder("8:48"), "the new document keeps the mark it registered");

        System.out.println("FileWritesTest passed: a failed open keeps the mark, a save ends it, the last close and a delete end it");
    }
}
