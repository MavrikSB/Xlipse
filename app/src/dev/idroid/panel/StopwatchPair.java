// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import java.io.IOException;

final class StopwatchPair {
    static final class Sample {
        final long epoch, state;
        final double value;
        final double[] laps;

        Sample(long epoch, long state, double value, double... laps) {
            this.epoch = epoch;
            this.state = state;
            this.value = value;
            this.laps = laps;
        }

        boolean same(Sample s) {
            if (state != s.state || Math.abs(value - s.value) > 0.001 || laps.length != s.laps.length) return false;
            for (int i = 0; i < laps.length; i++)
                if (Math.abs(laps[i] - s.laps[i]) > 0.001) return false;
            return true;
        }
    }

    private final Sample[] last = new Sample[2];
    private Sample latest;
    private Sample phone, watch;

    synchronized void beginLink() {
        last[0] = last[1] = latest = null;
    }

    synchronized void unconfirmed() {
        phone = watch = null;
    }

    private void rememberAgreement() {
        if (last[0].same(last[1])) {
            phone = last[0];
            watch = last[1];
        }
    }

    private void reconcile() {
        if (last[0] == null || last[1] == null) return;
        if (last[0].same(last[1])) {
            latest = last[0];
            rememberAgreement();
        } else if (phone != null) {
            if (phone.epoch == last[0].epoch && watch.epoch == last[1].epoch) {
                boolean phoneSame = phone.same(last[0]), watchSame = watch.same(last[1]);
                if (phoneSame != watchSame) {
                    latest = phoneSame ? last[1] : last[0];
                    return;
                }
            }
            phone = watch = null;
        }
    }

    synchronized Sample observe(int side, Sample now) throws IOException {
        Sample prior = last[side];
        if (prior != null && prior.epoch != now.epoch) {
            phone = watch = null;
            throw new IOException("New stopwatch process");
        }
        last[side] = now;
        if (latest == null) {
            reconcile();
        } else if (!now.same(prior)) {
            if (!prior.same(latest) && !now.same(latest)) {
                phone = watch = null;
                throw new IOException("Both stopwatches changed");
            }
            latest = now;
            rememberAgreement();
        }
        return latest != null && !latest.same(now) ? latest : null;
    }

    synchronized void confirm(int side, Sample requested, Sample actual) throws IOException {
        if (last[side].epoch != actual.epoch || !requested.same(actual)) {
            phone = watch = null;
            throw new IOException("Stopwatch did not accept snapshot");
        }
        last[side] = actual;
        rememberAgreement();
    }
}
