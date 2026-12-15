// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

public final class MotionAxesTest {
    private static final float G = 9.80665f;
    private static final float S2 = (float) Math.sqrt(0.5);
    private static int failures;

    private static void check(boolean cond, String msg) {
        if (!cond) {
            System.err.println("FAIL: " + msg);
            failures++;
        } else {
            System.out.println("ok " + msg);
        }
    }

    private static boolean near(float a, float b) {
        return Math.abs(a - b) < 1e-5f;
    }

    private static void testVectorRemap() {
        check(near(MotionAxes.remapX(MotionAxes.ROTATION_0, 2, 3), 2) &&
              near(MotionAxes.remapY(MotionAxes.ROTATION_0, 2, 3), 3),
              "ROTATION_0 is identity");
        check(near(MotionAxes.remapX(MotionAxes.ROTATION_90, 2, 3), -3) &&
              near(MotionAxes.remapY(MotionAxes.ROTATION_90, 2, 3), 2),
              "ROTATION_90 maps natural (+x, +y) to screen (+y, -x)");
        check(near(MotionAxes.remapX(MotionAxes.ROTATION_180, 2, 3), -2) &&
              near(MotionAxes.remapY(MotionAxes.ROTATION_180, 2, 3), -3),
              "ROTATION_180 negates both screen axes");
        check(near(MotionAxes.remapX(MotionAxes.ROTATION_270, 2, 3), 3) &&
              near(MotionAxes.remapY(MotionAxes.ROTATION_270, 2, 3), -2),
              "ROTATION_270 maps natural (+x, +y) to screen (-y, +x)");
    }

    private static void testFoldablePortraitAndLandscapeGravity() {
        check(MotionAxes.fromGravity(new float[]{0, G, 0}, G, MotionAxes.ROTATION_0, 0) == 1,
              "ROTATION_0 +Y gravity is portrait (1)");
        check(MotionAxes.fromGravity(new float[]{0, -G, 0}, G, MotionAxes.ROTATION_0, 0) == 2,
              "ROTATION_0 -Y gravity is upside down (2)");
        check(MotionAxes.fromGravity(new float[]{G, 0, 0}, G, MotionAxes.ROTATION_0, 0) == 3,
              "ROTATION_0 +X gravity is landscape left (3)");
        check(MotionAxes.fromGravity(new float[]{-G, 0, 0}, G, MotionAxes.ROTATION_0, 0) == 4,
              "ROTATION_0 -X gravity is landscape right (4)");

        check(MotionAxes.fromGravity(new float[]{G, 0, 0}, G, MotionAxes.ROTATION_90, 0) == 1,
              "ROTATION_90 +X gravity (upright portrait on landscape-natural display) is portrait (1)");
        check(MotionAxes.fromGravity(new float[]{-G, 0, 0}, G, MotionAxes.ROTATION_270, 0) == 1,
              "ROTATION_270 -X gravity is portrait (1)");
        check(MotionAxes.fromGravity(new float[]{0, -G, 0}, G, MotionAxes.ROTATION_90, 0) == 3,
              "ROTATION_90 -Y gravity is landscape left (3)");
        check(MotionAxes.fromGravity(new float[]{0, 0, G}, G, MotionAxes.ROTATION_90, 0) == 5,
              "ROTATION_90 +Z gravity stays face up (5)");
        check(MotionAxes.fromGravity(new float[]{0, 0, -G}, G, MotionAxes.ROTATION_270, 0) == 6,
              "ROTATION_270 -Z gravity stays face down (6)");
        float tilt = (float) Math.toRadians(50);
        check(MotionAxes.fromGravity(new float[]{G * (float) Math.cos(tilt), G * (float) Math.sin(tilt), 0},
                G, MotionAxes.ROTATION_90, 1) == 1,
              "ROTATION_90 preserves 60-degree hysteresis");
    }

    private static void testFoldingDisplay() {
        
        float[] q = {S2, 0, 0, -S2}, out = new float[4];
        for (int width : new int[]{1080, 2400, 1080}) {
            int rot = MotionAxes.portraitRotation(width, 1800);
            MotionAxes.remapQuaternion(rot, q, out);
            float x = MotionAxes.remapX(rot, -G, 0), y = MotionAxes.remapY(rot, -G, 0);
            boolean inner = width == 2400;
            check(near(x, inner ? 0 : -G) && near(y, inner ? G : 0) &&
                  near(out[2], inner ? 0 : -S2) && near(out[3], inner ? 1 : S2),
                  "portrait vectors and attitude for physical width " + width);
        }
    }

    private static void testQuaternionRemap() {
        float[] out = new float[10];
        MotionAxes.remapQuaternion(MotionAxes.ROTATION_90, new float[]{S2, 0, 0, S2}, out);
        check(near(out[0], 0) && near(out[1], 0) && near(out[2], 0) && near(Math.abs(out[3]), 1),
              "ROTATION_90 cancels +90° Z natural attitude to identity");

        MotionAxes.remapQuaternion(MotionAxes.ROTATION_270, new float[]{S2, 0, 0, -S2}, out);
        check(near(out[0], 0) && near(out[1], 0) && near(out[2], 0) && near(Math.abs(out[3]), 1),
              "ROTATION_270 cancels -90° Z natural attitude to identity");

        MotionAxes.remapQuaternion(MotionAxes.ROTATION_180, new float[]{0, 0, 0, 1}, out);
        check(near(out[0], 0) && near(out[1], 0) && near(out[2], 0) && near(Math.abs(out[3]), 1),
              "ROTATION_180 cancels 180° Z natural attitude to identity");

        float[] pitchX90 = {S2, S2, 0, 0};
        checkScreenBasis(MotionAxes.ROTATION_0,   pitchX90,  1,  0,  0,   0,  0,  1,   0, -1,  0);
        checkScreenBasis(MotionAxes.ROTATION_90,  pitchX90,  0,  0, -1,   1,  0,  0,   0, -1,  0);
        checkScreenBasis(MotionAxes.ROTATION_180, pitchX90, -1,  0,  0,   0,  0, -1,   0, -1,  0);
        checkScreenBasis(MotionAxes.ROTATION_270, pitchX90,  0,  0,  1,  -1,  0,  0,   0, -1,  0);

        float[] q = {0.5f, 0.5f, 0.5f, 0.5f};
        for (int rot = 0; rot <= 3; ++rot) {
            MotionAxes.remapQuaternion(rot, q, out);
            float norm2 = out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3];
            check(near(norm2, 1f), "rotation " + rot + " preserves quaternion unit norm");
        }
    }

    private static void checkScreenBasis(
            int rot, float[] qDev,
            float ex0, float ex1, float ex2,
            float ey0, float ey1, float ey2,
            float ez0, float ez1, float ez2) {
        float[] out = new float[10];
        MotionAxes.remapQuaternion(rot, qDev, out);
        float x = out[0], y = out[1], z = out[2], w = out[3];
        float rx0 = 1 - 2 * (y * y + z * z), rx1 = 2 * (x * y + w * z), rx2 = 2 * (x * z - w * y);
        float ry0 = 2 * (x * y - w * z),     ry1 = 1 - 2 * (x * x + z * z), ry2 = 2 * (y * z + w * x);
        float rz0 = 2 * (x * z + w * y),     rz1 = 2 * (y * z - w * x),     rz2 = 1 - 2 * (x * x + y * y);
        check(near(rx0, ex0) && near(rx1, ex1) && near(rx2, ex2) &&
              near(ry0, ey0) && near(ry1, ey1) && near(ry2, ey2) &&
              near(rz0, ez0) && near(rz1, ez1) && near(rz2, ez2),
              "mixed-axis pitchX90 rotation " + rot + " maps screen basis to expected world axes");
    }

    public static void main(String[] args) {
        testVectorRemap();
        testFoldablePortraitAndLandscapeGravity();
        testFoldingDisplay();
        testQuaternionRemap();
        if (failures > 0) {
            System.err.println(failures + " failed");
            System.exit(1);
        }
        System.out.println("all passed");
    }
}
