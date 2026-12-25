package io.github.howlui.browser;

import android.annotation.SuppressLint;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Bitmap;
import android.net.Uri;
import android.net.http.SslError;
import android.os.Bundle;
import android.os.Message;
import android.view.View;
import android.webkit.GeolocationPermissions;
import android.webkit.PermissionRequest;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.SslErrorHandler;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONArray;

/** One tab: a page, or the start page while {@link #url} is empty. A tab may sleep, without a WebView. */
final class Tab {
    /** What to show in place of a page that could not be opened. */
    static final class Problem {
        final String title, text, action;
        final Runnable run;
        Problem(String title, String text, String action, Runnable run) {
            this.title = title;
            this.text = text;
            this.action = action;
            this.run = run;
        }
    }

    /** Hosts that may be opened without encryption until Howl is closed. */
    private static final Set<String> plainHosts = new HashSet<>();
    private static boolean watchingWorkers;

    final BrowserActivity owner;
    final Tab parent; // the tab whose page opened this one
    WebView web;
    String url = "", title = "";
    Bitmap icon;
    Problem problem;
    int progress = 100;
    long used;
    boolean desktop;
    final AtomicInteger blocked = new AtomicInteger();
    private Bundle asleep;
    private volatile String pageHost = "", target = ""; // read by the engine's threads
    private volatile String popupFrom; // until the first page of a window that another page opened
    private String upgraded; // the https address that Howl tried in place of an http one

    Tab(BrowserActivity owner, Tab parent) {
        this.owner = owner;
        this.parent = parent;
    }

    boolean isHome() { return url.isEmpty(); }

    void load(String address) { load(address, false); }

    /** {@code guessed}: Howl put the https in front of it, so plain http is worth offering if that fails. */
    void load(String address, boolean guessed) {
        problem = null;
        asleep = null;
        String better = encrypted(address);
        upgraded = better.equals(address) && !guessed ? null : better;
        url = target = better;
        title = "";
        icon = null;
        wake().loadUrl(better);
        owner.changed(this);
    }

    /** The WebView of this tab, made when it is needed. */
    WebView wake() {
        if (web != null) return web;
        create();
        if (asleep != null) {
            Bundle state = asleep;
            asleep = null;
            if (web.restoreState(state) == null) web.loadUrl(url);
        }
        return web;
    }

    /** Shows the page again after the app was closed or the tab slept. */
    void show() {
        used = System.nanoTime();
        if (isHome() || web != null || problem != null) return;
        boolean remembered = asleep != null;
        wake();
        if (!remembered) load(url);
    }

    void sleep() {
        if (web == null) return;
        Bundle state = new Bundle();
        if (!isHome() && web.saveState(state) != null) asleep = state;
        destroy();
    }

    void destroy() {
        if (web == null) return;
        owner.detach(web);
        web.destroy();
        web = null;
        progress = 100;
    }

    /** Returns to the start page. */
    void goHome() {
        destroy();
        asleep = null;
        problem = null;
        url = title = "";
        icon = null;
        blocked.set(0);
        owner.changed(this);
    }

    void reload() {
        if (isHome()) return;
        if (problem != null || web == null) load(url);
        else web.reload();
    }

    /** False when there is nothing to go back to: the start page, or the first page of a tab that a page opened. */
    boolean goBack() {
        if (isHome()) return false;
        if (problem != null && web != null) {
            String there = web.getUrl();
            boolean behind = there != null && !there.equals("about:blank") && !there.equals(url);
            problem = null;
            if (behind) { // the page before it was never left
                sync();
                return true;
            }
        }
        if (web != null && web.canGoBack()) {
            web.goBack();
            return true;
        }
        if (parent != null) return false;
        goHome();
        return true;
    }

    void setDesktop(boolean on) {
        desktop = on;
        if (web == null) return;
        agent(web.getSettings());
        reload();
    }

    @SuppressLint("SetJavaScriptEnabled")
    private void create() {
        if (!watchingWorkers) Blocker.watchWorkers();
        watchingWorkers = true;
        web = new WebView(owner);
        web.setBackgroundColor(Ui.INK); // until there is a page: no white flash
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(false);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        s.setSupportMultipleWindows(true);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        agent(s);
        android.webkit.CookieManager.getInstance().setAcceptThirdPartyCookies(web, false);
        web.setWebViewClient(new Client());
        web.setWebChromeClient(new Chrome());
        web.setDownloadListener((from, agent, disposition, type, length) -> {
            if (isEmpty() && parent != null) owner.later(() -> owner.close(this));
            else sync();
            owner.download(from, agent, disposition, type, length);
        });
        web.setFindListener((active, count, done) -> owner.found(this, active, count));
        web.setOnLongClickListener(v -> owner.pressed(this));
    }

    /**
     * The name of an ordinary Chrome on Android, as Chrome itself has it now. The one of a WebView tells
     * every site the model of the phone, and some refuse to work with it.
     */
    private void agent(WebSettings s) {
        String standard = WebSettings.getDefaultUserAgent(owner), version = "140";
        int at = standard.indexOf("Chrome/");
        if (at >= 0) version = standard.substring(at + 7, Address.firstOf(standard, ". ", at + 7));
        s.setUserAgentString("Mozilla/5.0 (" + (desktop ? "X11; Linux x86_64" : "Linux; Android 10; K") + ") AppleWebKit/537.36 (KHTML, like Gecko) Chrome/"
                + version + ".0.0.0 " + (desktop ? "" : "Mobile ") + "Safari/537.36");
    }

    private boolean isEmpty() { return web != null && (web.getUrl() == null || web.getUrl().equals("about:blank")); }

    /** Takes the address from the engine, so that the bar never names a page that is not the one shown. */
    private void sync() {
        if (web == null || problem != null) return;
        String now = web.getUrl();
        if (now == null || now.isEmpty()) {
            if (parent == null) owner.later(this::goHome); // not while the engine is still calling
            return;
        }
        url = now;
        owner.changed(this);
    }

    // ---- Encryption

    /** The https address for an http one, unless that is off, allowed for this host, or a machine at home. */
    private String encrypted(String address) {
        if (!address.startsWith("http://") || !owner.store.on("https", true)) return address;
        String host = Address.hostOf(address);
        if (plainHosts.contains(host) || host.indexOf('.') < 0 || host.endsWith(".localhost") || host.endsWith(".local") || Suffixes.isIpAddress(host)) return address;
        return "https://" + address.substring(7).replaceFirst("^([^/?#]*):80(?=[/?#]|$)", "$1");
    }

    private void onlyPlain(String better) {
        String plain = "http://" + better.substring(8), host = Address.hostOf(better);
        fail(better, new Problem(host + " has no secure version", "Howl tried an encrypted connection and it did not work. "
                + "Without one, others on the network can read and change what you see and type there.", "Open it anyway", () -> {
            plainHosts.add(host);
            load(plain);
        }));
    }

    private void fail(String address, Problem what) {
        problem = what;
        url = address;
        progress = 100;
        owner.changed(this);
    }

    private final class Client extends WebViewClient {
        @Override public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
            String to = request.getUrl().toString(), scheme = String.valueOf(request.getUrl().getScheme()).toLowerCase(java.util.Locale.ROOT);
            switch (scheme) {
                case "http": case "https": break;
                case "about": case "blob": case "data": case "javascript": return false;
                default:
                    if (request.isForMainFrame() && (request.hasGesture() || request.isRedirect())) openApp(to);
                    return true;
            }
            if (!request.isForMainFrame()) return false;
            String better = encrypted(to);
            if (better.equals(to)) {
                target = to;
                return false;
            }
            if (better.equals(upgraded) && request.isRedirect()) { // the site sends its visitors back to http
                view.stopLoading();
                onlyPlain(better);
                return true;
            }
            upgraded = target = better;
            view.loadUrl(better);
            return true;
        }

        @Override public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
            if (request.isForMainFrame()) {
                target = request.getUrl().toString();
                pageHost = Address.hostOf(target);
                blocked.set(0);
                String from = popupFrom;
                popupFrom = null;
                if (from == null || !Blocker.check(request, from, from)) return null;
                view.post(() -> owner.close(Tab.this)); // an advertisement in a window of its own
                return Blocker.nothing();
            }
            if (!Blocker.check(request, pageHost, null)) return null;
            blocked.incrementAndGet();
            view.post(() -> owner.counted(Tab.this));
            return Blocker.nothing();
        }

        @Override public void onPageStarted(WebView view, String to, Bitmap favicon) {
            if (problem == null) owner.changed(Tab.this);
        }

        @Override public void doUpdateVisitedHistory(WebView view, String to, boolean isReload) {
            if (problem != null || to.equals("about:blank") && parent == null) return;
            pageHost = Address.hostOf(to);
            url = to;
            if (!isReload) owner.visited(Tab.this);
            owner.changed(Tab.this);
        }

        @Override public void onPageCommitVisible(WebView view, String to) {
            if (problem != null) return;
            upgraded = null;
            view.setBackgroundColor(0xffffffff); // what pages without a colour of their own count on
            List<String> hidden = Blocker.hidden(Address.hostOf(to));
            if (hidden.isEmpty()) return;
            // A sheet made this way works on sites that allow no inline styles. One rule for each, because a
            // selector that this engine does not know would take the others down with it.
            view.evaluateJavascript("(()=>{const s=new CSSStyleSheet();for(const q of " + new JSONArray(hidden)
                    + ")try{s.insertRule(q+'{display:none!important}')}catch(e){}document.adoptedStyleSheets=[...document.adoptedStyleSheets,s]})()", null);
        }

        @Override public void onPageFinished(WebView view, String to) {
            sync();
        }

        @Override public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
            if (!request.isForMainFrame()) return;
            String to = request.getUrl().toString();
            if (upgraded != null && Address.hostOf(upgraded).equals(Address.hostOf(to)) && error.getErrorCode() != ERROR_HOST_LOOKUP) {
                onlyPlain(upgraded);
                return;
            }
            String host = Address.hostOf(to), text;
            switch (error.getErrorCode()) {
                case ERROR_HOST_LOOKUP: text = "Howl can't find " + host + ". Check the address, and that the phone is online."; break;
                case ERROR_CONNECT: text = host + " did not answer. It may be down, or the phone is offline."; break;
                case ERROR_TIMEOUT: text = host + " took too long to answer."; break;
                case ERROR_REDIRECT_LOOP: text = host + " keeps sending Howl in circles. Clearing the browsing data often helps."; break;
                default: text = host + " could not be opened (" + error.getDescription() + ").";
            }
            fail(to, new Problem("This page didn't open", text, "Try again", () -> load(to)));
        }

        @Override public void onReceivedSslError(WebView view, SslErrorHandler handler, SslError error) {
            handler.cancel(); // there is no way past it: that is what the check is for
            String host = Address.hostOf(error.getUrl());
            if (!host.equals(Address.hostOf(target)) || problem != null) return;
            if (upgraded != null && Address.hostOf(upgraded).equals(host)) {
                onlyPlain(upgraded);
                return;
            }
            String to = target;
            String why = error.hasError(SslError.SSL_EXPIRED) ? "Its certificate has expired." : error.hasError(SslError.SSL_IDMISMATCH) ? "Its certificate belongs to another site."
                    : error.hasError(SslError.SSL_NOTYETVALID) ? "Its certificate is not valid yet. Check the date on the phone." : "Nobody trusted vouches for its certificate.";
            fail(to, new Problem("Howl can't be sure this is " + host, why + " Someone may be pretending to be this site, so Howl did not open it.", "Try again", () -> load(to)));
        }

        @Override public boolean onRenderProcessGone(WebView view, RenderProcessGoneDetail detail) {
            boolean crashed = detail.didCrash();
            String to = url;
            owner.gone(view); // one process may serve several tabs
            if (crashed && !to.isEmpty()) fail(to, new Problem("This page crashed", "It may work the second time.", "Try again", () -> load(to)));
            else owner.changed(Tab.this);
            return true;
        }
    }

    private void openApp(String to) {
        Intent intent;
        try {
            intent = Intent.parseUri(to, Intent.URI_INTENT_SCHEME);
        } catch (java.net.URISyntaxException e) {
            return;
        }
        String instead = intent.getStringExtra("browser_fallback_url"), scheme = String.valueOf(intent.getScheme());
        if (scheme.equals("file") || scheme.equals("content") || owner.getPackageName().equals(intent.getPackage())) return;
        // A page may only knock at doors that apps have opened for browsers.
        Intent safe = new Intent(Intent.ACTION_DIAL.equals(intent.getAction()) || "tel".equals(intent.getScheme()) ? Intent.ACTION_DIAL
                : "mailto".equals(intent.getScheme()) ? Intent.ACTION_SENDTO : Intent.ACTION_VIEW, intent.getData());
        if (Intent.ACTION_VIEW.equals(safe.getAction())) safe.addCategory(Intent.CATEGORY_BROWSABLE);
        if (intent.getPackage() != null) safe.setPackage(intent.getPackage());
        safe.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        String from = Ui.plainHost(url);
        Sheet.ask(owner, "Open another app?", (from.isEmpty() ? "This page" : from) + " wants to open a link in another app.", "Open it", () -> {
            try {
                owner.startActivity(safe);
            } catch (ActivityNotFoundException | SecurityException e) {
                if (instead != null && instead.startsWith("https://")) load(instead);
                else owner.say("No app here can open this link");
            }
        }, isEmpty() && parent != null ? () -> owner.close(this) : null);
    }

    private final class Chrome extends WebChromeClient {
        @Override public void onProgressChanged(WebView view, int now) {
            progress = now;
            owner.progressed(Tab.this);
        }

        @Override public void onReceivedTitle(WebView view, String now) {
            if (problem != null || now == null) return;
            title = now;
            owner.titled(Tab.this);
        }

        @Override public void onReceivedIcon(WebView view, Bitmap now) {
            icon = now;
            owner.pictured(Tab.this);
        }

        @Override public boolean onCreateWindow(WebView view, boolean dialog, boolean gesture, Message result) {
            if (!gesture) return false;
            Tab tab = new Tab(owner, Tab.this);
            tab.popupFrom = Address.hostOf(url);
            tab.url = "about:blank";
            tab.create();
            ((WebView.WebViewTransport) result.obj).setWebView(tab.web);
            result.sendToTarget();
            owner.add(tab);
            return true;
        }

        @Override public void onCloseWindow(WebView view) { if (parent != null) owner.later(() -> owner.close(Tab.this)); }
        @Override public void onShowCustomView(View view, CustomViewCallback done) { owner.enterFullscreen(view, done); }
        @Override public void onHideCustomView() { owner.leaveFullscreen(); }
        @Override public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> done, FileChooserParams what) { return owner.chooseFiles(done, what); }
        @Override public void onPermissionRequest(PermissionRequest request) { owner.askDevice(request); }
        @Override public void onGeolocationPermissionsShowPrompt(String origin, GeolocationPermissions.Callback answer) { owner.askLocation(origin, answer); }
        @Override public Bitmap getDefaultVideoPoster() { return Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888); }
    }
}
