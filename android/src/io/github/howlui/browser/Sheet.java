package io.github.howlui.browser;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Insets;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** A panel that comes up from the bottom, where the thumb is. */
final class Sheet {
    final Activity activity;
    final LinearLayout body;
    private final Dialog dialog;
    private Runnable onDismiss;

    Sheet(Activity activity, String title) {
        this.activity = activity;
        dialog = new Dialog(activity, R.style.Sheet);
        body = Ui.column(activity);
        body.setPadding(0, Ui.dp(activity, 8), 0, Ui.dp(activity, 12));
        if (title != null) {
            TextView heading = Ui.text(activity, title, 18, Ui.PAPER);
            heading.setAccessibilityHeading(true);
            heading.setPadding(Ui.dp(activity, 16), Ui.dp(activity, 12), Ui.dp(activity, 16), Ui.dp(activity, 8));
            body.addView(heading);
        }
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(body);
        GradientDrawable back = new GradientDrawable();
        float r = Ui.dp(activity, 16);
        back.setColor(Ui.GRAPHITE);
        back.setCornerRadii(new float[]{r, r, r, r, 0, 0, 0, 0});
        scroll.setBackground(back);
        scroll.setClipToOutline(true);
        scroll.setClickable(true); // a touch between the lines does not close it
        FrameLayout root = new FrameLayout(activity);
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(Ui.MATCH, Ui.WRAP, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        int wide = Ui.dp(activity, 560);
        if (activity.getResources().getDisplayMetrics().widthPixels > wide) p.width = wide;
        root.addView(scroll, p);
        root.setOnClickListener(v -> dialog.dismiss());
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                Insets i = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                v.setPadding(i.left, i.top + Ui.dp(activity, 24), i.right, 0);
                scroll.setPadding(0, 0, 0, i.bottom);
            } else {
                v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop() + Ui.dp(activity, 24), insets.getSystemWindowInsetRight(), 0);
                scroll.setPadding(0, 0, 0, insets.getSystemWindowInsetBottom());
            }
            return insets;
        });
        dialog.setContentView(root);
        Window window = dialog.getWindow();
        window.setLayout(Ui.MATCH, Ui.MATCH);
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        if (Build.VERSION.SDK_INT >= 30) window.setDecorFitsSystemWindows(false);
        else root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        if (Howl.isPrivate()) window.addFlags(WindowManager.LayoutParams.FLAG_SECURE);
        dialog.setOnDismissListener(d -> { if (onDismiss != null) onDismiss.run(); });
    }

    Sheet item(int icon, String title, String under, Runnable action) {
        return item(Ui.icon(activity, icon, Ui.PAPER), title, under, action);
    }

    Sheet item(View picture, String title, String under, Runnable action) {
        LinearLayout row = Ui.item(activity, picture, title, under);
        row.setBackground(Ui.touch(activity, 0, 0));
        row.setOnClickListener(v -> {
            dismiss();
            action.run();
        });
        body.addView(row);
        return this;
    }

    Sheet words(String text) {
        TextView v = Ui.text(activity, text, 15, Ui.SMUDGE);
        v.setLineSpacing(0, 1.15f);
        v.setPadding(Ui.dp(activity, 16), 0, Ui.dp(activity, 16), Ui.dp(activity, 12));
        body.addView(v);
        return this;
    }

    /** A yes-or-no question. {@code no} also runs when the sheet is put away. */
    static void ask(Activity activity, String title, String text, String yes, Runnable onYes, Runnable onNo) {
        Sheet sheet = new Sheet(activity, title);
        if (text != null) sheet.words(text);
        boolean[] agreed = {false};
        LinearLayout buttons = Ui.row(activity);
        buttons.setPadding(Ui.dp(activity, 16), Ui.dp(activity, 4), Ui.dp(activity, 16), Ui.dp(activity, 4));
        TextView no = choice(activity, "Not now", Ui.PENCIL, Ui.PAPER), ok = choice(activity, yes, Ui.PAPER, Ui.INK);
        no.setOnClickListener(v -> sheet.dismiss());
        ok.setOnClickListener(v -> {
            agreed[0] = true;
            sheet.dismiss();
        });
        LinearLayout.LayoutParams first = Ui.at(0, Ui.dp(activity, 48), 1), second = Ui.at(0, Ui.dp(activity, 48), 1);
        second.leftMargin = Ui.dp(activity, 12);
        buttons.addView(no, first);
        buttons.addView(ok, second);
        sheet.body.addView(buttons);
        sheet.onDismiss = () -> {
            if (agreed[0]) onYes.run();
            else if (onNo != null) onNo.run();
        };
        sheet.show();
    }

    static TextView choice(Activity activity, String text, int color, int textColor) {
        TextView v = Ui.oneLine(Ui.text(activity, text, 15, textColor));
        v.setGravity(Gravity.CENTER);
        v.setPadding(Ui.dp(activity, 16), 0, Ui.dp(activity, 16), 0);
        v.setBackground(Ui.touch(activity, color, 12));
        return v;
    }

    void show() { if (!activity.isFinishing()) dialog.show(); else if (onDismiss != null) onDismiss.run(); }
    void dismiss() { dialog.dismiss(); }
}
