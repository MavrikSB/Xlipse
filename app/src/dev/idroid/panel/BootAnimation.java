// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;

final class BootAnimation {
    static final float INTRO = 4.3f;
    static final float WIDTH = 232, TOP = -150, BOTTOM = 74;

    private static final int WHITE = 0xFFF5F5F7, GREEN = 0xFF3DDC84;

    private static final float ROBOT_IN = 0.5f;
    private static final float RAISE = 0.5f, RAISED = 0.95f;
    static final float APPLE_IN = 0.65f, CATCH = 1.05f;
    private static final float LOOK = 0.8f;
    private static final float OPEN = 1.5f, OPENED = 1.9f;
    private static final float WIND = 1.72f, FLICK = 1.87f;
    private static final float HOP = 1.95f, SWALLOWED = 2.5f;
    private static final float SHUT = 2.5f, SHUT_END = 2.7f;
    static final float SHOW = 3.1f, SHOWN = 3.7f;
    private static final float[] BLINKS = {1.3f, 3.95f};
    private static final float BLINK_EVERY = 4.2f, BREATH = 2.8f;

    private static final float HALF = 84, BODY_TOP = -44, CORNER = 34, HEAD_Y = -52;
    private static final float ARM_X = 104, ARM = 24, ARM_BOTTOM = 40, ARMS_UP = 26;
    private static final float HOLD = 135, THROWN = 160, ARM_LENGTH = 60, ON_HAND_X = 10, ON_HAND_Y = -53;
    private static final float EYE_X = 37, EYE_Y = -90, EYE = 8.8f;
    private static final float ANTENNA_X = 40, ANTENNA_Y = -119, ANTENNA_TIP_X = 56.4f, ANTENNA_TIP_Y = -149.9f;
    private static final float ANTENNA_WIDTH = 8.4f;
    private static final float LID_OPEN = 62;
    private static final float APPLE_SCALE = 0.47f;
    private static final float DROP_Y = -330, OVER_X = -50, OVER_Y = -330, BELLY_X = 0, BELLY_Y = 22;

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path body = new Path(), apple = new Path();

    BootAnimation() {
        body.addRoundRect(-HALF, BODY_TOP, HALF, BOTTOM, new float[] {0, 0, 0, 0, CORNER, CORNER, CORNER, CORNER},
                Path.Direction.CW);
        apple.setFillType(Path.FillType.EVEN_ODD);
        apple.addCircle(0, 0, 90, Path.Direction.CW);
        apple.addCircle(14, -10, 72, Path.Direction.CW);
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeCap(Paint.Cap.ROUND);
        stroke.setStrokeWidth(ANTENNA_WIDTH);
    }

    private static final float LOGO_WIDTH = 0.2f;

    void drawLogo(Canvas c, float cx, float cy, float unit, float opacity) {
        c.save();
        c.translate(cx, cy);
        float s = unit * LOGO_WIDTH / 180f;
        c.scale(s, s);
        fill.setColor(WHITE);
        fill.setAlpha((int) (255 * opacity));
        c.drawPath(apple, fill);
        c.restore();
    }

    void draw(Canvas c, float cx, float cy, float unit, float t) {
        c.save();
        c.translate(cx, cy);
        c.scale(unit, unit);

        if (t >= APPLE_IN && t < SWALLOWED) drawApproach(c, t);
        float in = cubicOut(seg(t, 0, ROBOT_IN));
        float grow = 0.94f + 0.06f * in, gulp = ring(t - SHUT_END, 7, 16);
        c.scale(grow * (1 + 0.035f * gulp), grow * (1 - 0.05f * gulp), 0, BOTTOM);
        int green = (int) (255 * in);
        drawHead(c, t, green);
        fill.setColor(GREEN);
        fill.setAlpha(green);
        c.drawPath(body, fill);
        float up = ARMS_UP * backOut(seg(t, OPEN, OPENED)) * (1 - smooth(seg(t, SHUT, SHUT_END + 0.25f)));
        for (int side = -1; side <= 1; side += 2) {
            c.save();
            c.rotate(side < 0 ? leftArm(t) : -up, side * ARM_X, BODY_TOP + ARM / 2);
            c.drawRoundRect(side * ARM_X - ARM / 2, BODY_TOP, side * ARM_X + ARM / 2, ARM_BOTTOM, ARM / 2, ARM / 2, fill);
            c.restore();
        }
        if (t >= SHOW) {
            float breath = t < INTRO ? 0 : 0.5f - 0.5f * cos(TAU * (t - INTRO) / BREATH);
            drawApple(c, BELLY_X, BELLY_Y, lerp(0.7f, 1, backOut(seg(t, SHOW, SHOWN))), 0,
                    smooth(seg(t, SHOW, SHOW + 0.3f)) * (1 - 0.22f * breath));
        }
        c.restore();
    }

    private void drawApproach(Canvas c, float t) {
        float x, y, turn = 0;
        if (t < CATCH) {
            x = handX(CATCH);
            y = lerp(DROP_Y, handY(CATCH), seg(t, APPLE_IN, CATCH) * seg(t, APPLE_IN, CATCH));
        } else if (t < HOP) {
            x = handX(t);
            y = handY(t);
        } else {
            float u = seg(t, HOP, SWALLOWED), v = 1 - u, x0 = handX(HOP), y0 = handY(HOP);
            x = v * v * x0 + 2 * u * v * OVER_X + u * u * BELLY_X;
            y = v * v * y0 + 2 * u * v * OVER_Y + u * u * BELLY_Y;
            turn = -24 * sin(TAU / 2 * u);
        }
        drawApple(c, x, y, 1, turn, smooth(seg(t, APPLE_IN, APPLE_IN + 0.2f)));
    }

    private static float leftArm(float t) {
        if (t < WIND) {
            float dt = t - CATCH;
            float knock = dt >= 0 && dt < 0.6f ? -14 * (float) Math.exp(-6 * dt) * sin(14 * dt) : 0;
            return HOLD * backOut(seg(t, RAISE, RAISED)) + knock;
        }
        if (t < FLICK) return HOLD - 12 * smooth(seg(t, WIND, FLICK));
        if (t < HOP) return lerp(HOLD - 12, THROWN, smooth(seg(t, FLICK, HOP)));
        return THROWN * (1 - smooth(seg(t, HOP, SHUT_END)));
    }

    private static float handX(float t) {
        return -ARM_X - ARM_LENGTH * sin(leftArm(t) * TAU / 360) + ON_HAND_X;
    }

    private static float handY(float t) {
        return BODY_TOP + ARM / 2 + ARM_LENGTH * cos(leftArm(t) * TAU / 360) + ON_HAND_Y;
    }

    private void drawApple(Canvas c, float x, float y, float scale, float turn, float opacity) {
        c.save();
        c.translate(x, y);
        c.rotate(turn);
        c.scale(APPLE_SCALE * scale, APPLE_SCALE * scale);
        fill.setColor(WHITE);
        fill.setAlpha((int) (255 * opacity));
        c.drawPath(apple, fill);
        c.restore();
    }

    private void drawHead(Canvas c, float t, int alpha) {
        float lid = LID_OPEN * backOut(seg(t, OPEN, OPENED));
        if (t >= SHUT) {
            float u = seg(t, SHUT, SHUT_END), dt = t - SHUT_END;
            lid = LID_OPEN * (1 - u * u);
            if (dt > 0 && dt < 0.5f) lid = 5 * (float) Math.exp(-9 * dt) * Math.abs(sin(17 * dt));
        }
        float look = smooth(seg(t, LOOK, LOOK + 0.2f)) * (1 - smooth(seg(t, HOP + 0.2f, SWALLOWED)));
        float blink = t < INTRO ? 1 : Math.abs((t - INTRO) % BLINK_EVERY - BLINK_EVERY / 2);
        for (float at : BLINKS) blink = Math.min(blink, Math.abs(t - at));
        float open = blink < 0.08f ? smooth(blink / 0.08f) : 1;

        c.save();
        c.rotate(lid, HALF, HEAD_Y);
        fill.setColor(GREEN);
        fill.setAlpha(alpha);
        c.drawArc(-HALF, HEAD_Y - HALF, HALF, HEAD_Y + HALF, 180, 180, true, fill);
        stroke.setColor(GREEN);
        stroke.setAlpha(alpha);
        c.drawLine(-ANTENNA_X, ANTENNA_Y, -ANTENNA_TIP_X, ANTENNA_TIP_Y, stroke);
        c.drawLine(ANTENNA_X, ANTENNA_Y, ANTENNA_TIP_X, ANTENNA_TIP_Y, stroke);
        fill.setColor(WHITE);
        fill.setAlpha(alpha);
        for (int side = -1; side <= 1; side += 2) {
            float x = side * EYE_X - 4 * look, y = EYE_Y - 3 * look;
            c.drawOval(x - EYE, y - EYE * open, x + EYE, y + EYE * open, fill);
        }
        c.restore();
    }

    private static final float TAU = (float) (2 * Math.PI);

    private static float sin(float a) {
        return (float) Math.sin(a);
    }

    private static float cos(float a) {
        return (float) Math.cos(a);
    }

    private static float lerp(float a, float b, float u) {
        return a + (b - a) * u;
    }

    private static float seg(float t, float from, float to) {
        return Math.max(0, Math.min(1, (t - from) / (to - from)));
    }

    private static float smooth(float u) {
        return u * u * (3 - 2 * u);
    }

    private static float cubicOut(float u) {
        return 1 - (1 - u) * (1 - u) * (1 - u);
    }

    private static float backOut(float u) {
        float v = u - 1;
        return 1 + v * v * (2.7f * v + 1.7f);
    }

    private static float ring(float dt, float damping, float speed) {
        return dt < 0 || dt > 0.8f ? 0 : (float) Math.exp(-damping * dt) * cos(speed * dt);
    }
}
