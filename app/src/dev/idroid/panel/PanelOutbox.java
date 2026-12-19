

package dev.idroid.panel;

import java.nio.ByteBuffer;


final class PanelOutbox {
    enum Text {
        NONE, CHORD, KEY;

        int delayFrom(Text previous) {
            if (this == NONE && previous == NONE) return 0;



            return this == CHORD && previous == CHORD ? 28 : 120;
        }
    }

    final PanelOutput input = new PanelOutput();
    private final PanelOutput motion = new PanelOutput();
    private int samples;

    boolean full() { return samples >= 9; }
    boolean isEmpty() { return input.size() == 0 && samples == 0; }

    ByteBuffer sensor(long nanos, int magic) {

        if (samples++ == 0) motion.requireTime();
        return motion.sample(nanos, magic);
    }

    PanelOutput next() {
        if (input.size() != 0) return input;

        samples = 0;
        input.requireTime();
        return motion;
    }

    void reset() {
        input.clear();
        motion.clear();
        samples = 0;
    }
}
