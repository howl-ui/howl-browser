package io.github.howlui.browser;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Finds the version in the name of a published file, and tells which of two is newer. */
final class Version {
    private static final Pattern NAME = Pattern.compile("HowlBrowser-Android-(\\d{1,4}\\.\\d{1,4}\\.\\d{1,4})\\.apk");

    private Version() {}

    /** "1.2.0" from "HowlBrowser-Android-1.2.0.apk", or null for any other file. */
    static String of(String file) {
        Matcher m = NAME.matcher(file);
        return m.matches() ? m.group(1) : null;
    }

    static boolean newer(String a, String than) {
        String[] x = a.split("\\."), y = than.split("\\.");
        for (int i = 0; i < Math.max(x.length, y.length); i++) {
            int p = i < x.length ? Integer.parseInt(x[i]) : 0, q = i < y.length ? Integer.parseInt(y[i]) : 0;
            if (p != q) return p > q;
        }
        return false;
    }
}
