// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

public final class TouchpadScrollTest {
    private static void checkNear(float actual, float expected, String msg) {
        if (Float.isNaN(actual) || Math.abs(actual - expected) > 1e-6f) {
            throw new AssertionError(msg + ": expected " + expected + " got " + actual);
        }
    }

    public static void main(String[] args) {
        checkNear(TouchpadScroll.wheel(40f), 1f, "40 px is one unit");
        checkNear(TouchpadScroll.wheel(10f), 0.25f, "fractions stay: the Mac scrolls smoothly");
        checkNear(TouchpadScroll.wheel(-80f), -2f, "a negative distance scrolls back");
        checkNear(TouchpadScroll.wheel(0f), 0f, "no distance, no wheel");
        checkNear(TouchpadScroll.wheel(Float.NaN), 0f, "NaN is no scroll");
        checkNear(TouchpadScroll.wheel(Float.POSITIVE_INFINITY), 0f, "infinity is no scroll");

        float sum = 0f;
        for (float sample : new float[] {3f, -1f, 2.5f, 4f}) sum = TouchpadScroll.add(sum, sample);
        checkNear(sum, 8.5f, "history and current add up");
        checkNear(TouchpadScroll.add(2f, Float.NaN), 2f, "a sample that is no number adds nothing");
        checkNear(TouchpadScroll.add(2f, Float.NEGATIVE_INFINITY), 2f, "nor does an infinite one");
        checkNear(TouchpadScroll.wheel(sum), 8.5f / 40f, "the batch is one wheel packet");
        System.out.println("TouchpadScrollTest: all ok");
    }
}
