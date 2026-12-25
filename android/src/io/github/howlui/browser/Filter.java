package io.github.howlui.browser;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;
import java.util.regex.PatternSyntaxException;

/**
 * Adblock Plus syntax: network rules plus site-specific element hiding ("example.com##.ad"). A port of
 * src/core/filter.cpp, which explains the choices. It runs for every request of every page on over
 * 100,000 rules, so the rules are numbers in shared arrays, filed under their rarest word. Immutable
 * once built.
 */
final class Filter {
    static final int OTHER = 1, SCRIPT = 2, IMAGE = 4, STYLESHEET = 8, XHR = 16, SUBDOCUMENT = 32, FONT = 64, MEDIA = 128,
            WEBSOCKET = 256, PING = 512, OBJECT = 1024, DOCUMENT = 2048, POPUP = 4096;
    private static final int SUBRESOURCE = 2047;
    private static final int HOST = 1, START = 2, END = 4, MATCH_CASE = 8, EXCEPTION = 16, IMPORTANT = 32, THIRD = 64, FIRST = 128;

    private final Suffixes suffixes;
    private byte[] text = new byte[1 << 21]; // of all patterns
    private int textSize;
    private int count;
    private int[] token = new int[1 << 17], pattern = new int[1 << 17], limits = new int[1 << 17];
    private int[] shape = new int[1 << 17]; // flags << 16 | regex
    private int[] size = new int[1 << 17];  // types << 16 | length
    private long[] domains = new long[1 << 14]; // hashes; the lowest bit is set for "~domain"
    private int domainCount;
    private int[] limitFirst = new int[1 << 12], limitCount = new int[1 << 12]; // negative: only names exceptions
    private int limitTotal = 1;
    private final List<Pattern> regexes = new ArrayList<>();
    private final List<byte[]> regexTexts = new ArrayList<>(); // without which the expression cannot match
    private Index block, allow;
    private Hiding hiding = new Hiding(), unhiding = new Hiding();

    private static final class Index {
        int begin, end, tokensBegin;
        int[] slotToken, slotFirst;

        int find(int token) {
            int mask = slotToken.length - 1, i = token & mask;
            while (slotToken[i] != 0 && slotToken[i] != token) i = (i + 1) & mask;
            return i;
        }
    }

    /** Selectors by domain. {@code keys} holds the hash of the domain above the entry's number. */
    private static final class Hiding {
        long[] keys = new long[1 << 14];
        String[] selector = new String[1 << 14], domain = new String[1 << 14], excluded = new String[1 << 14];
        int count;

        void add(String d, String s, String e) {
            if (count == keys.length) {
                keys = Arrays.copyOf(keys, count * 2);
                selector = Arrays.copyOf(selector, count * 2);
                domain = Arrays.copyOf(domain, count * 2);
                excluded = Arrays.copyOf(excluded, count * 2);
            }
            keys[count] = hashDomain(d) << 32 | count;
            selector[count] = s;
            domain[count] = d;
            excluded[count++] = e;
        }

        void each(String host, List<String> out) {
            for (String d = host; ; ) {
                long key = hashDomain(d) << 32;
                int i = Arrays.binarySearch(keys, key);
                if (i < 0) i = ~i;
                for (; i < keys.length && keys[i] >>> 32 == key >>> 32; i++) {
                    int n = (int) keys[i];
                    if (!domain[n].equals(d)) continue;
                    boolean skip = false;
                    if (!excluded[n].isEmpty()) for (String e : excluded[n].split(",")) skip |= host.equals(e) || host.endsWith("." + e);
                    if (!skip) out.add(selector[n]);
                }
                int dot = d.indexOf('.');
                if (dot < 0) return;
                d = d.substring(dot + 1);
            }
        }
    }

    /** The lists are read as ISO-8859-1, so that a character is a byte. */
    Filter(Suffixes suffixes, String... lists) {
        this.suffixes = suffixes;
        regexes.add(null);
        regexTexts.add(null);
        for (String list : lists) {
            for (int at = 0; at < list.length(); ) {
                int end = list.indexOf('\n', at);
                if (end < 0) end = list.length();
                addLine(list.substring(at, end).trim());
                at = end + 1;
            }
        }
        build();
    }

    int ruleCount() { return count; }

    private void addLine(String line) {
        if (line.isEmpty() || line.charAt(0) == '!' || line.charAt(0) == '[' || line.length() > 60000) return;
        // Element hiding uses "##" and "#@#"; "#?#", "#$#" and friends are not plain CSS.
        int hash = line.indexOf('#');
        if (hash >= 0 && hash + 1 < line.length()) {
            if (line.startsWith("##", hash)) { addHiding(line.substring(0, hash), line.substring(hash + 2), hiding); return; }
            if (line.startsWith("#@#", hash)) { addHiding(line.substring(0, hash), line.substring(hash + 3), unhiding); return; }
            if (line.startsWith("#?#", hash) || line.startsWith("#$#", hash) || line.startsWith("#@?#", hash) || line.startsWith("#@$#", hash)) return;
        }
        addRule(line);
    }

    private static void addHiding(String names, String selector, Hiding to) {
        if (names.isEmpty() || selector.isEmpty() || selector.startsWith("+js(")) return;
        // Braces could close the generated rule and start another one.
        if (selector.indexOf('{') >= 0 || selector.indexOf('}') >= 0) return;
        String excluded = "";
        String[] parts = names.split(",");
        for (String d : parts) if (d.trim().startsWith("~")) excluded += (excluded.isEmpty() ? "" : ",") + lower(d.trim().substring(1));
        for (String d : parts) {
            d = lower(d.trim());
            if (!d.isEmpty() && !d.startsWith("~")) to.add(d, selector, excluded);
        }
    }

    private static int typeOption(String name) {
        switch (name) {
            case "script": return SCRIPT;
            case "image": return IMAGE;
            case "stylesheet": case "css": return STYLESHEET;
            case "xmlhttprequest": case "xhr": return XHR;
            case "subdocument": case "frame": return SUBDOCUMENT;
            case "font": return FONT;
            case "media": return MEDIA;
            case "websocket": return WEBSOCKET;
            case "ping": case "beacon": return PING;
            case "object": return OBJECT;
            case "other": return OTHER;
            case "document": case "doc": return DOCUMENT;
            case "popup": return POPUP;
            default: return 0;
        }
    }

    /** The kinds a request may be of, from its Accept header and its path. Several when they do not settle it. */
    static int typesOf(String accept, String path) {
        if (accept.startsWith("text/css")) return STYLESHEET;
        if (accept.startsWith("text/html")) return SUBDOCUMENT;
        if (accept.startsWith("image/")) return IMAGE;
        int dot = path.lastIndexOf('.');
        switch (dot < path.lastIndexOf('/') ? "" : lower(path.substring(dot + 1))) {
            case "js": case "mjs": return SCRIPT;
            case "css": return STYLESHEET;
            case "woff": case "woff2": case "ttf": case "otf": return FONT;
            case "mp4": case "webm": case "m3u8": case "ts": case "m4s": case "mp3": case "m4a": return MEDIA | XHR;
            case "png": case "jpg": case "jpeg": case "gif": case "webp": case "svg": case "avif": return IMAGE | XHR;
            case "json": return XHR;
            default: return SCRIPT | XHR | PING | MEDIA | OTHER;
        }
    }

    private void addRule(String line) {
        int flags = 0;
        if (line.startsWith("@@")) {
            flags |= EXCEPTION;
            line = line.substring(2);
        }
        String options = "";
        boolean isRegex = false;
        if (line.length() > 2 && line.charAt(0) == '/') {
            int close = line.lastIndexOf('/');
            if (close > 1 && (close + 1 == line.length() || line.charAt(close + 1) == '$')) {
                isRegex = Address.firstOf(line, "\\[(+|{", 1) < close;
                if (isRegex) {
                    if (close + 1 < line.length()) options = line.substring(close + 2);
                    line = line.substring(1, close);
                }
            }
        }
        if (!isRegex) {
            int dollar = line.lastIndexOf('$');
            if (dollar >= 0 && dollar + 1 < line.length() && (isAlnum(line.charAt(dollar + 1)) || line.charAt(dollar + 1) == '~')) {
                options = line.substring(dollar + 1);
                line = line.substring(0, dollar);
            }
        }

        int include = 0, exclude = 0;
        String names = "";
        if (!options.isEmpty()) {
            for (String option : options.split(",")) {
                option = option.trim();
                boolean negated = option.startsWith("~");
                if (negated) option = option.substring(1);
                int eq = option.indexOf('=');
                String name = lower(eq < 0 ? option : option.substring(0, eq));
                int type = typeOption(name);
                if (type != 0) {
                    if (negated) exclude |= type; else include |= type;
                } else if (name.equals("third-party") || name.equals("3p")) {
                    flags = flags & ~(THIRD | FIRST) | (negated ? FIRST : THIRD);
                } else if (name.equals("first-party") || name.equals("1p")) {
                    flags = flags & ~(THIRD | FIRST) | (negated ? THIRD : FIRST);
                } else if (name.equals("match-case")) {
                    flags |= MATCH_CASE;
                } else if (name.equals("important")) {
                    flags |= IMPORTANT;
                } else if (name.equals("all")) {
                    include |= SUBRESOURCE | DOCUMENT | POPUP;
                } else if ((name.equals("domain") || name.equals("from")) && eq >= 0) {
                    names = option.substring(eq + 1);
                } else {
                    return; // csp, redirect, removeparam, generichide...: applying it as a plain block would be wrong
                }
            }
        }
        int types = (include != 0 ? include : SUBRESOURCE) & ~exclude;
        if (types == 0) return;

        int firstDomain = domainCount;
        boolean only = false;
        if (!names.isEmpty()) {
            for (String d : names.split("\\|")) {
                boolean notThere = d.startsWith("~");
                if (notThere) d = d.substring(1);
                if (d.isEmpty()) continue;
                if (domainCount == domains.length) domains = Arrays.copyOf(domains, domainCount * 2);
                domains[domainCount++] = hashDomain(d) << 1 | (notThere ? 1 : 0);
                only |= !notThere;
            }
        }

        int regex = 0, at = 0;
        if (isRegex) {
            try {
                regexes.add(Pattern.compile(line, (flags & MATCH_CASE) != 0 ? 0 : Pattern.CASE_INSENSITIVE));
            } catch (PatternSyntaxException e) {
                domainCount = firstDomain;
                return;
            }
            regexTexts.add(bytes(requiredText(line)));
            regex = regexes.size() - 1;
            line = "";
        } else {
            if (line.startsWith("||")) {
                flags |= HOST;
                line = line.substring(2);
            } else if (line.startsWith("|")) {
                flags |= START;
                line = line.substring(1);
            }
            if (line.endsWith("|")) {
                flags |= END;
                line = line.substring(0, line.length() - 1);
            }
            while ((flags & (HOST | START)) == 0 && line.startsWith("*")) line = line.substring(1);
            while ((flags & END) == 0 && line.endsWith("*")) line = line.substring(0, line.length() - 1);
            // A pattern this short with no other limit would block most of the web.
            if (line.length() < 2 && !only && (flags & EXCEPTION) == 0) {
                domainCount = firstDomain;
                return;
            }
            at = textSize;
            while (textSize + line.length() > text.length) text = Arrays.copyOf(text, text.length * 2);
            for (int i = 0; i < line.length(); i++) {
                char c = line.charAt(i);
                text[textSize++] = (byte) ((flags & MATCH_CASE) == 0 && c >= 'A' && c <= 'Z' ? c + 32 : c);
            }
        }

        if (count == token.length) {
            token = Arrays.copyOf(token, count * 2);
            pattern = Arrays.copyOf(pattern, count * 2);
            limits = Arrays.copyOf(limits, count * 2);
            shape = Arrays.copyOf(shape, count * 2);
            size = Arrays.copyOf(size, count * 2);
        }
        if (domainCount > firstDomain) {
            Arrays.sort(domains, firstDomain, domainCount);
            if (limitTotal == limitFirst.length) {
                limitFirst = Arrays.copyOf(limitFirst, limitTotal * 2);
                limitCount = Arrays.copyOf(limitCount, limitTotal * 2);
            }
            limitFirst[limitTotal] = firstDomain;
            limitCount[limitTotal] = only ? domainCount - firstDomain : firstDomain - domainCount;
            limits[count] = limitTotal++;
        }
        pattern[count] = at;
        shape[count] = flags << 16 | regex;
        size[count++] = types << 16 | line.length();
    }

    /** Files each rule under its rarest word, so that a lookup touches few candidates. */
    private void build() {
        int[] frequency = new int[1 << 18]; // words that share a counter only make a choice worse
        for (int r = 0; r < count; r++) {
            int end = pattern[r] + (size[r] & 0xffff);
            for (int i = pattern[r]; i < end; ) {
                if (!isTokenByte(text[i])) { i++; continue; }
                int start = i;
                while (i < end && isTokenByte(text[i])) i++;
                frequency[hashToken(text, start, i) & (frequency.length - 1)]++;
            }
        }
        int[] sizes = new int[2], open = new int[2];
        for (int r = 0; r < count; r++) {
            token[r] = bestToken(r, frequency);
            int which = isException(r) ? 1 : 0;
            sizes[which]++;
            if (token[r] == 0) open[which]++;
        }
        block = new Index();
        allow = new Index();
        block.end = allow.begin = sizes[0];
        allow.end = count;
        int[] nextOpen = {0, sizes[0]};
        for (int which = 0; which < 2; which++) {
            Index index = which == 0 ? block : allow;
            int slots = Integer.highestOneBit((sizes[which] - open[which]) * 3 / 2 + 1) * 2;
            index.slotToken = new int[slots];
            index.slotFirst = new int[slots];
            for (int r = 0; r < count; r++) {
                if (token[r] == 0 || isException(r) != (which == 1)) continue;
                int slot = index.find(token[r]);
                index.slotToken[slot] = token[r];
                index.slotFirst[slot]++; // a count at first
            }
            int at = index.tokensBegin = index.begin + open[which];
            for (int i = 0; i < slots; i++) index.slotFirst[i] = at += index.slotFirst[i]; // now the end of its rules
        }
        int[] to = new int[count];
        for (int r = 0; r < count; r++) {
            int which = isException(r) ? 1 : 0;
            Index index = which == 0 ? block : allow;
            to[r] = token[r] == 0 ? nextOpen[which]++ : --index.slotFirst[index.find(token[r])];
        }
        token = moved(token, to);
        pattern = moved(pattern, to);
        limits = moved(limits, to);
        shape = moved(shape, to);
        size = moved(size, to);
        text = Arrays.copyOf(text, textSize);
        domains = Arrays.copyOf(domains, domainCount);
        for (Hiding h : new Hiding[]{hiding, unhiding}) {
            h.keys = Arrays.copyOf(h.keys, h.count);
            Arrays.sort(h.keys);
        }
    }

    private static int[] moved(int[] from, int[] to) {
        int[] out = new int[to.length];
        for (int i = 0; i < to.length; i++) out[to[i]] = from[i];
        return out;
    }

    private boolean isException(int rule) { return (shape[rule] >> 16 & EXCEPTION) != 0; }

    private int bestToken(int rule, int[] frequency) {
        int flags = shape[rule] >> 16, begin = pattern[rule], end = begin + (size[rule] & 0xffff), best = 0, bestCount = Integer.MAX_VALUE;
        for (int i = begin; i < end; ) {
            if (!isTokenByte(text[i])) { i++; continue; }
            int start = i;
            while (i < end && isTokenByte(text[i])) i++;
            // The URL's word must equal this one, so both of its edges have to be fixed by the pattern.
            boolean left = start > begin ? text[start - 1] != '*' : (flags & (HOST | START)) != 0;
            boolean right = i < end ? text[i] != '*' : (flags & END) != 0;
            if (!left || !right) continue;
            int t = hashToken(text, start, i), n = frequency[t & (frequency.length - 1)];
            if (n < bestCount) {
                best = t;
                bestCount = n;
            }
        }
        return best;
    }

    private static final class Request {
        String url, sourceHost;
        byte[] exact, lower;
        int hostBegin, hostEnd, types, third = -1, parents = -1;
        long[] parentHashes; // the source host and its parents, the shortest first
    }

    /**
     * Whether to block {@code url}, asked for by a page on {@code sourceHost}. {@code types} may name
     * several kinds, because Android does not always say what a request is for.
     */
    boolean shouldBlock(String url, String sourceHost, int types) {
        int scheme = url.indexOf("://");
        if (scheme < 0) return false;
        Request r = new Request();
        r.url = url;
        r.exact = bytes(url);
        r.lower = r.exact.clone();
        for (int i = 0; i < r.lower.length; i++) if (r.lower[i] >= 'A' && r.lower[i] <= 'Z') r.lower[i] += 32;
        r.sourceHost = sourceHost;
        r.types = types;
        r.hostBegin = scheme + 3;
        r.hostEnd = Address.firstOf(url, "/?#", r.hostBegin);
        int at = url.indexOf('@', r.hostBegin);
        if (at >= 0 && at < r.hostEnd) r.hostBegin = at + 1;
        if (!anyMatch(block, r, false)) return false;
        return !anyMatch(allow, r, false) || anyMatch(block, r, true);
    }

    private boolean anyMatch(Index index, Request r, boolean important) {
        byte[] url = r.lower;
        for (int i = 0; i < url.length; ) {
            if (!isTokenByte(url[i])) { i++; continue; }
            int start = i;
            while (i < url.length && isTokenByte(url[i])) i++;
            int t = hashToken(url, start, i), slot = index.find(t);
            if (index.slotToken[slot] == 0) continue;
            for (int rule = index.slotFirst[slot]; rule < index.end && token[rule] == t; rule++)
                if ((!important || (shape[rule] >> 16 & IMPORTANT) != 0) && matches(rule, r)) return true;
        }
        for (int rule = index.begin; rule < index.tokensBegin; rule++)
            if ((!important || (shape[rule] >> 16 & IMPORTANT) != 0) && matches(rule, r)) return true;
        return false;
    }

    private boolean matches(int rule, Request r) {
        if ((size[rule] >>> 16 & r.types) == 0) return false;
        int flags = shape[rule] >> 16, regex = shape[rule] & 0xffff, limit = limits[rule];
        // Rules without a word are tried on every URL, and most of them are for a few sites only.
        if (limit != 0 && token[rule] == 0 && !inDomains(limit, r)) return false;
        if (regex != 0) {
            if (indexOf(r.lower, regexTexts.get(regex), 0, regexTexts.get(regex).length, 0) < 0) return false;
        } else {
            byte[] url = (flags & MATCH_CASE) != 0 ? r.exact : r.lower;
            int begin = pattern[rule], end = begin + (size[rule] & 0xffff);
            boolean toEnd = (flags & END) != 0, found = false;
            if ((flags & START) != 0) {
                found = matchHere(begin, end, url, 0, toEnd);
            } else if ((flags & HOST) != 0) {
                for (int at = r.hostBegin; at < r.hostEnd && !found; at++)
                    if (at == r.hostBegin || url[at - 1] == '.') found = matchHere(begin, end, url, at, toEnd);
            } else if (begin == end) {
                found = true;
            } else if (!toEnd && isPlain(begin, end)) {
                found = indexOf(url, text, begin, end, 0) >= 0;
            } else {
                byte first = text[begin];
                for (int at = 0; at < url.length && !found; at++)
                    if (first == '^' || first == '*' || first == url[at]) found = matchHere(begin, end, url, at, toEnd);
            }
            if (!found) return false;
        }
        if (limit != 0 && token[rule] != 0 && !inDomains(limit, r)) return false;
        if ((flags & (THIRD | FIRST)) != 0) {
            if (r.third < 0) {
                String host = new String(r.lower, r.hostBegin, r.hostEnd - r.hostBegin, StandardCharsets.ISO_8859_1);
                if (!host.startsWith("[") && host.indexOf(':') >= 0) host = host.substring(0, host.indexOf(':'));
                r.third = suffixes.registrableDomain(host).equals(suffixes.registrableDomain(r.sourceHost)) ? 0 : 1;
            }
            if (((flags & THIRD) != 0) != (r.third == 1)) return false;
        }
        return regex == 0 || r.url.length() <= 2048 && regexes.get(regex).matcher(r.url).find();
    }

    private boolean inDomains(int limit, Request r) {
        if (r.parents < 0) {
            r.parents = 0;
            r.parentHashes = new long[64];
            long h = DOMAIN_SEED;
            String host = r.sourceHost;
            for (int i = host.length(); i-- > 0; ) {
                h = domainStep(h, host.charAt(i));
                if ((i == 0 || host.charAt(i - 1) == '.') && r.parents < 64) r.parentHashes[r.parents++] = h;
            }
        }
        // The most specific entry wins: domain=example.com|~shop.example.com
        int first = limitFirst[limit], n = Math.abs(limitCount[limit]);
        for (int i = r.parents; i-- > 0; ) {
            long key = r.parentHashes[i] << 1;
            if (Arrays.binarySearch(domains, first, first + n, key) >= 0) return true;
            if (Arrays.binarySearch(domains, first, first + n, key | 1) >= 0) return false;
        }
        return limitCount[limit] < 0;
    }

    /** Matches the pattern at exactly url[t...]. '*' spans anything, '^' is one separator or the end. */
    private boolean matchHere(int i, int end, byte[] url, int t, boolean toEnd) {
        int star = -1, mark = 0;
        for (; ; ) {
            if (i == end) {
                if (!toEnd || t == url.length) return true;
            } else if (text[i] == '*') {
                star = ++i;
                mark = t;
                continue;
            } else if (t < url.length) {
                if (text[i] == '^' ? isSeparator(url[t]) : text[i] == url[t]) {
                    i++;
                    t++;
                    continue;
                }
            } else if (text[i] == '^') {
                i++;
                continue;
            }
            if (star < 0 || mark >= url.length) return false;
            i = star;
            t = ++mark;
        }
    }

    private boolean isPlain(int begin, int end) {
        for (int i = begin; i < end; i++) if (text[i] == '*' || text[i] == '^') return false;
        return true;
    }

    /** Selectors to hide on {@code host}, ready for a style sheet. */
    List<String> hiddenSelectors(String host) {
        List<String> shown = new ArrayList<>(), found = new ArrayList<>(), out = new ArrayList<>();
        unhiding.each(host, shown);
        hiding.each(host, found);
        for (String s : found) if (!shown.contains(s)) out.add(new String(bytes(s), StandardCharsets.UTF_8));
        return out;
    }

    /**
     * The longest text that every match of the expression contains, in lowercase, or "". Searching for
     * it first spares almost every URL the expression itself, which is a hundred times slower.
     */
    static String requiredText(String e) {
        String best = "";
        StringBuilder run = new StringBuilder();
        int depth = 0;
        for (int i = 0; i <= e.length(); i++) {
            char c = i < e.length() ? e.charAt(i) : '.'; // the end of the expression ends a run too
            boolean ends = false;
            if (c == '\\') {
                if (++i == e.length()) return "";
                c = e.charAt(i);
                if (c == 'x' || c == 'u' || c == 'c') return ""; // codes of characters
                if (isAlnum(c)) ends = true;
                else if (depth == 0) run.append(c);
            } else if (c == '[') {
                ends = true;
                for (i++; i < e.length() && e.charAt(i) != ']'; i++) if (e.charAt(i) == '\\') i++;
            } else if (c == '(') {
                ends = true;
                depth++;
            } else if (c == ')') {
                depth--;
            } else if (depth > 0 && i < e.length()) {
                continue; // may be optional or one of several
            } else if (c == '|') {
                return "";
            } else if (c == '?' || c == '*' || c == '{') { // the character before may be missing
                if (run.length() > 0) run.setLength(run.length() - 1);
                ends = true;
                if (c == '{') {
                    int close = e.indexOf('}', i);
                    i = close < 0 ? e.length() - 1 : close;
                }
            } else if (c == '+' || c == '^' || c == '$' || c == '.' || c > 127) {
                ends = true;
            } else {
                run.append(c);
            }
            if (ends) {
                if (run.length() > best.length()) best = run.toString();
                run.setLength(0);
            }
        }
        return lower(best);
    }

    private static byte[] bytes(String s) { return s.getBytes(StandardCharsets.ISO_8859_1); }
    private static String lower(String s) { return s.toLowerCase(Locale.ROOT); }
    private static boolean isAlnum(int c) { return c >= '0' && c <= '9' || c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z'; }
    private static boolean isTokenByte(byte c) { return isAlnum(c) || c == '%'; }
    private static boolean isSeparator(byte c) { return !isAlnum(c) && c != '_' && c != '-' && c != '.' && c != '%'; }

    private static int hashToken(byte[] s, int begin, int end) {
        int h = 0x811c9dc5;
        for (int i = begin; i < end; i++) h = (h ^ (s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i])) * 16777619;
        return h != 0 ? h : 1;
    }

    // Domains are hashed from their end, so that one pass over a host yields the hash of each parent.
    private static final long DOMAIN_SEED = 0xcbf29ce484222325L;
    private static long domainStep(long h, char c) { return (h ^ (c >= 'A' && c <= 'Z' ? c + 32 : c)) * 1099511628211L; }
    private static long hashDomain(String s) {
        long h = DOMAIN_SEED;
        for (int i = s.length(); i-- > 0; ) h = domainStep(h, s.charAt(i));
        return h;
    }

    private static int indexOf(byte[] in, byte[] what, int begin, int end, int from) {
        if (begin == end) return 0;
        byte first = what[begin];
        outer:
        for (int i = from; i <= in.length - (end - begin); i++) {
            if (in[i] != first) continue;
            for (int k = 1; k < end - begin; k++) if (in[i + k] != what[begin + k]) continue outer;
            return i;
        }
        return -1;
    }
}
