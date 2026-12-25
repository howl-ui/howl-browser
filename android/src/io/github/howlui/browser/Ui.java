package io.github.howlui.browser;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Colours and small building blocks. The colours are those of ui/static/base.css. */
final class Ui {
    static final int INK = 0xff17181b, GRAPHITE = 0xff26282d, PENCIL = 0xff383b42, FAINT = 0xff7e828b, SMUDGE = 0xffa6a9b0,
            PAPER = 0xfff0efec, DANGER = 0xfff27a6b;
    static final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;

    private Ui() {}

    static int dp(Context c, float dp) { return Math.round(dp * c.getResources().getDisplayMetrics().density); }

    static Drawable round(Context c, int color, float radius) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(c, radius));
        return d;
    }

    /** A background that answers a touch. {@code color} 0 leaves it see-through. */
    static Drawable touch(Context c, int color, float radius) {
        return new RippleDrawable(ColorStateList.valueOf(0x30ffffff), color == 0 ? null : round(c, color, radius), round(c, 0xffffffff, radius));
    }

    static TextView text(Context c, String text, float size, int color) {
        TextView v = new TextView(c);
        v.setText(text);
        v.setTextSize(size);
        v.setTextColor(color);
        return v;
    }

    static TextView oneLine(TextView v) {
        v.setSingleLine(true);
        v.setEllipsize(TextUtils.TruncateAt.END);
        return v;
    }

    static ImageView icon(Context c, int drawable, int color) {
        ImageView v = new ImageView(c);
        v.setImageResource(drawable);
        v.setImageTintList(ColorStateList.valueOf(color));
        v.setScaleType(ImageView.ScaleType.CENTER);
        return v;
    }

    static ImageView button(Context c, int drawable, String name, View.OnClickListener onClick) {
        ImageView v = icon(c, drawable, PAPER);
        v.setContentDescription(name);
        v.setTooltipText(name);
        v.setBackground(touch(c, 0, 24));
        v.setOnClickListener(onClick);
        return v;
    }

    static void enable(View v, boolean on) {
        v.setEnabled(on);
        v.setAlpha(on ? 1 : 0.35f);
    }

    static LinearLayout row(Context c) {
        LinearLayout row = new LinearLayout(c);
        row.setGravity(Gravity.CENTER_VERTICAL);
        return row;
    }

    static LinearLayout column(Context c) {
        LinearLayout column = new LinearLayout(c);
        column.setOrientation(LinearLayout.VERTICAL);
        return column;
    }

    static LinearLayout.LayoutParams at(int width, int height, float weight) { return new LinearLayout.LayoutParams(width, height, weight); }

    /** A line of a list: a picture, a title, and a quieter line under it. */
    static LinearLayout item(Context c, View picture, String title, String under) {
        LinearLayout row = row(c);
        row.setMinimumHeight(dp(c, 52));
        row.setPadding(dp(c, 16), dp(c, 6), dp(c, 8), dp(c, 6));
        if (picture != null) {
            LinearLayout.LayoutParams p = at(dp(c, 24), dp(c, 24), 0);
            p.rightMargin = dp(c, 16);
            row.addView(picture, p);
        }
        LinearLayout words = column(c);
        words.addView(oneLine(text(c, title, 16, PAPER)));
        if (under != null && !under.isEmpty()) words.addView(under.length() > 60 && under.indexOf(' ') > 0 ? text(c, under, 13, SMUDGE) : oneLine(text(c, under, 13, SMUDGE)));
        row.addView(words, at(0, WRAP, 1));
        return row;
    }

    /** The first letter of a site, for when it has no picture. */
    static TextView letter(Context c, String host) {
        String name = host.startsWith("www.") ? host.substring(4) : host;
        TextView v = text(c, name.isEmpty() ? "?" : name.substring(0, 1).toUpperCase(java.util.Locale.ROOT), 13, PAPER);
        v.setGravity(Gravity.CENTER);
        v.setTypeface(Typeface.DEFAULT_BOLD);
        v.setBackground(round(c, PENCIL, 6));
        v.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        return v;
    }

    static String plainHost(String url) {
        String host = Address.hostOf(url);
        return host.startsWith("www.") ? host.substring(4) : host;
    }
}
