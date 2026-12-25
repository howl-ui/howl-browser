package io.github.howlui.browser;

import java.net.IDN;
import java.util.HashSet;
import java.util.Locale;

/** Mozilla's Public Suffix List. Hosts are lowercase and in punycode. A port of src/core/suffix.cpp. */
final class Suffixes {
    private final HashSet<String> rules = new HashSet<>(16000), wildcards = new HashSet<>(), exceptions = new HashSet<>();

    Suffixes(String text) {
        for (int at = 0; at < text.length(); ) {
            int end = text.indexOf('\n', at);
            if (end < 0) end = text.length();
            String line = text.substring(at, end).trim();
            at = end + 1;
            if (line.isEmpty() || line.startsWith("//")) continue;
            for (int i = 0; i < line.length(); i++)
                if (line.charAt(i) == ' ' || line.charAt(i) == '\t') line = line.substring(0, i);
            HashSet<String> set = rules;
            if (line.startsWith("*.")) {
                set = wildcards;
                line = line.substring(2);
            } else if (line.startsWith("!")) {
                set = exceptions;
                line = line.substring(1);
            }
            try {
                set.add(isAscii(line) ? line : IDN.toASCII(line).toLowerCase(Locale.ROOT));
            } catch (IllegalArgumentException e) {
                // A name this device cannot convert. Its hosts then count by their last label.
            }
        }
    }

    static boolean isAscii(String s) {
        for (int i = 0; i < s.length(); i++) if (s.charAt(i) > 127) return false;
        return true;
    }

    /** Length of the public suffix of {@code host}, or 0 when only the implicit "*" rule applies. */
    int suffixLength(String host) {
        for (String s = host; ; ) {
            int dot = s.indexOf('.');
            if (exceptions.contains(s)) return dot < 0 ? 0 : s.length() - dot - 1;
            if (rules.contains(s)) return s.length();
            if (dot < 0) return 0;
            String parent = s.substring(dot + 1);
            if (wildcards.contains(parent)) return s.length();
            s = parent;
        }
    }

    /** "a.b.example.co.uk" becomes "example.co.uk". IP addresses and bare suffixes return unchanged. */
    String registrableDomain(String host) {
        if (isIpAddress(host)) return host;
        int suffix = suffixLength(host);
        if (suffix == 0) {
            int dot = host.lastIndexOf('.');
            if (dot < 0) return host;
            suffix = host.length() - dot - 1;
        }
        if (suffix >= host.length()) return host;
        int dot = host.lastIndexOf('.', host.length() - suffix - 2);
        return dot < 0 ? host : host.substring(dot + 1);
    }

    /** Dotted IPv4 or bracketed IPv6. */
    static boolean isIpAddress(String host) {
        if (host.startsWith("[")) return host.endsWith("]");
        String[] parts = host.split("\\.", -1);
        if (parts.length != 4) return false;
        for (String p : parts) {
            if (p.isEmpty() || p.length() > 3) return false;
            int v = 0;
            for (int i = 0; i < p.length(); i++) {
                char c = p.charAt(i);
                if (c < '0' || c > '9') return false;
                v = v * 10 + c - '0';
            }
            if (v > 255) return false;
        }
        return true;
    }
}
