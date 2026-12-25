package io.github.howlui.browser;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.widget.LinearLayout;

/**
 * A box drawn the way the logo is: by hand, in pencil, going over the line twice and running a
 * little past where it began. A port of ui/src/sketch.ts.
 */
final class SketchBox extends LinearLayout {
    private static final float STEP = 5, PAST_THE_START = 34, RADIUS = 16, MARGIN = 6;
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final float density;
    private Path first = new Path(), second = new Path();

    SketchBox(Context context) {
        super(context);
        density = getResources().getDisplayMetrics().density;
        setWillNotDraw(false);
        setGravity(android.view.Gravity.CENTER_VERTICAL);
        int margin = Math.round(MARGIN * density);
        setPadding(margin, margin, margin, margin);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(1.3f * density);
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);
    }

    @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        float width = w / density - 2 * MARGIN, height = h / density - 2 * MARGIN;
        if (width < 2 * RADIUS || height < 2 * RADIUS) return;
        first = line(width, height, 0, 0, 0);
        second = line(width, height, 260, 2.6f, 1.6f);
    }

    @Override protected void onDraw(Canvas canvas) {
        float m = MARGIN * density;
        paint.setStyle(Paint.Style.FILL); // no snowflakes behind the words
        paint.setColor(Ui.INK);
        canvas.drawRoundRect(m, m, getWidth() - m, getHeight() - m, RADIUS * density, RADIUS * density, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setColor(Ui.SMUDGE);
        paint.setAlpha(217);
        canvas.drawPath(first, paint);
        paint.setAlpha(102);
        canvas.drawPath(second, paint);
    }

    private Path line(float width, float height, float start, float seed, float spread) {
        float w = width + 2 * spread, h = height + 2 * spread;
        double around = 2 * (w + h - 4 * RADIUS) + 2 * Math.PI * RADIUS;
        Path path = new Path();
        float[] at = new float[2];
        for (float along = 0; along <= around + PAST_THE_START; along += STEP) {
            double wobble = Math.sin(along * 0.019 + seed) * 1.1 + Math.sin(along * 0.071 + seed * 3) * 0.45;
            alongEdge(w, h, (start + along) % around, wobble, at);
            float x = (at[0] - spread + MARGIN) * density, y = (at[1] - spread + MARGIN) * density;
            if (along == 0) path.moveTo(x, y); else path.lineTo(x, y);
        }
        return path;
    }

    /** The point this far clockwise around a rounded box, from the start of its top edge, moved outwards. */
    private static void alongEdge(float width, float height, double distance, double out, float[] at) {
        double corner = Math.PI / 2 * RADIUS, w = width - 2 * RADIUS, h = height - 2 * RADIUS, left = distance, reach = RADIUS + out;
        double[][] sides = {{0, 0, 1, 0, w}, {w, 0, 0, 1, h}, {w, h, -1, 0, w}, {0, h, 0, -1, h}};
        for (int i = 0; ; i++) {
            double x = sides[i][0], y = sides[i][1], dx = sides[i][2], dy = sides[i][3], length = sides[i][4], ox = dy, oy = -dx;
            if (left <= length) {
                at[0] = (float) (RADIUS + x + dx * left + ox * reach);
                at[1] = (float) (RADIUS + y + dy * left + oy * reach);
                return;
            }
            left -= length;
            if (left <= corner || i == 3) {
                double turn = Math.min(left, corner) / RADIUS;
                double tx = ox * Math.cos(turn) + dx * Math.sin(turn), ty = oy * Math.cos(turn) + dy * Math.sin(turn);
                at[0] = (float) (RADIUS + x + dx * length + tx * reach);
                at[1] = (float) (RADIUS + y + dy * length + ty * reach);
                return;
            }
            left -= corner;
        }
    }
}
