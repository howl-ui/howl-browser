package io.github.howlui.browser;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;

/** The checks of tests/tests.cpp for the parts that were ported to Java. Runs on the computer, not on a phone. */
public final class Tests {
    private static int failed, passed;
    private static Suffixes suffixes;

    private static void check(boolean ok, String what) {
        if (ok) passed++;
        else {
            failed++;
            System.out.println("FAILED: " + what);
        }
    }

    private static void same(Object got, Object want, String what) {
        check(got.equals(want), what + ": got " + got + ", expected " + want);
    }

    public static void main(String[] args) throws Exception {
        Path lists = Path.of(args[0]);
        suffixes = new Suffixes(Files.readString(lists.resolve("public_suffix_list.dat")));
        suffixes();
        addresses();
        patterns();
        options();
        expressions();
        exceptions();
        hiding();
        versions();
        bundled(lists);
        System.out.println(passed + " checks passed, " + failed + " failed");
        if (failed > 0) System.exit(1);
    }

    private static void suffixes() {
        String[][] cases = {
                {"www.example.com", "example.com"}, {"a.b.example.co.uk", "example.co.uk"}, {"co.uk", "co.uk"},
                {"alice.github.io", "alice.github.io"}, {"a.b.c.kawasaki.jp", "b.c.kawasaki.jp"},
                {"www.city.kawasaki.jp", "city.kawasaki.jp"}, {"10.0.0.1", "10.0.0.1"}, {"a.b.unknowntld", "b.unknowntld"}};
        for (String[] c : cases) same(suffixes.registrableDomain(c[0]), c[1], c[0]);
    }

    private static void addresses() {
        String[][] urls = {
                {"example.com", "https://example.com"}, {"  Example.COM/Path?q=A B ", "https://example.com/Path?q=A%20B"},
                {"example.com:8443/x", "https://example.com:8443/x"}, {"HTTP://example.com", "http://example.com"},
                {"https://example.com/a b", "https://example.com/a%20b"}, {"localhost", "http://localhost"},
                {"localhost:3000/app", "http://localhost:3000/app"}, {"127.0.0.1:8080", "http://127.0.0.1:8080"},
                {"[::1]:8080/x", "http://[::1]:8080/x"}, {"router/", "http://router/"}, {"nas:5000", "http://nas:5000"},
                {"printer.internal/", "https://printer.internal/"}, {"m\u00fcnchen.de", "https://xn--mnchen-3ya.de"},
                {"about:blank", "about:blank"}};
        for (String[] c : urls) {
            Address a = Address.parse(c[0], suffixes);
            check(a.kind == Address.Kind.URL, c[0] + " is a URL");
            same(a.text, c[1], c[0]);
        }
        String[][] searches = {
                {"gold vein", "gold vein"}, {"howl", "howl"}, {"what is example.com", "what is example.com"},
                {"example.com review", "example.com review"}, {"? example.com", "example.com"}, {"3.14", "3.14"},
                {"1.2.3", "1.2.3"}, {"999.1.1.1", "999.1.1.1"}, {"node.js", "node.js"}, {"std::vector", "std::vector"},
                {"tcp/ip", "tcp/ip"}, {"me@example.com", "me@example.com"}, {"site:example.com gold", "site:example.com gold"},
                {"javascript:alert(1)", "javascript:alert(1)"}, {"example.com:99999", "example.com:99999"}, {"https://", "https://"},
                {"file:///sdcard/x", "file:///sdcard/x"}, {"intent://x#Intent;end", "intent://x#Intent;end"}, {"-a.com", "-a.com"}};
        for (String[] c : searches) {
            Address a = Address.parse(c[0], suffixes);
            check(a.kind == Address.Kind.SEARCH, c[0] + " is a search");
            same(a.text, c[1], c[0]);
        }
        check(Address.parse("   ", suffixes).kind == Address.Kind.EMPTY, "spaces are empty");
        check(Address.parse("?", suffixes).kind == Address.Kind.EMPTY, "? is empty");
        same(Address.searchUrl("https://s.test/?q=%s&x=1", "a&b c%"), "https://s.test/?q=a%26b%20c%25&x=1", "search address");
        same(Address.hostOf("https://example.com@evil.test/"), "evil.test", "host after @");
        same(Address.hostOf("https://example.com\\@evil.test/"), "example.com", "host before a backslash");
        same(Address.hostOf("https://User@Example.com:443/x"), "example.com", "host without port");
        same(Address.hostOf("about:blank"), "", "no host");
    }

    private static Filter engine(String rules) { return new Filter(suffixes, rules); }

    private static void patterns() {
        Filter e = engine("! comment\n||ads.example^\n/banner/*/img^\n|https://start.test/x\nswf|\n||wild.test/*/track.js\n"
                + "||exact.test^$match-case\n/ad[0-9]+\\.png/\n");
        String[] hits = {"https://ads.example/x.js", "https://sub.ads.example:8080/x.js", "https://ADS.example",
                "https://cdn.test/banner/foo/img?x", "https://cdn.test/banner/foo/bar/img", "https://start.test/xyz",
                "https://cdn.test/movie.swf", "https://wild.test/a/b/track.js", "https://cdn.test/ad42.png"};
        String[] misses = {"https://badads.example/x.js", "https://ads.example.com/x.js", "https://site.test/?u=https://ads.example/",
                "https://cdn.test/banner/foo/imgraph", "https://other.test/?https://start.test/x", "https://cdn.test/movie.swf?x",
                "https://cdn.test/ad.png", "data:text/plain,ads.example"};
        for (String url : hits) check(e.shouldBlock(url, "site.test", Filter.SCRIPT), "blocks " + url);
        for (String url : misses) check(!e.shouldBlock(url, "site.test", Filter.SCRIPT), "leaves " + url);
    }

    private static void options() {
        Filter e = engine("||third.test^$third-party\n||first.test^$~third-party\n||img.test^$image\n||noimg.test^$~image\n"
                + "||dom.test^$domain=a.test|~x.a.test\n||pop.test^$popup\n||doc.test^$document\n||csp.test^$csp=script-src\n");
        check(e.shouldBlock("https://third.test/a", "site.test", Filter.SCRIPT), "third party");
        check(!e.shouldBlock("https://third.test/a", "www.third.test", Filter.SCRIPT), "not third party");
        check(e.shouldBlock("https://cdn.first.test/a", "first.test", Filter.SCRIPT), "first party");
        check(!e.shouldBlock("https://first.test/a", "site.test", Filter.SCRIPT), "not first party");
        check(e.shouldBlock("https://img.test/a", "site.test", Filter.IMAGE), "image");
        check(!e.shouldBlock("https://img.test/a", "site.test", Filter.SCRIPT), "not an image");
        check(!e.shouldBlock("https://noimg.test/a", "site.test", Filter.IMAGE), "~image");
        check(e.shouldBlock("https://noimg.test/a", "site.test", Filter.XHR), "~image, a request");
        check(e.shouldBlock("https://dom.test/a", "a.test", Filter.SCRIPT), "domain");
        check(e.shouldBlock("https://dom.test/a", "www.a.test", Filter.SCRIPT), "domain, below it");
        check(!e.shouldBlock("https://dom.test/a", "x.a.test", Filter.SCRIPT), "domain, left out");
        check(!e.shouldBlock("https://dom.test/a", "b.test", Filter.SCRIPT), "domain, another");
        check(e.shouldBlock("https://pop.test/a", "site.test", Filter.POPUP), "popup");
        check(!e.shouldBlock("https://pop.test/a", "site.test", Filter.SCRIPT), "not a popup");
        check(e.shouldBlock("https://doc.test/a", "site.test", Filter.DOCUMENT), "document");
        check(e.shouldBlock("https://img.test/a", "site.test", Filter.typesOf("image/avif,image/webp,*/*;q=0.8", "/a")), "type from the header");
        check(!e.shouldBlock("https://img.test/a", "site.test", Filter.typesOf("*/*", "/a.js")), "type from the name");
        same(Filter.typesOf("text/html,*/*", "/x.js"), Filter.SUBDOCUMENT, "the header goes first");
        same(Filter.typesOf("*/*", "/v1.2/ads"), Filter.typesOf("*/*", "/ads"), "a dot in a folder is no ending");
        check(!e.shouldBlock("https://csp.test/a", "site.test", Filter.SCRIPT), "an option it does not know");
    }

    private static void expressions() {
        String[][] hits = {{"/ads?[0-9]\\.js/", "https://cdn.test/ad1.js"}, {"/ads?[0-9]\\.js/", "https://cdn.test/ADS1.JS"},
                {"/(foo|bar)-unit\\d+/", "https://cdn.test/bar-unit7"}, {"/first\\d|second\\d/", "https://cdn.test/second2"},
                {"/track(er)?[a-z]{0,2}x{0,1}\\/go/", "https://cdn.test/track/go"}, {"/pi+xel\\d/", "https://cdn.test/piiixel1"},
                {"/\\x61dv\\d/", "https://cdn.test/adv1"}, {"/[(|]?a\\.b[)]*c\\d/", "https://cdn.test/a.bc1"}};
        for (String[] c : hits) check(engine(c[0]).shouldBlock(c[1], "site.test", Filter.SCRIPT), c[0] + " blocks " + c[1]);
        check(!engine("/(foo|bar)-unit\\d+/").shouldBlock("https://cdn.test/baz-unit7", "site.test", Filter.SCRIPT), "baz-unit7");
        same(Filter.requiredText("ads\\/banner[0-9]"), "ads/banner", "text of an expression");
        same(Filter.requiredText("[0-9]track"), "track", "text at the end of an expression");

        Filter e = new Filter(suffixes, "||one.test^\n-banner-*$domain=a.test|~x.a.test\n@@||one.test/ok/\n",
                "||two.test^\n@@||two.test^$domain=y.x.a.test\n");
        same(e.ruleCount(), 5, "rules of two lists");
        check(e.shouldBlock("https://one.test/a", "site.test", Filter.SCRIPT), "first list");
        check(!e.shouldBlock("https://one.test/ok/a", "site.test", Filter.SCRIPT), "first list, exception");
        check(e.shouldBlock("https://two.test/a", "x.a.test", Filter.SCRIPT), "second list");
        check(!e.shouldBlock("https://two.test/a", "y.x.a.test", Filter.SCRIPT), "second list, exception");
        check(e.shouldBlock("https://cdn.test/my-banner-1.js", "www.a.test", Filter.SCRIPT), "no word to look up");
        check(!e.shouldBlock("https://cdn.test/my-banner-1.js", "y.x.a.test", Filter.SCRIPT), "no word, left out");
        check(!e.shouldBlock("https://cdn.test/my-banner-1.js", "aa.test", Filter.SCRIPT), "no word, another site");
        check(!new Filter(suffixes).shouldBlock("https://one.test/", "a.test", Filter.SCRIPT), "no lists");
    }

    private static void exceptions() {
        Filter e = engine("||ads.test^\n@@||ads.test/ok/$domain=good.test\n||evil.test^$important\n@@||evil.test^\n");
        check(e.shouldBlock("https://ads.test/ok/a.js", "site.test", Filter.SCRIPT), "exception for another site");
        check(!e.shouldBlock("https://ads.test/ok/a.js", "good.test", Filter.SCRIPT), "exception");
        check(e.shouldBlock("https://ads.test/a.js", "good.test", Filter.SCRIPT), "exception for another path");
        check(e.shouldBlock("https://evil.test/a.js", "good.test", Filter.SCRIPT), "important");
    }

    private static void hiding() {
        Filter e = engine("##.generic\nexample.com,other.test##.ad\nexample.com#@#.ad\nexample.com##.box > a\n"
                + "example.com,~sub.example.com##.not-sub\nexample.com##x{}body\nexample.com#?#.ext:has(b)\n");
        same(e.hiddenSelectors("sub.example.com"), List.of(".box > a"), "hidden on sub.example.com");
        same(e.hiddenSelectors("other.test"), List.of(".ad"), "hidden on other.test");
        same(e.hiddenSelectors("example.com").size(), 2, "hidden on example.com");
        check(e.hiddenSelectors("nothing.test").isEmpty(), "hidden on nothing.test");
    }

    private static void versions() {
        same(Version.of("HowlBrowser-Android-1.2.0.apk"), "1.2.0", "version in a name");
        for (String name : new String[]{"HowlBrowser.exe", "HowlBrowser-Android-1.2.apk", "HowlBrowser-Android-1.2.0.apk.exe", "x/HowlBrowser-Android-1.2.0.apk"})
            check(Version.of(name) == null, "no version in " + name);
        check(Version.newer("1.0.1", "1.0.0") && Version.newer("1.10.0", "1.9.9") && Version.newer("2.0.0", "1.99.99"), "newer");
        check(!Version.newer("1.0.0", "1.0.0") && !Version.newer("1.9.9", "1.10.0"), "not newer");
    }

    private static void bundled(Path lists) throws Exception {
        String easylist = Files.readString(lists.resolve("easylist.txt"), StandardCharsets.ISO_8859_1);
        String easyprivacy = Files.readString(lists.resolve("easyprivacy.txt"), StandardCharsets.ISO_8859_1);
        long t0 = System.nanoTime();
        Filter e = new Filter(suffixes, easylist, easyprivacy);
        long t1 = System.nanoTime();
        check(e.ruleCount() > 50000, "enough rules");
        check(e.shouldBlock("https://securepubads.g.doubleclick.net/tag/js/gpt.js", "news.test", Filter.SCRIPT), "Google's ads");
        check(e.shouldBlock("https://www.google-analytics.com/analytics.js", "news.test", Filter.SCRIPT), "Google Analytics");
        check(!e.shouldBlock("https://upload.wikimedia.org/wikipedia/commons/a/a9/Example.jpg", "en.wikipedia.org", Filter.IMAGE), "a picture on Wikipedia");
        check(!e.shouldBlock("https://github.githubassets.com/assets/app-1234.js", "github.com", Filter.SCRIPT), "a script on GitHub");
        long t2 = System.nanoTime();
        for (int i = 0; i < 10000; i++)
            e.shouldBlock("https://cdn.shop.test/assets/v2/images/products/12345/main-large.jpg?width=600&v=" + i, "shop.test", Filter.IMAGE);
        long t3 = System.nanoTime();
        System.out.println(e.ruleCount() + " rules in " + (t1 - t0) / 1000000 + " ms, " + (t3 - t2) / 10000000.0 + " microseconds per request");
        if (System.getenv("HOWL_URLS") != null) // for comparing with the Windows engine
            for (String line : Files.readAllLines(Path.of(System.getenv("HOWL_URLS")))) {
                String[] p = line.split("\t");
                System.out.println((e.shouldBlock(p[0], p[1], Integer.parseInt(p[2])) ? "1" : "0") + "\t" + line);
            }
    }
}
