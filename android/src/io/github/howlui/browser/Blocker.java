package io.github.howlui.browser;

import android.content.Context;
import android.util.Log;
import android.webkit.ServiceWorkerClient;
import android.webkit.ServiceWorkerController;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import javax.net.ssl.HttpsURLConnection;

/** Decides which requests of a page to stop. The lists come with the app and are refreshed from easylist.to. */
final class Blocker {
    private static final String[] LISTS = {"easylist.txt", "easyprivacy.txt"};
    private static final long REFRESH = TimeUnit.DAYS.toMillis(4);
    private static final CountDownLatch suffixesReady = new CountDownLatch(1), ready = new CountDownLatch(1);
    private static volatile Suffixes suffixes;
    private static volatile Filter filter;
    static volatile boolean on = true;
    static volatile Set<String> unblocked = Collections.emptySet();

    private Blocker() {}

    static void start(Context context) {
        Store store = new Store(context);
        on = store.on("block", true);
        unblocked = store.unblockedSites();
        Thread thread = new Thread(() -> {
            try {
                suffixes = new Suffixes(new String(asset(context, "public_suffix_list.dat"), StandardCharsets.UTF_8));
                suffixesReady.countDown(); // the address bar needs no more than these
                filter = load(context);
            } catch (IOException | RuntimeException e) {
                Log.e("Howl", "The block lists did not load", e);
            } finally {
                suffixesReady.countDown();
                ready.countDown();
            }
            if (!Howl.isPrivate()) refresh(context, store);
        }, "block lists");
        thread.start();
    }

    /** Pages can also fetch through a worker that belongs to no tab. Call it once, on the main thread. */
    static void watchWorkers() {
        ServiceWorkerController.getInstance().setServiceWorkerClient(new ServiceWorkerClient() {
            @Override public WebResourceResponse shouldInterceptRequest(WebResourceRequest request) {
                return check(request, refererHost(request), null) ? nothing() : null;
            }
        });
    }

    static Suffixes suffixes() {
        await(suffixesReady, 4);
        Suffixes s = suffixes;
        return s != null ? s : new Suffixes("com\norg\nnet");
    }

    /** The part of a host that one owner has: "news.example.co.uk" gives "example.co.uk". */
    static String site(String host) { return suffixes().registrableDomain(host); }

    static boolean isUnblocked(String host) { return !unblocked.isEmpty() && unblocked.contains(site(host)); }

    /** Whether to stop this request. Called on threads of the engine, never on the main one. */
    static boolean check(WebResourceRequest request, String pageHost, String popupFrom) {
        if (!on) return false;
        String url = request.getUrl().toString();
        if (!url.startsWith("http")) return false;
        await(ready, 5);
        Filter f = filter;
        if (f == null || isUnblocked(pageHost)) return false;
        if (request.isForMainFrame()) return popupFrom != null && f.shouldBlock(url, popupFrom, Filter.POPUP);
        String from = refererHost(request);
        return f.shouldBlock(url, from.isEmpty() ? pageHost : from, types(request));
    }

    static WebResourceResponse nothing() {
        return new WebResourceResponse("text/plain", "utf-8", new ByteArrayInputStream(new byte[0]));
    }

    static List<String> hidden(String host) {
        Filter f = filter;
        return !on || f == null || host.isEmpty() || isUnblocked(host) ? Collections.emptyList() : f.hiddenSelectors(host);
    }

    static String refererHost(WebResourceRequest request) {
        for (Map.Entry<String, String> h : request.getRequestHeaders().entrySet())
            if (h.getKey().equalsIgnoreCase("Referer")) return Address.hostOf(h.getValue());
        return "";
    }

    /** What the request may be for. Android does not say, but the Accept header and the name tell most of it. */
    static int types(WebResourceRequest request) {
        String accept = "";
        for (Map.Entry<String, String> h : request.getRequestHeaders().entrySet())
            if (h.getKey().equalsIgnoreCase("Accept")) accept = h.getValue().toLowerCase(Locale.ROOT);
        String path = request.getUrl().getPath();
        return Filter.typesOf(accept, path == null ? "" : path);
    }

    private static void await(CountDownLatch what, int seconds) {
        try {
            what.await(seconds, TimeUnit.SECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private static File file(Context context, String name) { return new File(context.getFilesDir(), "lists/" + name); }

    private static Filter load(Context context) throws IOException {
        String[] texts = new String[LISTS.length];
        for (int i = 0; i < LISTS.length; i++) {
            File fresh = file(context, LISTS[i]);
            byte[] bytes = fresh.exists() ? read(new java.io.FileInputStream(fresh)) : asset(context, LISTS[i]);
            texts[i] = new String(bytes, StandardCharsets.ISO_8859_1);
        }
        return new Filter(suffixes, texts);
    }

    private static void refresh(Context context, Store store) {
        long last = store.settings.getLong("listsChecked", 0), now = System.currentTimeMillis();
        // The first time only after a while: the lists in a new app are fresh enough.
        if (last == 0) store.settings.edit().putLong("listsChecked", now).apply();
        if (last == 0 || (now - last < REFRESH && now > last) || !store.on("freshLists", true) || !on) return;
        try {
            byte[][] texts = new byte[LISTS.length][];
            for (int i = 0; i < LISTS.length; i++) texts[i] = download("https://easylist.to/easylist/" + LISTS[i]);
            for (int i = 0; i < LISTS.length; i++) {
                File to = file(context, LISTS[i]), part = file(context, LISTS[i] + ".part");
                to.getParentFile().mkdirs();
                try (FileOutputStream out = new FileOutputStream(part)) {
                    out.write(texts[i]);
                    out.getFD().sync();
                }
                if (!part.renameTo(to)) throw new IOException("Could not replace " + to);
            }
            store.settings.edit().putLong("listsChecked", now).apply();
            filter = load(context);
        } catch (IOException | RuntimeException e) {
            Log.w("Howl", "The block lists were not refreshed: " + e.getMessage()); // tried again at the next start
        }
    }

    private static byte[] download(String url) throws IOException {
        byte[] text = get(url);
        if (text.length < 200000 || !new String(text, 0, 8, StandardCharsets.ISO_8859_1).equals("[Adblock")) throw new IOException("Not a block list");
        return text;
    }

    /** Fetches something for Howl itself, saying no more than that. */
    static byte[] get(String url) throws IOException {
        HttpsURLConnection c = (HttpsURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(20000);
        c.setReadTimeout(20000);
        c.setRequestProperty("User-Agent", "Howl"); // the usual one names the model of the phone
        try {
            if (c.getResponseCode() != 200) throw new IOException("Status " + c.getResponseCode());
            return read(c.getInputStream());
        } finally {
            c.disconnect();
        }
    }

    private static byte[] asset(Context context, String name) throws IOException { return read(context.getAssets().open(name)); }

    private static byte[] read(InputStream from) throws IOException {
        try (InputStream in = from) {
            ByteArrayOutputStream out = new ByteArrayOutputStream(1 << 21);
            byte[] part = new byte[1 << 16];
            for (int n; (n = in.read(part)) > 0; ) {
                out.write(part, 0, n);
                if (out.size() > 30 << 20) throw new IOException("Too long");
            }
            return out.toByteArray();
        }
    }
}
