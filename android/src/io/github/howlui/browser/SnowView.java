package io.github.howlui.browser;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.os.PowerManager;
import android.os.SystemClock;
import android.view.View;
import java.util.Random;

/**
 * Snow for the start page: it falls, and it lies along the bottom. A port of ui/src/snow.ts. It moves
 * at 30 frames a second, and rests when it cannot be seen, in battery saver, and where animations are off.
 */
final class SnowView extends View {
    private static final long FRAME = 33;
    private static final float AREA = 4200; // one flake for this many square dp: a phone is smaller than a window
    private static final int MOST = 160, GROUND = 130;
    private final Random random = new Random();
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final RectF place = new RectF();
    private final float density;
    private final Bitmap flake = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888);
    private final Runnable step = this::step;
    private Bitmap far, near;
    private float[][] flakes = new float[0][]; // x, y, near, size, speed, sway, turn, phase, light
    private double time = 20 + Math.random() * 60;
    private long last;
    private boolean moving;

    SnowView(Context context) {
        super(context);
        density = getResources().getDisplayMetrics().density;
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        Paint glow = new Paint();
        glow.setShader(new RadialGradient(32, 32, 32, new int[]{0xffffffff, 0xd9fafbff, 0x00f0f4ff}, new float[]{0, 0.35f, 1}, Shader.TileMode.CLAMP));
        new Canvas(flake).drawCircle(32, 32, 32, glow);
    }

    @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        float width = w / density, height = h / density;
        int count = Math.min(MOST, Math.round(width * height / AREA));
        flakes = new float[count][];
        for (int i = 0; i < count; i++) {
            float close = (float) Math.pow(random.nextFloat(), 3); // most are far away: small, faint and slow
            flakes[i] = new float[]{random.nextFloat(), random.nextFloat(), close, 1.4f + close * 5 + random.nextFloat() * 0.8f,
                    20 + close * 48 + random.nextFloat() * 10, 3 + random.nextFloat() * 9 + close * 8, 0.4f + random.nextFloat() * 0.8f,
                    random.nextFloat() * 7, 0.35f + random.nextFloat() * 0.35f + close * 0.15f};
        }
        if (w > 0 && w != oldW) {
            far = drift(w, 56, 17, 3.4, 0xff7f8797, 0xff4d5462);
            near = drift(w, 34, 11, 1, 0xffeceff5, 0xffa4adbd);
        }
    }

    /** Snow that has been lying for a while: long, uneven drifts with light on the slopes that face left. */
    private Bitmap drift(int w, float base, float tall, double seed, int top, int bottom) {
        Bitmap bitmap = Bitmap.createBitmap(w, Math.round(GROUND * density), Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(bitmap);
        canvas.scale(density, density);
        float width = w / density;
        Path path = new Path();
        path.moveTo(-3, GROUND + 3);
        for (float x = -3; x <= width + 6; x += 3) path.lineTo(x, surface(x, width, base, tall, seed));
        path.lineTo(width + 6, GROUND + 3);
        path.close();
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setShader(new LinearGradient(0, GROUND - base - tall, 0, GROUND, top, bottom, Shader.TileMode.CLAMP));
        p.setShadowLayer(5, 0, 0, top); // loose snow on the edge
        canvas.drawPath(path, p);
        p.clearShadowLayer();
        canvas.clipPath(path);
        for (float x = 0; x <= width; x += 2) {
            double slope = hills(x - 30, width, tall, seed) - hills(x + 30, width, tall, seed); // above 0 where it falls away to the right
            int side = slope > 0 ? alpha(0x3a4662, Math.min(0.4, slope * 0.055)) : alpha(0xffffff, Math.min(0.45, -slope * 0.06));
            float y = surface(x, width, base, tall, seed);
            p.setShader(new LinearGradient(0, y, 0, y + base, side, side & 0xffffff, Shader.TileMode.CLAMP));
            p.setAntiAlias(false);
            canvas.drawRect(x, y - 4, x + 2, y + base + 4, p);
        }
        p.setShader(null);
        Random grain = new Random(Math.round(seed * 1000)); // the same every time
        for (int i = 0; i < width * 1.4; i++) {
            float x = grain.nextFloat() * width, deep = grain.nextFloat();
            p.setColor(grain.nextBoolean() ? 0x59ffffff : 0x21465064);
            float y = surface(x, width, base, tall, seed) + deep * deep * base;
            canvas.drawRect(x, y, x + 1 + grain.nextFloat() * 1.4f, y + 1, p);
        }
        return bitmap;
    }

    private static int alpha(int color, double a) { return (int) (a * 255) << 24 | color; }
    private static double hills(double x, double width, double tall, double seed) {
        return Math.sin((width - x) * 0.0117 + seed) * tall + Math.sin((width - x) * 0.029 + seed * 2.3) * tall * 0.4;
    }
    private static float surface(double x, double width, double base, double tall, double seed) {
        return (float) (GROUND - base - hills(x, width, tall, seed) - Math.sin(x * 0.041 + seed * 5) * 1.1 - Math.sin(x * 0.19 + seed) * 0.35);
    }

    @Override protected void onDraw(Canvas canvas) {
        if (far == null) return;
        paint.setAlpha(255);
        canvas.drawBitmap(far, 0, getHeight() - far.getHeight(), paint);
        double width = getWidth() / density, height = getHeight() / density + 24, across = width + 40;
        double wind = time * 7 + Math.sin(time * 0.13) * 60 + Math.sin(time * 0.37) * 18;
        for (float[] f : flakes) {
            double x = f[0] * across + wind * (0.4 + f[2]) + Math.sin(time * f[6] + f[7]) * f[5];
            double y = (f[1] * height + time * f[4]) % height;
            float left = (float) (((x % across) + across) % across - 20 - f[3]) * density, top = (float) (y - 12 - f[3]) * density, size = f[3] * 2 * density;
            place.set(left, top, left + size, top + size);
            paint.setAlpha((int) (f[8] * 255));
            canvas.drawBitmap(flake, null, place, paint);
        }
        paint.setAlpha(255);
        canvas.drawBitmap(near, 0, getHeight() - near.getHeight(), paint);
    }

    private void step() {
        long now = SystemClock.uptimeMillis();
        time += Math.min(now - last, 100) / 1000.0;
        last = now;
        invalidate();
        postDelayed(step, FRAME);
    }

    private void check() {
        PowerManager power = getContext().getSystemService(PowerManager.class);
        boolean move = isShown() && hasWindowFocus() && ValueAnimator.areAnimatorsEnabled() && !power.isPowerSaveMode();
        if (move == moving) return;
        moving = move;
        removeCallbacks(step);
        last = SystemClock.uptimeMillis();
        if (move) post(step);
    }

    @Override public void onVisibilityAggregated(boolean visible) {
        super.onVisibilityAggregated(visible);
        check();
    }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        check();
    }

    @Override protected void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        removeCallbacks(step);
        moving = false;
    }
}
