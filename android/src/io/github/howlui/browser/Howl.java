package io.github.howlui.browser;

import android.app.Application;
import android.webkit.WebView;
import java.io.File;

public final class Howl extends Application {
    static final String REPOSITORY = "https://github.com/howl-ui/howl-browser";
    private static final String PRIVATE = "private";

    @Override public void onCreate() {
        super.onCreate();
        // Before the first WebView: private tabs live in their own process, with cookies, storage and
        // cache in a folder of their own.
        if (isPrivate()) {
            forgetPrivate();
            WebView.setDataDirectorySuffix(PRIVATE);
        }
        Blocker.start(this);
    }

    static boolean isPrivate() { return getProcessName().endsWith(":" + PRIVATE); }

    /** Deletes everything that sites left behind in private tabs. */
    void forgetPrivate() {
        for (File parent : new File[]{getDataDir(), getCacheDir()}) {
            File[] files = parent.listFiles();
            if (files == null) continue;
            for (File f : files) if (f.isDirectory() && f.getName().toLowerCase(java.util.Locale.ROOT).endsWith("_" + PRIVATE)) delete(f);
        }
    }

    static void delete(File file) {
        File[] inside = file.listFiles();
        if (inside != null) for (File f : inside) delete(f);
        file.delete();
    }
}
