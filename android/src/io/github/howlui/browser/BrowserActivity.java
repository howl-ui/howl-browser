package io.github.howlui.browser;

import android.Manifest;
import android.app.Activity;
import android.app.DownloadManager;
import android.app.role.RoleManager;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Insets;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.text.format.DateUtils;
import android.text.format.Formatter;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.webkit.CookieManager;
import android.webkit.GeolocationPermissions;
import android.webkit.PermissionRequest;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebStorage;
import android.webkit.WebView;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** The browser: the page or the start page above, the bar below, and what opens over them. */
public class BrowserActivity extends Activity {
    private static final int FILES = 1, DEVICE = 2, LOCATION = 3, BROWSER = 4;
    private static final int AWAKE = 6; // tabs that keep their page in memory

    Store store;
    private final boolean secret = Howl.isPrivate();
    private final List<Tab> tabs = new ArrayList<>();
    private Tab current;

    private FrameLayout root, content, panel;
    private LinearLayout main, bar, homeButtons, pill, findBar, typing, suggestions;
    private ScrollView home;
    private LinearLayout homeColumn;
    private SnowView snow;
    private View problemView, line;
    private ImageView back, shield, reload;
    private TextView place, count, tabCount, findCount;
    private EditText address, find;
    private Runnable panelBack;

    private View video;
    private WebChromeClient.CustomViewCallback videoDone;
    private ValueCallback<Uri[]> filesDone;
    private PermissionRequest device;
    private Runnable locationYes, locationNo;

    // ---- Life of the window

    @Override protected void onCreate(Bundle state) {
        super.onCreate(null); // the tabs are kept in a file of their own
        store = new Store(this);
        if (secret) getWindow().addFlags(WindowManager.LayoutParams.FLAG_SECURE); // not among the recent apps
        build();
        if (Build.VERSION.SDK_INT >= 33) getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::goBack);
        if (!secret) restore();
        if (!open(getIntent())) select(current != null ? current : newTab(null));
        if (!secret) lookForUpdate(false);
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (!open(intent) && secret && !current.isHome()) select(newTab(null)); // "New private tab", from the other window
    }

    /** Opens what another app asks for: an address or a search, never anything else. */
    private boolean open(Intent intent) {
        if (intent == null || (intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) != 0) return false;
        String to = null;
        if (Intent.ACTION_VIEW.equals(intent.getAction())) to = intent.getDataString();
        else if (Intent.ACTION_WEB_SEARCH.equals(intent.getAction())) to = intent.getStringExtra(android.app.SearchManager.QUERY);
        if (to == null || to.trim().isEmpty()) return false;
        if (Intent.ACTION_VIEW.equals(intent.getAction()) && !URLUtil.isNetworkUrl(to)) return false;
        closePanels();
        select(newTab(null));
        go(to);
        return true;
    }

    @Override protected void onStart() {
        super.onStart();
        if (current != null && current.web != null) {
            current.web.onResume();
            current.web.resumeTimers();
        }
    }

    @Override protected void onStop() {
        super.onStop();
        save();
        CookieManager.getInstance().flush();
        if (current != null && current.web != null && !isInMultiWindowMode()) {
            current.web.onPause();
            current.web.pauseTimers();
        }
    }

    @Override protected void onDestroy() {
        for (Tab tab : tabs) tab.destroy();
        store.close();
        super.onDestroy();
        if (secret && isFinishing()) {
            ((Howl) getApplication()).forgetPrivate();
            android.os.Process.killProcess(android.os.Process.myPid()); // and with it whatever was in memory
        }
    }

    @Override public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (level == TRIM_MEMORY_RUNNING_LOW || level == TRIM_MEMORY_RUNNING_CRITICAL || level >= TRIM_MEMORY_BACKGROUND)
            for (Tab tab : tabs) if (tab != current) tab.sleep();
    }

    @SuppressWarnings("deprecation") // the way before Android 13
    @Override public void onBackPressed() { goBack(); }

    private void goBack() {
        if (video != null) leaveFullscreen();
        else if (typing.getVisibility() == View.VISIBLE) stopTyping();
        else if (panel.getVisibility() == View.VISIBLE) panelBack.run();
        else if (findBar.getVisibility() == View.VISIBLE) stopFinding();
        else if (!current.goBack()) {
            if (current.parent != null) close(current);
            else moveTaskToBack(true);
        }
    }

    private void restore() {
        try {
            JSONObject saved = new JSONObject(new String(Files.readAllBytes(tabsFile().toPath()), StandardCharsets.UTF_8));
            JSONArray list = saved.getJSONArray("tabs");
            for (int i = 0; i < list.length(); i++) {
                Tab tab = new Tab(this, null);
                tab.url = list.getJSONObject(i).getString("url");
                tab.title = list.getJSONObject(i).getString("title");
                tab.icon = icon(tab.url);
                tabs.add(tab);
            }
            if (!tabs.isEmpty()) current = tabs.get(Math.max(0, Math.min(tabs.size() - 1, saved.getInt("current"))));
        } catch (IOException | JSONException e) {
            // The first start, or a file cut short: begin with an empty tab.
        }
    }

    private void save() {
        if (secret) return;
        try {
            JSONArray list = new JSONArray();
            for (Tab tab : tabs) list.put(new JSONObject().put("url", tab.url.startsWith("http") ? tab.url : "").put("title", tab.title));
            File part = new File(getFilesDir(), "tabs.part");
            Files.write(part.toPath(), new JSONObject().put("tabs", list).put("current", tabs.indexOf(current)).toString().getBytes(StandardCharsets.UTF_8));
            if (!part.renameTo(tabsFile())) throw new IOException("Could not replace the file");
        } catch (IOException | JSONException e) {
            android.util.Log.w("Howl", "The tabs were not saved", e);
        }
    }

    private File tabsFile() { return new File(getFilesDir(), "tabs.json"); }

    // ---- Tabs

    private Tab newTab(Tab parent) {
        Tab tab = new Tab(this, parent);
        tabs.add(tab);
        return tab;
    }

    /** A tab that a page opened. */
    void add(Tab tab) {
        tabs.add(tabs.indexOf(tab.parent) + 1, tab);
        select(tab);
    }

    private void select(Tab tab) {
        stopFinding();
        if (current != null && current != tab && current.web != null) {
            current.web.onPause();
            detach(current.web);
        }
        current = tab;
        tab.show();
        attach();
        List<Tab> awake = new ArrayList<>();
        for (Tab t : tabs) if (t.web != null) awake.add(t);
        awake.sort((a, b) -> Long.compare(a.used, b.used));
        for (int i = 0; i < awake.size() - AWAKE; i++) if (awake.get(i) != current) awake.get(i).sleep();
        changed(tab);
    }

    private void attach() {
        WebView web = current.web;
        if (web == null || web.getParent() != null) return;
        content.addView(web, 0, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
        web.onResume();
        web.resumeTimers();
    }

    void detach(WebView web) { if (web.getParent() != null) ((ViewGroup) web.getParent()).removeView(web); }

    void close(Tab tab) {
        int at = tabs.indexOf(tab);
        if (at < 0) return;
        tabs.remove(at);
        tab.destroy();
        if (tab != current) {
            changed(current);
            return;
        }
        current = null;
        if (tabs.isEmpty() && secret) {
            finishAndRemoveTask();
            return;
        }
        select(tabs.contains(tab.parent) ? tab.parent : tabs.isEmpty() ? newTab(null) : tabs.get(Math.max(0, at - 1)));
    }

    /** The engine's process for this page ended. */
    void gone(WebView web) {
        for (Tab tab : tabs) if (tab.web == web) tab.destroy();
        if (current != null && current.web == null && !isFinishing()) content.post(() -> {
            if (current == null) return;
            current.show();
            attach();
        });
    }

    /** Opens what was typed: an address, or a search. */
    private void go(String typed) {
        Address a = Address.parse(typed, Blocker.suffixes());
        if (a.kind == Address.Kind.EMPTY) return;
        current.load(a.kind == Address.Kind.URL ? a.text : Address.searchUrl(store.engine().url, a.text), a.guessed);
        attach();
    }

    private void openInNewTab(String url, boolean inFront) {
        Tab tab = new Tab(this, null);
        tabs.add(tabs.indexOf(current) + 1, tab);
        tab.load(url);
        if (inFront) select(tab);
        else {
            changed(current);
            say("Opened in a new tab");
        }
    }

    void later(Runnable what) { content.post(what); }

    // ---- News from the tabs

    void changed(Tab tab) {
        if (tab != current || current == null) return;
        attach();
        boolean atHome = tab.isHome();
        home.setVisibility(atHome ? View.VISIBLE : View.GONE);
        boolean snowing = atHome && !secret && store.on("snow", true);
        snow.setVisibility(snowing ? View.VISIBLE : View.GONE);
        if (atHome) fillHome();
        if (tab.web != null) tab.web.setVisibility(atHome || tab.problem != null ? View.INVISIBLE : View.VISIBLE);
        if (problemView != null) content.removeView(problemView);
        problemView = tab.problem == null || atHome ? null : problem(tab.problem);
        if (problemView != null) content.addView(problemView, 1 + content.indexOfChild(home));
        homeButtons.setVisibility(atHome ? View.VISIBLE : View.GONE);
        pill.setVisibility(atHome ? View.GONE : View.VISIBLE);
        back.setVisibility(atHome ? View.GONE : View.VISIBLE);
        place.setText(tab.url.startsWith("http") ? Ui.plainHost(tab.url) : tab.url);
        place.setContentDescription("Address: " + tab.url);
        tabCount.setText(tabs.size() > 99 ? ":D" : String.valueOf(tabs.size()));
        tabCount.setContentDescription("Tabs, " + tabs.size() + " open");
        counted(tab);
        progressed(tab);
    }

    void counted(Tab tab) {
        if (tab != current) return;
        boolean plain = tab.url.startsWith("http://"), off = !Blocker.on || Blocker.isUnblocked(Address.hostOf(tab.url));
        shield.setImageResource(plain ? R.drawable.ic_warning : off ? R.drawable.ic_shield_off : R.drawable.ic_shield);
        shield.setImageTintList(android.content.res.ColorStateList.valueOf(plain ? Ui.DANGER : Ui.SMUDGE));
        int n = tab.blocked.get();
        count.setText(n > 999 ? "999+" : String.valueOf(n));
        count.setVisibility(off || n == 0 ? View.GONE : View.VISIBLE);
    }

    void progressed(Tab tab) {
        if (tab != current) return;
        boolean loading = tab.progress < 100 && !tab.isHome() && tab.problem == null;
        line.setVisibility(loading ? View.VISIBLE : View.INVISIBLE);
        line.setPivotX(0);
        line.setScaleX(Math.max(0.06f, tab.progress / 100f));
        reload.setImageResource(loading ? R.drawable.ic_close : R.drawable.ic_reload);
        reload.setContentDescription(loading ? "Stop" : "Reload");
    }

    void visited(Tab tab) { if (!secret && tab.url.startsWith("http")) store.visited(tab.url, tab.title); }
    void titled(Tab tab) { if (!secret && tab.url.startsWith("http")) store.titled(tab.url, tab.title); }

    void pictured(Tab tab) {
        if (secret || !store.isBookmarked(tab.url)) return;
        keepIcon(tab);
    }

    private void keepIcon(Tab tab) {
        if (tab.icon == null) return;
        File to = iconFile(tab.url);
        to.getParentFile().mkdirs();
        try (FileOutputStream out = new FileOutputStream(to)) {
            tab.icon.compress(Bitmap.CompressFormat.PNG, 100, out);
        } catch (IOException e) {
            to.delete(); // the first letter stands in for it
        }
    }

    private File iconFile(String url) { return new File(getFilesDir(), "icons/" + Address.hostOf(url).replaceAll("[^a-z0-9.-]", "_") + ".png"); }
    private Bitmap icon(String url) { return url.isEmpty() ? null : BitmapFactory.decodeFile(iconFile(url).getPath()); }

    private View picture(Bitmap icon, String url) {
        if (icon == null) return Ui.letter(this, Address.hostOf(url));
        ImageView v = new ImageView(this);
        v.setImageBitmap(icon);
        return v;
    }

    // ---- The window

    private int dp(float v) { return Ui.dp(this, v); }

    private void build() {
        root = new FrameLayout(this);
        root.setBackgroundColor(Ui.INK);
        main = Ui.column(this);
        content = new FrameLayout(this);
        content.setClipChildren(true);
        snow = new SnowView(this);
        content.addView(snow, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
        buildHome();
        content.addView(home, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
        main.addView(content, Ui.at(Ui.MATCH, 0, 1));
        line = new View(this);
        line.setBackgroundColor(Ui.PAPER);
        main.addView(line, Ui.at(Ui.MATCH, dp(2), 0));
        buildFind();
        buildBar();
        root.addView(main, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
        panel = new FrameLayout(this);
        panel.setBackgroundColor(Ui.INK);
        panel.setClickable(true);
        panel.setVisibility(View.GONE);
        root.addView(panel, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
        buildTyping();
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            int[] room;
            if (Build.VERSION.SDK_INT >= 30) {
                Insets i = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                room = new int[]{i.left, i.top, i.right, i.bottom};
            } else {
                room = new int[]{insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(), insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom()};
            }
            for (View part : new View[]{main, panel, typing}) part.setPadding(room[0], room[1], room[2], room[3]);
            return insets;
        });
        if (Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);
        else root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        setContentView(root);
    }

    private void buildHome() {
        home = new ScrollView(this);
        home.setFillViewport(true);
        home.setVerticalScrollBarEnabled(false);
        homeColumn = Ui.column(this);
        homeColumn.setGravity(Gravity.CENTER_HORIZONTAL);
        home.addView(homeColumn);
        home.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            if (b - t != ob - ot && home.getVisibility() == View.VISIBLE) home.post(this::fillHome);
        });
    }

    private void fillHome() {
        homeColumn.removeAllViews();
        int height = home.getHeight() > 0 ? home.getHeight() : getResources().getDisplayMetrics().heightPixels;
        boolean low = height < dp(420);
        int logo = dp(low ? 80 : 148);
        homeColumn.setPadding(dp(20), Math.max(dp(16), Math.round((height - logo - dp(200)) * 0.36f)), dp(20), dp(108)); // above the lying snow

        ImageView picture = new ImageView(this);
        picture.setImageResource(R.drawable.howl);
        picture.setContentDescription("Howl");
        homeColumn.addView(picture, Ui.at(logo, logo, 0));

        SketchBox box = new SketchBox(this);
        Store.Engine engine = store.engine();
        LinearLayout choose = Ui.row(this);
        choose.setPadding(dp(14), 0, dp(6), 0);
        choose.setBackground(Ui.touch(this, 0, 14));
        choose.setContentDescription("Search with " + engine.name + ". Change it");
        choose.addView(engineLogo(engine), Ui.at(dp(22), dp(22), 0));
        choose.addView(Ui.icon(this, R.drawable.ic_down, Ui.SMUDGE), Ui.at(dp(22), dp(22), 0));
        choose.setOnClickListener(v -> chooseEngine());
        box.addView(choose, Ui.at(Ui.WRAP, Ui.MATCH, 0));
        View edge = new View(this);
        edge.setBackgroundColor(Ui.PENCIL);
        box.addView(edge, Ui.at(dp(1), dp(24), 0));
        TextView hint = Ui.oneLine(Ui.text(this, "Search or enter an address", 16, Ui.FAINT));
        hint.setGravity(Gravity.CENTER_VERTICAL);
        hint.setPadding(dp(14), 0, dp(14), 0);
        hint.setBackground(Ui.touch(this, 0, 14));
        hint.setOnClickListener(v -> type(""));
        box.addView(hint, Ui.at(0, Ui.MATCH, 1));
        LinearLayout.LayoutParams p = Ui.at(Math.min(getResources().getDisplayMetrics().widthPixels - dp(28), dp(560)), dp(56 + 12), 0);
        p.topMargin = dp(low ? 14 : 30);
        p.leftMargin = p.rightMargin = -dp(6);
        homeColumn.addView(box, p);

        if (secret) {
            TextView note = Ui.text(this, "This window is private. When you close its last tab, Howl deletes its history, cookies and site data. "
                    + "Sites and your network can still see you.", 14, Ui.SMUDGE);
            note.setGravity(Gravity.CENTER);
            note.setLineSpacing(0, 1.15f);
            note.setPadding(dp(12), dp(20), dp(12), 0);
            homeColumn.addView(note, Ui.at(Ui.WRAP, Ui.WRAP, 0));
            return;
        }
        List<Store.Page> pages = store.bookmarks();
        LinearLayout row = null;
        for (int i = 0; i < Math.min(8, pages.size()); i++) {
            if (i % 4 == 0) {
                row = Ui.row(this);
                row.setGravity(Gravity.CENTER_HORIZONTAL);
                LinearLayout.LayoutParams r = Ui.at(Ui.WRAP, Ui.WRAP, 0);
                r.topMargin = dp(i == 0 ? 18 : 4);
                homeColumn.addView(row, r);
            }
            Store.Page page = pages.get(i);
            LinearLayout site = Ui.column(this);
            site.setGravity(Gravity.CENTER_HORIZONTAL);
            site.setPadding(dp(4), dp(12), dp(4), dp(10));
            site.setBackground(Ui.touch(this, 0, 10));
            site.addView(picture(icon(page.url), page.url), Ui.at(dp(28), dp(28), 0));
            TextView name = Ui.oneLine(Ui.text(this, page.title, 12, Ui.SMUDGE));
            name.setPadding(0, dp(8), 0, 0);
            site.addView(name);
            site.setOnClickListener(v -> go(page.url));
            site.setOnLongClickListener(v -> {
                pageMenu(page, true, () -> changed(current));
                return true;
            });
            row.addView(site, Ui.at(dp(78), Ui.WRAP, 0));
        }
    }

    private View engineLogo(Store.Engine engine) {
        if (engine.logo == 0) return Ui.icon(this, R.drawable.ic_search, Ui.PAPER);
        ImageView v = new ImageView(this);
        v.setImageResource(engine.logo);
        return v;
    }

    private void buildBar() {
        bar = Ui.row(this);
        bar.setBackgroundColor(Ui.GRAPHITE);
        bar.setPadding(dp(4), 0, dp(4), 0);
        back = Ui.button(this, R.drawable.ic_back, "Back", v -> goBack());
        bar.addView(back, Ui.at(dp(44), dp(48), 0));

        homeButtons = Ui.row(this);
        homeButtons.addView(Ui.button(this, R.drawable.ic_bookmarks, "Bookmarks", v -> showPages(true)), Ui.at(dp(48), dp(48), 0));
        if (!secret) homeButtons.addView(Ui.button(this, R.drawable.ic_history, "History", v -> showPages(false)), Ui.at(dp(48), dp(48), 0));
        bar.addView(homeButtons, Ui.at(0, dp(48), 1));

        pill = Ui.row(this);
        pill.setBackground(Ui.round(this, Ui.INK, 20));
        LinearLayout guard = Ui.row(this);
        guard.setPadding(dp(10), 0, dp(6), 0);
        guard.setContentDescription("Protection on this site");
        guard.setBackground(Ui.touch(this, 0, 20));
        shield = Ui.icon(this, R.drawable.ic_shield, Ui.SMUDGE);
        guard.addView(shield, Ui.at(dp(22), dp(22), 0));
        count = Ui.text(this, "", 13, Ui.SMUDGE);
        count.setPadding(dp(4), 0, 0, 0);
        guard.addView(count);
        guard.setOnClickListener(v -> showSite());
        pill.addView(guard, Ui.at(Ui.WRAP, Ui.MATCH, 0));
        place = Ui.oneLine(Ui.text(this, "", 15, Ui.PAPER));
        place.setGravity(Gravity.CENTER_VERTICAL);
        place.setPadding(dp(6), 0, dp(4), 0);
        place.setOnClickListener(v -> type(current.url));
        place.setOnLongClickListener(v -> {
            copy(current.url);
            return true;
        });
        pill.addView(place, Ui.at(0, Ui.MATCH, 1));
        reload = Ui.button(this, R.drawable.ic_reload, "Reload", v -> {
            if (current.progress < 100 && current.web != null) current.web.stopLoading();
            else current.reload();
        });
        reload.setImageTintList(android.content.res.ColorStateList.valueOf(Ui.SMUDGE));
        pill.addView(reload, Ui.at(dp(40), dp(40), 0));
        LinearLayout.LayoutParams p = Ui.at(0, dp(40), 1);
        p.leftMargin = p.rightMargin = dp(2);
        bar.addView(pill, p);

        FrameLayout tabButton = new FrameLayout(this);
        tabButton.setBackground(Ui.touch(this, 0, 24));
        tabCount = Ui.text(this, "1", 12, Ui.PAPER);
        tabCount.setGravity(Gravity.CENTER);
        GradientDrawable square = new GradientDrawable();
        square.setStroke(dp(1.6f), Ui.PAPER);
        square.setCornerRadius(dp(6));
        tabCount.setBackground(square);
        tabButton.addView(tabCount, new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER));
        tabButton.setOnClickListener(v -> showTabs());
        tabButton.setOnLongClickListener(v -> {
            select(newTab(null));
            return true;
        });
        bar.addView(tabButton, Ui.at(dp(44), dp(48), 0));
        bar.addView(Ui.button(this, R.drawable.ic_menu, "Menu", v -> showMenu()), Ui.at(dp(44), dp(48), 0));
        main.addView(bar, Ui.at(Ui.MATCH, dp(54), 0));
    }

    private View problem(Tab.Problem what) {
        LinearLayout column = Ui.column(this);
        column.setGravity(Gravity.CENTER);
        column.setBackgroundColor(Ui.INK);
        column.setPadding(dp(28), dp(24), dp(28), dp(24));
        column.setClickable(true);
        TextView title = Ui.text(this, what.title, 21, Ui.PAPER), text = Ui.text(this, what.text, 15, Ui.SMUDGE);
        title.setGravity(Gravity.CENTER);
        title.setAccessibilityHeading(true);
        text.setGravity(Gravity.CENTER);
        text.setLineSpacing(0, 1.15f);
        text.setPadding(0, dp(12), 0, dp(24));
        column.addView(title);
        column.addView(text);
        TextView button = Sheet.choice(this, what.action, Ui.PENCIL, Ui.PAPER);
        button.setOnClickListener(v -> what.run.run());
        column.addView(button, Ui.at(Ui.WRAP, dp(48), 0));
        return column;
    }

    // ---- Typing an address

    private void buildTyping() {
        typing = Ui.column(this);
        typing.setBackgroundColor(Ui.INK);
        typing.setClickable(true);
        typing.setVisibility(View.GONE);
        LinearLayout row = Ui.row(this);
        row.addView(Ui.button(this, R.drawable.ic_back, "Back", v -> stopTyping()), Ui.at(dp(48), dp(48), 0));
        address = field("Search or enter an address", InputType.TYPE_TEXT_VARIATION_URI, EditorInfo.IME_ACTION_GO);
        address.setOnEditorActionListener((v, action, event) -> {
            if (event != null && event.getAction() != KeyEvent.ACTION_DOWN) return true;
            String typed = address.getText().toString();
            if (typed.trim().isEmpty()) return true;
            stopTyping();
            go(typed);
            return true;
        });
        address.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int n, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int n) {}
            @Override public void afterTextChanged(Editable s) { if (typing.getVisibility() == View.VISIBLE) suggest(s.toString()); }
        });
        row.addView(address, Ui.at(0, dp(48), 1));
        row.addView(Ui.button(this, R.drawable.ic_close, "Clear", v -> address.setText("")), Ui.at(dp(48), dp(48), 0));
        row.setPadding(dp(4), dp(4), dp(4), dp(4));
        row.setBackgroundColor(Ui.GRAPHITE);
        typing.addView(row);
        ScrollView scroll = new ScrollView(this);
        scroll.setKeepScreenOn(false);
        suggestions = Ui.column(this);
        suggestions.setPadding(0, dp(8), 0, dp(8));
        scroll.addView(suggestions);
        typing.addView(scroll, Ui.at(Ui.MATCH, 0, 1));
        root.addView(typing, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
    }

    private EditText field(String hint, int kind, int action) {
        EditText v = new EditText(this);
        v.setHint(hint);
        v.setHintTextColor(Ui.FAINT);
        v.setTextColor(Ui.PAPER);
        v.setTextSize(16);
        v.setSingleLine(true);
        v.setBackground(null);
        v.setPadding(dp(8), 0, dp(8), 0);
        v.setInputType(InputType.TYPE_CLASS_TEXT | kind);
        v.setImeOptions(action | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN | (secret ? EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING : 0));
        v.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        return v;
    }

    private void type(String text) {
        address.setText(text);
        typing.setVisibility(View.VISIBLE);
        suggest(text);
        address.requestFocus();
        address.selectAll();
        keyboard(address, true);
    }

    private void stopTyping() {
        keyboard(address, false);
        typing.setVisibility(View.GONE);
    }

    private void keyboard(View v, boolean show) {
        InputMethodManager m = getSystemService(InputMethodManager.class);
        if (show) v.post(() -> m.showSoftInput(v, 0));
        else m.hideSoftInputFromWindow(v.getWindowToken(), 0);
    }

    private void suggest(String typed) {
        suggestions.removeAllViews();
        if (typed.trim().isEmpty() || typed.equals(current.url)) {
            if (!typed.isEmpty()) {
                option(Ui.icon(this, R.drawable.ic_copy, Ui.SMUDGE), "Copy this address", null, () -> copy(typed));
                option(Ui.icon(this, R.drawable.ic_share, Ui.SMUDGE), "Share this page", null, () -> share(typed));
            }
            return;
        }
        Address a = Address.parse(typed, Blocker.suffixes());
        if (a.kind == Address.Kind.URL) option(Ui.icon(this, R.drawable.ic_forward, Ui.SMUDGE), "Go to " + a.text, null, () -> go(typed));
        Store.Engine engine = store.engine();
        option(engineLogo(engine), typed.trim(), "Search with " + engine.name, () -> go("? " + typed));
        // What was read before is not shown in a private window.
        for (Store.Page page : store.suggestions(typed)) if (!secret || store.isBookmarked(page.url)) option(picture(icon(page.url), page.url), page.title, page.url, () -> go(page.url));
    }

    private void option(View picture, String title, String under, Runnable action) {
        LinearLayout row = Ui.item(this, picture, title, under);
        row.setBackground(Ui.touch(this, 0, 0));
        row.setOnClickListener(v -> {
            stopTyping();
            action.run();
        });
        suggestions.addView(row);
    }

    // ---- Find in page

    private void buildFind() {
        findBar = Ui.row(this);
        findBar.setBackgroundColor(Ui.GRAPHITE);
        findBar.setPadding(dp(12), 0, dp(4), 0);
        find = field("Find in page", 0, EditorInfo.IME_ACTION_SEARCH);
        find.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int start, int n, int after) {}
            @Override public void onTextChanged(CharSequence s, int start, int before, int n) {}
            @Override public void afterTextChanged(Editable s) {
                findCount.setText("");
                if (current != null && current.web != null) current.web.findAllAsync(s.toString());
            }
        });
        find.setOnEditorActionListener((v, action, event) -> {
            findNext(true);
            return true;
        });
        findBar.addView(find, Ui.at(0, dp(48), 1));
        findCount = Ui.text(this, "", 13, Ui.SMUDGE);
        findBar.addView(findCount);
        findBar.addView(Ui.button(this, R.drawable.ic_up, "Previous", v -> findNext(false)), Ui.at(dp(44), dp(48), 0));
        findBar.addView(Ui.button(this, R.drawable.ic_down, "Next", v -> findNext(true)), Ui.at(dp(44), dp(48), 0));
        findBar.addView(Ui.button(this, R.drawable.ic_close, "Close", v -> stopFinding()), Ui.at(dp(44), dp(48), 0));
        findBar.setVisibility(View.GONE);
        main.addView(findBar);
    }

    private void findNext(boolean forward) { if (current.web != null) current.web.findNext(forward); }

    void found(Tab tab, int active, int n) {
        if (tab == current && find.length() > 0) findCount.setText(n == 0 ? "Nothing found" : (active + 1) + " of " + n);
    }

    private void startFinding() {
        findBar.setVisibility(View.VISIBLE);
        bar.setVisibility(View.GONE);
        find.requestFocus();
        keyboard(find, true);
    }

    private void stopFinding() {
        if (findBar.getVisibility() != View.VISIBLE) return;
        keyboard(find, false);
        find.setText("");
        if (current != null && current.web != null) current.web.clearMatches();
        findBar.setVisibility(View.GONE);
        bar.setVisibility(View.VISIBLE);
    }

    // ---- Sheets

    private void showMenu() {
        Sheet sheet = new Sheet(this, null);
        Tab tab = current;
        boolean page = !tab.isHome() && tab.url.startsWith("http"), saved = page && store.isBookmarked(tab.url);
        if (page) {
            LinearLayout row = Ui.row(this);
            row.setPadding(dp(8), 0, dp(8), dp(4));
            String[] names = {"Back", "Forward", saved ? "Remove bookmark" : "Add bookmark", "Share", "Reload"};
            int[] icons = {R.drawable.ic_back, R.drawable.ic_forward, saved ? R.drawable.ic_star_on : R.drawable.ic_star, R.drawable.ic_share, R.drawable.ic_reload};
            Runnable[] actions = {this::goBack, () -> { if (tab.web != null) tab.web.goForward(); }, () -> bookmark(tab), () -> share(tab.url), tab::reload};
            for (int i = 0; i < icons.length; i++) {
                Runnable action = actions[i];
                ImageView b = Ui.button(this, icons[i], names[i], v -> {
                    sheet.dismiss();
                    action.run();
                });
                if (i == 1) Ui.enable(b, tab.web != null && tab.web.canGoForward());
                row.addView(b, Ui.at(0, dp(52), 1));
            }
            sheet.body.addView(row);
        }
        sheet.item(R.drawable.ic_plus, "New tab", null, () -> select(newTab(null)));
        if (secret) sheet.item(R.drawable.ic_close, "Close the private window", null, this::closePrivate);
        else sheet.item(R.drawable.ic_moon, "New private tab", null, () -> startActivity(new Intent(this, PrivateActivity.class)));
        if (page) {
            sheet.item(R.drawable.ic_search, "Find in page", null, this::startFinding);
            sheet.item(R.drawable.ic_desktop, tab.desktop ? "Mobile version of this site" : "Desktop version of this site", null, () -> tab.setDesktop(!tab.desktop));
        }
        sheet.item(R.drawable.ic_bookmarks, "Bookmarks", null, () -> showPages(true));
        if (!secret) sheet.item(R.drawable.ic_history, "History", null, () -> showPages(false));
        sheet.item(R.drawable.ic_download, "Downloads", null, () -> {
            try {
                startActivity(new Intent(DownloadManager.ACTION_VIEW_DOWNLOADS));
            } catch (ActivityNotFoundException e) {
                say("Look in the Downloads folder");
            }
        });
        if (!secret) sheet.item(R.drawable.ic_settings, "Settings", null, this::showSettings);
        sheet.show();
    }

    private void closePrivate() {
        for (Tab tab : new ArrayList<>(tabs)) if (tab != current) close(tab);
        close(current);
    }

    private void showTabs() {
        Sheet sheet = new Sheet(this, tabs.size() == 1 ? "1 tab" : tabs.size() + " tabs");
        for (Tab tab : new ArrayList<>(tabs)) {
            String name = tab.isHome() ? "New tab" : tab.title.isEmpty() ? Ui.plainHost(tab.url) : tab.title;
            View picture = tab.isHome() ? Ui.icon(this, R.drawable.ic_plus, Ui.SMUDGE) : picture(tab.icon, tab.url);
            LinearLayout row = Ui.item(this, picture, name, tab.isHome() ? null : Ui.plainHost(tab.url));
            row.setBackground(Ui.touch(this, tab == current ? Ui.PENCIL : 0, 0));
            row.setSelected(tab == current);
            row.setOnClickListener(v -> {
                sheet.dismiss();
                select(tab);
            });
            row.addView(Ui.button(this, R.drawable.ic_close, "Close " + name, v -> {
                boolean last = tabs.size() == 1;
                sheet.body.removeView(row);
                close(tab);
                ((TextView) sheet.body.getChildAt(0)).setText(tabs.size() == 1 ? "1 tab" : tabs.size() + " tabs");
                if (last) sheet.dismiss();
            }), Ui.at(dp(48), dp(48), 0));
            sheet.body.addView(row);
        }
        sheet.item(R.drawable.ic_plus, "New tab", null, () -> select(newTab(null)));
        if (!secret) sheet.item(R.drawable.ic_moon, "New private tab", null, () -> startActivity(new Intent(this, PrivateActivity.class)));
        if (tabs.size() > 1) sheet.item(R.drawable.ic_close, "Close all tabs", null, () -> {
            if (secret) closePrivate();
            else closeAll();
        });
        sheet.show();
    }

    private void closeAll() {
        for (Tab tab : tabs) tab.destroy();
        tabs.clear();
        current = null;
        select(newTab(null));
    }

    private String siteOf(Tab tab) {
        String host = Address.hostOf(tab.url);
        return host.isEmpty() ? "" : Blocker.site(host);
    }

    private void showSite() {
        String site = siteOf(current);
        boolean plain = current.url.startsWith("http://"), off = Blocker.unblocked.contains(site);
        Sheet sheet = new Sheet(this, Ui.plainHost(current.url));
        sheet.words(plain ? "The connection is not encrypted. Others on the network can read and change what you see and type here." : "The connection is encrypted.");
        int n = current.blocked.get();
        if (!Blocker.on) sheet.words("Blocking is off in Settings.");
        else {
            sheet.words(off ? "Ads and trackers are allowed on this site." : n == 0 ? "No ads or trackers were found on this page." : n + (n == 1 ? " ad or tracker was" : " ads and trackers were") + " blocked on this page.");
            sheet.item(off ? R.drawable.ic_shield : R.drawable.ic_shield_off, off ? "Block ads and trackers here again" : "Stop blocking on this site",
                    off ? null : "If something on the page does not work", () -> {
                        store.setBlocking(site, off);
                        Blocker.unblocked = store.unblockedSites();
                        current.reload();
                        changed(current);
                    });
        }
        sheet.show();
    }

    private void chooseEngine() {
        Sheet sheet = new Sheet(this, "Search with");
        String now = store.engine().id;
        for (Store.Engine engine : Store.ENGINES)
            choice(sheet, engineLogo(engine), engine.name, engine.id.equals(now), () -> useEngine(engine.id));
        choice(sheet, Ui.icon(this, R.drawable.ic_search, Ui.PAPER), now.equals("custom") ? "Another: " + store.engine().name : "Another", now.equals("custom"), this::customEngine);
        sheet.show();
    }

    private void choice(Sheet sheet, View picture, String name, boolean chosen, Runnable action) {
        sheet.item(picture, name, null, action);
        if (!chosen) return;
        LinearLayout row = (LinearLayout) sheet.body.getChildAt(sheet.body.getChildCount() - 1);
        row.addView(Ui.icon(this, R.drawable.ic_check, Ui.PAPER), Ui.at(dp(48), dp(48), 0));
        row.setContentDescription(name + ", in use");
    }

    private void useEngine(String id) {
        store.settings.edit().putString("engine", id).apply();
        changed(current);
        if (panel.getVisibility() == View.VISIBLE) showSettings();
    }

    private void customEngine() {
        Sheet sheet = new Sheet(this, "Another search engine");
        sheet.words("Its address, with %s where the words go. For example https://example.com/search?q=%s");
        EditText url = field("https://", InputType.TYPE_TEXT_VARIATION_URI, EditorInfo.IME_ACTION_DONE);
        url.setText(store.settings.getString("customEngine", ""));
        url.setBackground(Ui.round(this, Ui.INK, 12));
        url.setPadding(dp(14), 0, dp(14), 0);
        LinearLayout.LayoutParams p = Ui.at(Ui.MATCH, dp(50), 0);
        p.setMargins(dp(16), 0, dp(16), dp(12));
        sheet.body.addView(url, p);
        TextView use = Sheet.choice(this, "Use it", Ui.PAPER, Ui.INK);
        use.setOnClickListener(v -> {
            String typed = url.getText().toString().trim();
            if (!Store.isTemplate(typed)) {
                say("It needs to start with https:// and have %s in it");
                return;
            }
            store.settings.edit().putString("customEngine", typed).apply();
            sheet.dismiss();
            useEngine("custom");
        });
        LinearLayout.LayoutParams b = Ui.at(Ui.MATCH, dp(48), 0);
        b.setMargins(dp(16), 0, dp(16), dp(4));
        sheet.body.addView(use, b);
        sheet.show();
    }

    /** A long press on a link or a picture. */
    boolean pressed(Tab tab) {
        WebView.HitTestResult hit = tab.web.getHitTestResult();
        int type = hit.getType();
        String what = hit.getExtra();
        if (what == null) return false;
        if (type == WebView.HitTestResult.SRC_ANCHOR_TYPE) linkMenu(what, null);
        else if (type == WebView.HitTestResult.IMAGE_TYPE) linkMenu(null, what);
        else if (type == WebView.HitTestResult.SRC_IMAGE_ANCHOR_TYPE) {
            Message link = new Handler(Looper.getMainLooper(), m -> {
                linkMenu(m.getData().getString("url"), what);
                return true;
            }).obtainMessage();
            tab.web.requestFocusNodeHref(link);
        } else return false;
        return true;
    }

    private void linkMenu(String link, String image) {
        Sheet sheet = new Sheet(this, null);
        TextView where = Ui.text(this, link != null ? link : image, 13, Ui.SMUDGE);
        where.setMaxLines(3);
        where.setEllipsize(android.text.TextUtils.TruncateAt.END);
        where.setPadding(dp(16), dp(8), dp(16), dp(8));
        sheet.body.addView(where);
        if (URLUtil.isNetworkUrl(link)) {
            sheet.item(R.drawable.ic_plus, "Open in a new tab", null, () -> openInNewTab(link, false));
            if (!secret) sheet.item(R.drawable.ic_moon, "Open in a private tab", null, () -> startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(link), this, PrivateActivity.class)));
        }
        if (link != null) {
            sheet.item(R.drawable.ic_copy, "Copy the link", null, () -> copy(link));
            sheet.item(R.drawable.ic_share, "Share the link", null, () -> share(link));
        }
        if (URLUtil.isNetworkUrl(image)) {
            sheet.item(R.drawable.ic_download, "Save the picture", null, () -> fetch(image, current.web.getSettings().getUserAgentString(), URLUtil.guessFileName(image, null, null), null));
            sheet.item(R.drawable.ic_forward, "Open the picture in a new tab", null, () -> openInNewTab(image, true));
        }
        sheet.show();
    }

    private void pageMenu(Store.Page page, boolean bookmark, Runnable after) {
        Sheet sheet = new Sheet(this, page.title);
        sheet.item(R.drawable.ic_plus, "Open in a new tab", null, () -> {
            closePanels();
            openInNewTab(page.url, true);
        });
        sheet.item(R.drawable.ic_copy, "Copy the address", null, () -> copy(page.url));
        sheet.item(R.drawable.ic_close, bookmark ? "Remove this bookmark" : "Remove from history", null, () -> {
            if (bookmark) store.removeBookmark(page.url); else store.forget(page.url);
            after.run();
        });
        sheet.show();
    }

    private void bookmark(Tab tab) {
        if (store.isBookmarked(tab.url)) {
            store.removeBookmark(tab.url);
            say("Bookmark removed");
            return;
        }
        store.bookmark(tab.url, tab.title.isEmpty() ? Ui.plainHost(tab.url) : tab.title);
        keepIcon(tab);
        say("Bookmark added");
    }

    // ---- Full pages of Howl's own: bookmarks, history, settings

    private LinearLayout openPanel(String title, View extra) {
        stopTyping();
        panel.removeAllViews();
        LinearLayout column = Ui.column(this);
        LinearLayout top = Ui.row(this);
        top.setPadding(dp(4), dp(4), dp(4), dp(4));
        top.addView(Ui.button(this, R.drawable.ic_back, "Back", v -> panelBack.run()), Ui.at(dp(48), dp(48), 0));
        TextView heading = Ui.oneLine(Ui.text(this, title, 20, Ui.PAPER));
        heading.setAccessibilityHeading(true);
        heading.setPadding(dp(8), 0, 0, 0);
        top.addView(heading, Ui.at(0, Ui.WRAP, 1));
        if (extra != null) top.addView(extra, Ui.at(Ui.WRAP, dp(48), 0));
        column.addView(top);
        ScrollView scroll = new ScrollView(this);
        LinearLayout list = Ui.column(this);
        list.setPadding(0, 0, 0, dp(24));
        scroll.addView(list);
        column.addView(scroll, Ui.at(Ui.MATCH, 0, 1));
        panel.addView(column, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
        panel.setVisibility(View.VISIBLE);
        panelBack = this::closePanels;
        return list;
    }

    private void closePanels() {
        stopTyping();
        panel.setVisibility(View.GONE);
        panel.removeAllViews();
        if (current != null) changed(current);
    }

    private void showPages(boolean bookmarks) {
        List<Store.Page> pages = bookmarks ? store.bookmarks() : store.history();
        TextView clear = null;
        if (!bookmarks && !pages.isEmpty()) {
            clear = Sheet.choice(this, "Clear", 0, Ui.PAPER);
            clear.setOnClickListener(v -> askToClear());
        }
        LinearLayout list = openPanel(bookmarks ? "Bookmarks" : "History", clear);
        if (pages.isEmpty()) {
            TextView none = Ui.text(this, bookmarks ? "Nothing here yet. Open a page and tap the star in the menu." : "Nothing here yet.", 15, Ui.SMUDGE);
            none.setPadding(dp(16), dp(16), dp(16), 0);
            list.addView(none);
        }
        for (Store.Page page : pages) {
            LinearLayout row = Ui.item(this, picture(icon(page.url), page.url), page.title, bookmarks ? Ui.plainHost(page.url)
                    : Ui.plainHost(page.url) + ", " + DateUtils.getRelativeTimeSpanString(page.time, System.currentTimeMillis(), DateUtils.MINUTE_IN_MILLIS));
            row.setBackground(Ui.touch(this, 0, 0));
            row.setOnClickListener(v -> {
                closePanels();
                go(page.url);
            });
            row.setOnLongClickListener(v -> {
                pageMenu(page, bookmarks, () -> showPages(bookmarks));
                return true;
            });
            list.addView(row);
        }
    }

    private void showSettings() {
        LinearLayout list = openPanel("Settings", null);
        Store.Engine engine = store.engine();
        setting(list, engineLogo(engine), "Search engine", engine.name, this::chooseEngine);
        RoleManager roles = getSystemService(RoleManager.class);
        if (roles != null && roles.isRoleAvailable(RoleManager.ROLE_BROWSER)) {
            boolean ours = roles.isRoleHeld(RoleManager.ROLE_BROWSER);
            setting(list, Ui.icon(this, ours ? R.drawable.ic_check : R.drawable.ic_forward, Ui.PAPER), "Default browser", ours ? "Links from other apps open in Howl" : "Open links from other apps in Howl", () -> {
                if (!ours) startActivityForResult(roles.createRequestRoleIntent(RoleManager.ROLE_BROWSER), BROWSER);
            });
        }
        toggle(list, "Block ads and trackers", "With EasyList and EasyPrivacy", "block", () -> Blocker.on = store.on("block", true));
        int sites = Blocker.unblocked.size();
        if (sites > 0) setting(list, Ui.icon(this, R.drawable.ic_shield_off, Ui.PAPER), "Sites where blocking is off: " + sites, "Tap to block on all of them again", () -> {
            for (String site : store.unblockedSites()) store.setBlocking(site, true);
            Blocker.unblocked = store.unblockedSites();
            showSettings();
        });
        toggle(list, "Keep the block lists fresh", "Howl gets them from easylist.to every few days", "freshLists", null);
        toggle(list, "Always use a secure connection", "Howl asks before it opens a site that has none", "https", null);
        toggle(list, "Snow on the start page", null, "snow", null);
        setting(list, Ui.icon(this, R.drawable.ic_close, Ui.PAPER), "Clear browsing data", "History, cookies, site data and open tabs", this::askToClear);
        String engineVersion = "";
        PackageInfo web = WebView.getCurrentWebViewPackage();
        if (web != null) engineVersion = ", on Android WebView " + web.versionName;
        toggle(list, "Tell me about new versions", "Howl looks on GitHub once a day", "updates", null);
        setting(list, Ui.icon(this, R.drawable.ic_download, Ui.PAPER), "Check now", "You have Howl " + version(), () -> lookForUpdate(true));
        ImageView logo = new ImageView(this);
        logo.setImageResource(R.drawable.howl);
        setting(list, logo, "Howl " + version(), "Free and open source" + engineVersion, () -> openOwn(""));
        setting(list, Ui.icon(this, R.drawable.ic_copy, Ui.PAPER), "Licenses", "What Howl is made from", () -> openOwn("/blob/main/THIRD-PARTY.md"));
    }

    private void openOwn(String path) {
        closePanels();
        openInNewTab(Howl.REPOSITORY + path, true);
    }

    private void setting(LinearLayout list, View picture, String title, String under, Runnable action) {
        LinearLayout row = Ui.item(this, picture, title, under);
        row.setMinimumHeight(dp(60));
        row.setBackground(Ui.touch(this, 0, 0));
        row.setOnClickListener(v -> action.run());
        list.addView(row);
    }

    private void toggle(LinearLayout list, String title, String under, String name, Runnable after) {
        LinearLayout row = Ui.item(this, null, title, under);
        row.setMinimumHeight(dp(60));
        Switch box = new Switch(this);
        box.setChecked(store.on(name, true));
        box.setClickable(false);
        box.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        LinearLayout.LayoutParams p = Ui.at(Ui.WRAP, Ui.WRAP, 0);
        p.leftMargin = dp(12);
        p.rightMargin = dp(8);
        row.addView(box, p);
        row.setBackground(Ui.touch(this, 0, 0));
        Runnable tell = () -> row.setContentDescription(title + (box.isChecked() ? ", on" : ", off"));
        tell.run();
        row.setOnClickListener(v -> {
            box.toggle();
            store.set(name, box.isChecked());
            tell.run();
            if (after != null) after.run();
        });
        list.addView(row);
    }

    private void askToClear() {
        Sheet.ask(this, "Clear browsing data?", "This deletes your history, cookies, site data and the cache, signs you out of sites and closes your tabs. Bookmarks and downloads stay.", "Clear it", () -> {
            closeAll();
            store.forgetHistory();
            CookieManager cookies = CookieManager.getInstance();
            cookies.removeAllCookies(null);
            cookies.flush();
            WebStorage.getInstance().deleteAllData();
            GeolocationPermissions.getInstance().clearAll();
            WebView web = new WebView(this); // the cache belongs to all of them
            web.clearCache(true);
            web.destroy();
            save();
            closePanels();
            say("Browsing data cleared");
        }, null);
    }

    // ---- What pages ask the phone for

    void enterFullscreen(View view, WebChromeClient.CustomViewCallback done) {
        if (video != null) {
            done.onCustomViewHidden();
            return;
        }
        video = view;
        videoDone = done;
        view.setBackgroundColor(0xff000000);
        root.addView(view, new FrameLayout.LayoutParams(Ui.MATCH, Ui.MATCH));
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        bars(false);
    }

    void leaveFullscreen() {
        if (video == null) return;
        root.removeView(video);
        video = null;
        videoDone.onCustomViewHidden();
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        bars(true);
    }

    @SuppressWarnings("deprecation") // the way before Android 11
    private void bars(boolean show) {
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = root.getWindowInsetsController();
            if (c == null) return;
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            if (show) c.show(WindowInsets.Type.systemBars()); else c.hide(WindowInsets.Type.systemBars());
        } else {
            int layout = View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN;
            root.setSystemUiVisibility(show ? layout : layout | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        }
    }

    boolean chooseFiles(ValueCallback<Uri[]> done, WebChromeClient.FileChooserParams what) {
        if (filesDone != null) filesDone.onReceiveValue(null);
        filesDone = done;
        Intent intent = what.createIntent();
        if (what.getMode() == WebChromeClient.FileChooserParams.MODE_OPEN_MULTIPLE) intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        try {
            startActivityForResult(intent, FILES);
        } catch (ActivityNotFoundException e) {
            filesDone = null;
            say("No app here can choose a file");
            return false;
        }
        return true;
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == BROWSER && panel.getVisibility() == View.VISIBLE) showSettings();
        if (request != FILES || filesDone == null) return;
        Uri[] files = null;
        if (result == RESULT_OK && data != null) {
            ClipData several = data.getClipData();
            if (several != null) {
                files = new Uri[several.getItemCount()];
                for (int i = 0; i < files.length; i++) files[i] = several.getItemAt(i).getUri();
            } else if (data.getData() != null) files = new Uri[]{data.getData()};
            // Only what a file picker hands out, so that nothing can make Howl upload its own files.
            if (files != null) for (Uri file : files) if (file == null || !"content".equals(file.getScheme())) files = null;
        }
        filesDone.onReceiveValue(files);
        filesDone = null;
    }

    void askDevice(PermissionRequest request) {
        List<String> wants = Arrays.asList(request.getResources()), needs = new ArrayList<>();
        boolean camera = wants.contains(PermissionRequest.RESOURCE_VIDEO_CAPTURE), sound = wants.contains(PermissionRequest.RESOURCE_AUDIO_CAPTURE);
        if (!camera && !sound || device != null) {
            request.deny();
            return;
        }
        if (camera) needs.add(Manifest.permission.CAMERA);
        if (sound) needs.add(Manifest.permission.RECORD_AUDIO);
        String what = camera && sound ? "your camera and microphone" : camera ? "your camera" : "your microphone";
        device = request;
        Sheet.ask(this, "Allow " + what + "?", Address.hostOf(request.getOrigin().toString()) + " wants to use " + what + " until you leave the page.", "Allow", () -> {
            if (!hasAll(needs)) requestPermissions(needs.toArray(new String[0]), DEVICE);
            else grantDevice(true);
        }, () -> grantDevice(false));
    }

    private void grantDevice(boolean yes) {
        if (device == null) return;
        List<String> given = new ArrayList<>();
        for (String r : device.getResources()) if (r.equals(PermissionRequest.RESOURCE_VIDEO_CAPTURE) || r.equals(PermissionRequest.RESOURCE_AUDIO_CAPTURE)) given.add(r);
        if (yes) device.grant(given.toArray(new String[0])); else device.deny();
        device = null;
    }

    void askLocation(String origin, GeolocationPermissions.Callback answer) {
        if (locationNo != null) {
            answer.invoke(origin, false, false);
            return;
        }
        locationNo = () -> {
            answer.invoke(origin, false, false);
            locationYes = locationNo = null;
        };
        locationYes = () -> {
            answer.invoke(origin, true, false);
            locationYes = locationNo = null;
        };
        Sheet.ask(this, "Allow your location?", Address.hostOf(origin) + " wants to know where you are.", "Allow", () -> {
            if (hasAll(java.util.Collections.singletonList(Manifest.permission.ACCESS_COARSE_LOCATION))) locationYes.run();
            else requestPermissions(new String[]{Manifest.permission.ACCESS_COARSE_LOCATION, Manifest.permission.ACCESS_FINE_LOCATION}, LOCATION);
        }, () -> locationNo.run());
    }

    private boolean hasAll(List<String> permissions) {
        for (String p : permissions) if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    @Override public void onRequestPermissionsResult(int request, String[] names, int[] results) {
        super.onRequestPermissionsResult(request, names, results);
        if (request == DEVICE) {
            boolean all = results.length > 0;
            for (int r : results) all &= r == PackageManager.PERMISSION_GRANTED;
            grantDevice(all);
        } else if (request == LOCATION && locationNo != null) {
            if (hasAll(java.util.Collections.singletonList(Manifest.permission.ACCESS_COARSE_LOCATION))) locationYes.run(); else locationNo.run();
        }
    }

    // ---- New versions

    private String version() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (PackageManager.NameNotFoundException e) {
            throw new AssertionError(e); // this app is always installed
        }
    }

    /** Looks on GitHub, once a day or when {@code asked}, and offers a newer version once. */
    private void lookForUpdate(boolean asked) {
        long now = System.currentTimeMillis(), last = store.settings.getLong("updateChecked", 0);
        if (!asked && (!store.on("updates", true) || now > last && now - last < DateUtils.DAY_IN_MILLIS)) return;
        String mine = version();
        new Thread(() -> {
            String best = mine, from = null;
            try {
                JSONArray releases = new JSONArray(new String(Blocker.get("https://api.github.com/repos/howl-ui/howl-browser/releases?per_page=20"), StandardCharsets.UTF_8));
                for (int i = 0; i < releases.length(); i++) {
                    JSONArray files = releases.getJSONObject(i).getJSONArray("assets");
                    for (int k = 0; k < files.length(); k++) {
                        String version = Version.of(files.getJSONObject(k).getString("name")), url = files.getJSONObject(k).getString("browser_download_url");
                        if (version == null || !Version.newer(version, best) || !url.startsWith(Howl.REPOSITORY + "/releases/download/")) continue;
                        best = version;
                        from = url;
                    }
                }
            } catch (IOException | JSONException | RuntimeException e) {
                if (asked) runOnUiThread(() -> say("Howl could not reach GitHub"));
                return;
            }
            store.settings.edit().putLong("updateChecked", now).apply();
            String found = best, url = from;
            runOnUiThread(() -> {
                if (url == null && asked) say("This is the newest version");
                if (url == null || isDestroyed() || !asked && found.equals(store.settings.getString("updateAnswered", ""))) return;
                Runnable answered = () -> store.settings.edit().putString("updateAnswered", found).apply();
                Sheet.ask(this, "Howl " + found + " is here", "Do you want to update? Howl downloads it, and then you open the finished download to install it. Your tabs and bookmarks stay.", "Update", () -> {
                    answered.run();
                    fetch(url, "Howl", "HowlBrowser-Android-" + found + ".apk", "application/vnd.android.package-archive");
                }, answered);
            });
        }, "update check").start();
    }

    // ---- Downloads, sharing, copying

    void download(String url, String agent, String disposition, String type, long length) {
        if (!URLUtil.isNetworkUrl(url)) {
            say("Howl can't save this kind of download yet");
            return;
        }
        String name = URLUtil.guessFileName(url, disposition, type);
        Sheet.ask(this, "Download this file?", name + (length > 0 ? ", " + Formatter.formatFileSize(this, length) : "") + "\nfrom " + Address.hostOf(url), "Download",
                () -> fetch(url, agent, name, type), null);
    }

    private void fetch(String url, String agent, String name, String type) {
        try {
            DownloadManager.Request request = new DownloadManager.Request(Uri.parse(url));
            request.setTitle(name);
            if (type != null) request.setMimeType(type);
            request.addRequestHeader("User-Agent", agent);
            String cookies = CookieManager.getInstance().getCookie(url);
            if (cookies != null) request.addRequestHeader("Cookie", cookies);
            request.setNotificationVisibility(DownloadManager.Request.VISIBILITY_VISIBLE_NOTIFY_COMPLETED);
            request.setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, name);
            getSystemService(DownloadManager.class).enqueue(request);
            say("Downloading " + name);
        } catch (IllegalStateException | IllegalArgumentException | SecurityException e) {
            say("The download could not start");
        }
    }

    private void share(String url) {
        startActivity(Intent.createChooser(new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, url), null));
    }

    private void copy(String text) {
        getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("Address", text));
        if (Build.VERSION.SDK_INT < 33) say("Copied"); // newer ones say so themselves
    }

    void say(String text) { Toast.makeText(this, text, Toast.LENGTH_SHORT).show(); }
}
