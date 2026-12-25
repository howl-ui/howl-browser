package io.github.howlui.browser;

import java.io.UnsupportedEncodingException;
import java.net.IDN;
import java.net.URLEncoder;
import java.util.Locale;

/** What was typed into the address bar: a URL or a search. A port of src/core/address.cpp, without Windows paths. */
final class Address {
    enum Kind { EMPTY, URL, SEARCH }

    final Kind kind;
    final String text;
    final boolean guessed; // https was assumed

    private Address(Kind kind, String text, boolean guessed) {
        this.kind = kind;
        this.text = text;
        this.guessed = guessed;
    }

    private static Address url(String text, boolean guessed) { return new Address(Kind.URL, text, guessed); }
    private static Address search(String text) { return new Address(Kind.SEARCH, text, false); }

    static Address parse(String typed, Suffixes suffixes) {
        String input = typed.trim();
        if (input.isEmpty()) return new Address(Kind.EMPTY, "", false);
        if (input.charAt(0) == '?') {
            String terms = input.substring(1).trim();
            return terms.isEmpty() ? new Address(Kind.EMPTY, "", false) : search(terms);
        }
        String lower = input.toLowerCase(Locale.ROOT);
        for (String scheme : new String[]{"http://", "https://"}) {
            if (!lower.startsWith(scheme)) continue;
            return input.length() == scheme.length() ? search(input) : url(scheme + input.substring(scheme.length()).replace(" ", "%20"), false);
        }
        if (lower.equals("about:blank")) return url(lower, false);

        // What is left is a bare host with an optional port and path, or a search.
        int end = firstOf(input, "/?#", 0);
        String authority = input.substring(0, end), rest = input.substring(end);
        if (authority.isEmpty() || firstOf(authority, " \t@\\\"", 0) < authority.length()) return search(input);
        String host = authority, port = "";
        int colon = authority.lastIndexOf(':'), bracket = authority.lastIndexOf(']');
        if (colon >= 0 && colon > bracket) {
            host = authority.substring(0, colon);
            port = authority.substring(colon + 1);
            if (!validPort(port)) return search(input);
        }
        String suffix = (port.isEmpty() ? "" : ":" + port) + rest.replace(" ", "%20");
        if (host.startsWith("[")) {
            boolean ok = host.length() > 4 && host.matches("\\[[0-9a-fA-F:.]+]") && host.indexOf(':') > 0;
            return ok ? url("http://" + host.toLowerCase(Locale.ROOT) + suffix, false) : search(input);
        }
        String ascii;
        try {
            ascii = (Suffixes.isAscii(host) ? host : IDN.toASCII(host)).toLowerCase(Locale.ROOT);
        } catch (IllegalArgumentException e) {
            return search(input);
        }
        if (ascii.endsWith(".") && ascii.length() > 1) ascii = ascii.substring(0, ascii.length() - 1);
        if (!validHost(ascii)) return search(input);
        if (ascii.equals("localhost") || ascii.endsWith(".localhost") || Suffixes.isIpAddress(ascii)) return url("http://" + ascii + suffix, false);
        if (ascii.indexOf('.') < 0) {
            // "router/" and "nas:5000/x" are local hosts; a lone word or "tcp/ip" is a search.
            boolean local = !port.isEmpty() || (rest.endsWith("/") && rest.indexOf(' ') < 0);
            return local ? url("http://" + ascii + suffix, false) : search(input);
        }
        if (ascii.matches("[0-9.]+")) return search(input); // 3.14 or 1.2.3 is not a host
        if (suffixes.suffixLength(ascii) > 0 || !port.isEmpty() || rest.startsWith("/")) return url("https://" + ascii + suffix, true);
        return search(input);
    }

    /** Fills "%s" in a search address with the encoded terms. */
    static String searchUrl(String template, String terms) {
        try {
            return template.replace("%s", URLEncoder.encode(terms, "UTF-8").replace("+", "%20"));
        } catch (UnsupportedEncodingException e) {
            throw new AssertionError(e);
        }
    }

    /** The host of a URL in lowercase, or "". */
    static String hostOf(String url) {
        if (url == null) return "";
        int scheme = url.indexOf("://");
        if (scheme <= 0) return "";
        int begin = scheme + 3, end = firstOf(url, "/?#\\", begin);
        String authority = url.substring(begin, end);
        authority = authority.substring(authority.lastIndexOf('@') + 1);
        int colon = authority.lastIndexOf(':');
        if (colon > authority.lastIndexOf(']')) authority = authority.substring(0, colon);
        return authority.toLowerCase(Locale.ROOT);
    }

    static int firstOf(String s, String any, int from) {
        for (int i = from; i < s.length(); i++) if (any.indexOf(s.charAt(i)) >= 0) return i;
        return s.length();
    }

    private static boolean validPort(String p) {
        return p.matches("[0-9]{1,5}") && Integer.parseInt(p) <= 65535;
    }

    private static boolean validHost(String host) {
        if (host.isEmpty() || host.length() > 253) return false;
        for (String label : host.split("\\.", -1))
            if (label.length() > 63 || !label.matches("[a-z0-9_]([a-z0-9_-]*[a-z0-9_])?")) return false;
        return true;
    }
}
