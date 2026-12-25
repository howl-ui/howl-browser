package io.github.howlui.browser;

import android.content.ContentValues;
import android.content.Context;
import android.content.SharedPreferences;
import android.database.Cursor;
import android.database.sqlite.SQLiteDatabase;
import android.database.sqlite.SQLiteOpenHelper;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/** Settings, history and bookmarks. They stay on the phone. */
final class Store extends SQLiteOpenHelper {
    static final class Page {
        final String url, title;
        final long time;
        Page(String url, String title, long time) {
            this.url = url;
            this.title = title;
            this.time = time;
        }
    }

    static final class Engine {
        final String id, name, url;
        final int logo;
        Engine(String id, String name, String url, int logo) {
            this.id = id;
            this.name = name;
            this.url = url;
            this.logo = logo;
        }
    }

    static final Engine[] ENGINES = {
            new Engine("duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q=%s", R.drawable.duckduckgo),
            new Engine("brave", "Brave Search", "https://search.brave.com/search?q=%s", R.drawable.brave),
            new Engine("startpage", "Startpage", "https://www.startpage.com/sp/search?query=%s", R.drawable.startpage),
            new Engine("google", "Google", "https://www.google.com/search?q=%s", R.drawable.google),
            new Engine("bing", "Bing", "https://www.bing.com/search?q=%s", R.drawable.bing),
            new Engine("ecosia", "Ecosia", "https://www.ecosia.org/search?q=%s", 0),
            new Engine("kagi", "Kagi", "https://kagi.com/search?q=%s", 0)};

    final SharedPreferences settings;

    Store(Context context) {
        super(context, "howl.db", null, 1);
        settings = context.getSharedPreferences("settings", Context.MODE_PRIVATE);
        setWriteAheadLoggingEnabled(true); // the private process reads the bookmarks too
    }

    @Override public void onCreate(SQLiteDatabase db) {
        db.execSQL("CREATE TABLE history (url TEXT PRIMARY KEY, title TEXT NOT NULL, visits INTEGER NOT NULL, time INTEGER NOT NULL)");
        db.execSQL("CREATE INDEX history_time ON history (time)");
        db.execSQL("CREATE TABLE bookmarks (url TEXT PRIMARY KEY, title TEXT NOT NULL, time INTEGER NOT NULL)");
    }

    @Override public void onUpgrade(SQLiteDatabase db, int from, int to) {}

    // ---- Settings

    boolean on(String name, boolean standard) { return settings.getBoolean(name, standard); }
    void set(String name, boolean on) { settings.edit().putBoolean(name, on).apply(); }

    Engine engine() {
        String id = settings.getString("engine", "duckduckgo");
        for (Engine e : ENGINES) if (e.id.equals(id)) return e;
        String url = settings.getString("customEngine", "");
        return isTemplate(url) ? new Engine("custom", Address.hostOf(url), url, 0) : ENGINES[0];
    }

    static boolean isTemplate(String url) {
        return (url.startsWith("https://") || url.startsWith("http://")) && url.contains("%s") && !Address.hostOf(url).isEmpty();
    }

    Set<String> unblockedSites() { return new HashSet<>(settings.getStringSet("unblocked", new HashSet<>())); }
    void setBlocking(String site, boolean on) {
        Set<String> sites = unblockedSites();
        if (on) sites.remove(site); else sites.add(site);
        settings.edit().putStringSet("unblocked", sites).apply();
    }

    // ---- History and bookmarks

    void visited(String url, String title) {
        SQLiteDatabase db = getWritableDatabase();
        long now = System.currentTimeMillis();
        db.execSQL("INSERT OR IGNORE INTO history VALUES (?, '', 0, 0)", new Object[]{url});
        db.execSQL("UPDATE history SET visits = visits + 1, time = ?, title = CASE WHEN ? = '' THEN title ELSE ? END WHERE url = ?", new Object[]{now, title, title, url});
    }

    void titled(String url, String title) {
        ContentValues values = new ContentValues();
        values.put("title", title);
        getWritableDatabase().update("history", values, "url = ?", new String[]{url});
    }

    List<Page> history() { return pages("SELECT url, title, time FROM history ORDER BY time DESC LIMIT 500"); }
    List<Page> bookmarks() { return pages("SELECT url, title, time FROM bookmarks ORDER BY time DESC"); }

    /** Bookmarks and visited pages that contain every word. */
    List<Page> suggestions(String typed) {
        StringBuilder where = new StringBuilder();
        List<String> words = new ArrayList<>();
        for (String word : typed.trim().split("\\s+")) {
            if (words.size() == 6) break;
            where.append(where.length() == 0 ? "" : " AND ").append("(url LIKE ?").append(words.size() + 1)
                    .append(" ESCAPE '\\' OR title LIKE ?").append(words.size() + 1).append(" ESCAPE '\\')");
            words.add("%" + word.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_") + "%");
        }
        return pages("SELECT url, max(title), max(time), sum(score) FROM (SELECT url, title, time, 5 AS score FROM bookmarks"
                + " UNION ALL SELECT url, title, time, min(visits, 20) FROM history) WHERE " + where
                + " GROUP BY url ORDER BY sum(score) DESC, max(time) DESC LIMIT 8", words.toArray(new String[0]));
    }

    private List<Page> pages(String query, String... values) {
        List<Page> out = new ArrayList<>();
        try (Cursor c = getReadableDatabase().rawQuery(query, values)) {
            while (c.moveToNext()) out.add(new Page(c.getString(0), c.getString(1).isEmpty() ? c.getString(0) : c.getString(1), c.getLong(2)));
        }
        return out;
    }

    boolean isBookmarked(String url) {
        try (Cursor c = getReadableDatabase().rawQuery("SELECT 1 FROM bookmarks WHERE url = ?", new String[]{url})) {
            return c.moveToNext();
        }
    }

    void bookmark(String url, String title) {
        ContentValues values = new ContentValues();
        values.put("url", url);
        values.put("title", title);
        values.put("time", System.currentTimeMillis());
        getWritableDatabase().replace("bookmarks", null, values);
    }

    void removeBookmark(String url) { getWritableDatabase().delete("bookmarks", "url = ?", new String[]{url}); }
    void forget(String url) { getWritableDatabase().delete("history", "url = ?", new String[]{url}); }

    void forgetHistory() {
        getWritableDatabase().delete("history", null, null);
        getWritableDatabase().execSQL("VACUUM"); // so that the addresses are gone from the file too
    }
}
