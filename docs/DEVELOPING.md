# How Howl is built

Howl is made from **Prospect Browser**: the browser underneath is Prospect's, the look is Howl's. The measurements and checks described below were done for Prospect.

Another app called Howl exists, so everything technical is named `HowlBrowser`: the executable, the data folder, the mutex, registry keys and the AppUserModelID. The UI says "Howl". The Start menu says "Howl Browser".

## Build

You need Windows 11, Visual Studio 2022 or later with "Desktop development with C++" (including its CMake tools), Node.js 20 or later, and an internet connection the first time.

```powershell
.\build.cmd
```

This downloads the pinned dependencies, compiles the UI and the browser, runs the unit tests and leaves two files in `build\release`:

| File | What it is |
| --- | --- |
| `HowlBrowser.exe` | The browser. One file, runs from anywhere. |
| `HowlBrowserSetup.exe` | The installer. Per user, no administrator rights. `/S` installs silently, `/D=C:\folder` (last) picks a folder. |

`.\build.cmd debug` builds with assertions and DevTools for the UI itself.

End-to-end tests start the real browser with a throwaway profile. Windows pop up while they run (about 12 minutes). One test uses the clipboard for a minute and puts text back afterwards; another asks Have I Been Pwned about the password "password":

```powershell
.\build.cmd testing
node tests\e2e\run.mjs
```

`testing` is the release build plus one thing: it lets the tests connect to the engine. Do not hand that one out.

To finish sooner, run the parts `1/4` to `4/4` in four terminals, and `"30 tabs"`, `"bookmarks come"` and `"start page"` afterwards, one at a time: `node tests\e2e\run.mjs build\testing\HowlBrowser.exe 1/4`.

### Publishing a version

Raise the version in `CMakeLists.txt`, build, and publish a GitHub release whose tag is `v` and that version, such as `v1.2.3`, with `HowlBrowser.exe` and `HowlBrowserSetup.exe` attached under exactly these names. Browsers in use find it within a day and ask, once for each version, whether to update (`src/core/update.cpp`, `App::CheckForUpdate`). Drafts and pre-releases are not offered.

### Command line

`HowlBrowser.exe [--private] [--new-window] [--data-dir=<folder>] [address or file ...]`. A second start hands its arguments to the running browser. `--data-dir` gives a fully separate profile and instance. `--ask-default` asks about the default browser there too, which tests use.

## Architecture

```
main window (HWND)
 ├─ DirectComposition visual   UI view: tabs, toolbar, internal pages     index.html
 ├─ page views                 one windowed WebView2 controller per tab
 └─ overlay window             overlay view: menus, dropdown, dialogs     overlay.html
```

- **The UI view fills the whole window, behind the page.** Native code places the active page below the toolbars. The new tab page, settings, history, bookmarks, errors, certificate warnings and crash pages are drawn by the UI view while the tab's own view is hidden. Sites therefore never share a document with internal pages, and a new tab opens without creating a view.
- **UI and overlay use visual hosting**, so the main window receives all mouse input for them. That is what makes the caption, resize borders, double-click maximize and the snap flyout native: `WM_NCHITTEST` is answered from rectangles the UI reports. Pages use ordinary windowed hosting, which gives them native touch, scrolling and drag and drop.
- **The overlay is a child window above the page**, sized and clipped to the open menu or dialog. The document inside always lays out in window coordinates; the visual is shifted so the right part shows. When idle it is parked off-screen, not hidden, because a hidden view stops drawing.
- **Messages** are JSON, typed in `ui/src/protocol.ts` and handled in `src/app/window_messages.cpp`. Only the two UI views register a message handler, and it also checks the sender's origin. Page views have web messages and host objects switched off.
- **UI files are embedded** in the executable and served to the two UI views under `https://howl.invalid/`, a name that cannot resolve. Their Content-Security-Policy forbids network access, inline script and, through Trusted Types, any HTML from strings.
- **All tabs share one environment and one profile.** Private windows use a second, InPrivate profile of the same environment. The UI has its own InPrivate profile.

| Path | Contents |
| --- | --- |
| `src/core` | No windows, no engine: address parsing, Public Suffix List, filter engine, SQLite storage, session, settings, vault, password tools |
| `src/app` | `App` (process, profile, windows), `BrowserWindow`, `Tab`, `UiView`, `Downloads`, `Passwords`, `PageAgent` |
| `src/setup` | Installer and uninstaller |
| `ui` | TypeScript and CSS. `ui.ts` is the main document, `overlay.ts` the overlay |
| `resources/art` | The logo in two sizes, and the logos of the search engines |
| `docs` | This file and the pictures in the README |
| `resources/lists` | Bundled EasyList, EasyPrivacy and Public Suffix List |
| `tests` | Unit tests; `tests/e2e` drives the browser over the DevTools protocol |

### Speed

What keeps it quick, so that it stays that way:

- **The engine starts first.** It takes about 0.4 s to come up and only begins with the first view, so `App::Run` asks for that view as soon as a bare window exists. The overlay view follows once the toolbars are up.
- **Requests.** Every request of a page passes through `FilterEngine::ShouldBlock`, on 116,000 rules. Regular expressions run only on URLs that contain the text they need. With blocking off, the engine does not ask at all.
- **State.** Tabs that have not changed go to the UI as a bare id, at most once per frame.
- **Pages.** The form detection remembers custom elements instead of walking the page after every change.

Measured on an i7-10700K against the version before (medians): a restored page appears after 0.66 s instead of 0.73 s; a page with 300 ads and 300 images loads in 354 ms instead of 386 ms; an ordinary request costs the filter about 3 µs instead of 24 µs; the app's own process uses 14 MB instead of 45 MB. The rest of the memory, about 225 MB with one empty tab, belongs to the engine.

### Data

Everything is in `%LOCALAPPDATA%\HowlBrowser`: `settings.json`, `profile.db` (SQLite: history, bookmarks, session, downloads, site choices, icons), `vault.db` (the encrypted logins), `home-picture` (the picture of the start page), `lists` (updated filter lists) and `WebView` (the engine's cookies, cache and storage). A damaged `settings.json` or `profile.db` is renamed to `.bad` and replaced.

**Bookmarks of other browsers** are found by `src/app/bookmark_import.cpp` and read by `src/core/bookmark_file.cpp`. When the user presses Import, Howl looks up which of the files exist, and the names of the profiles if a browser has several. Only the chosen browser's bookmarks are opened. They are never written to. Firefox locks its database, so a copy is read in the folder `import`, which is deleted right after: it holds that browser's history too. Importing twice adds nothing twice.

## Choices made where the brief was open

- **The default browser** is asked about after installing and at every start, until Howl is the one. Windows lets no program change it, so "yes" opens the right page of its settings. A copy that was never installed registers itself at that point.
- **Addresses** without a scheme try https first and fall back to http once if nothing answers. A dotted name counts as an address only if its ending is on the Public Suffix List, or it has a port or a slash.
- **Popups** opened by a click become tabs next to their opener and keep `window.opener`. Ctrl+click and middle click open in the background.
- **Closing the last tab** closes the window. Closing the last window ends the browser and saves that window for next time.
- **Restored tabs** load when first shown, except the active one.
- **After a crash** the session always returns, even if startup is set to a new tab.
- **Certificate exceptions** last until the browser closes and are separate for private windows. Revoked certificates cannot be accepted.
- **Permission prompts** do not take the keyboard focus, so a site cannot catch a key press meant for something else.
- **Zoom** is remembered per site.
- **Pages without a background** get a white canvas once their text turns out to be dark; until then the area stays dark. This avoids white flashes without inverting anything.
- **SmartScreen is off** by default because it sends visited addresses to Microsoft. It can be turned on in Settings.
- **The engine's own password saving and form filling** are always off. The vault replaces the first; there is no replacement for the second.
- **The look** comes from the logo, a pencil drawing: greys on near-black, and a search box whose outline is drawn like a pencil line (`ui/src/sketch.ts`). The colours are at the top of `ui/static/base.css`; `src/setup/native_theme.h` repeats them for the native windows.
- **The start page** is just the logo and the search box. Right-click it, or use "This page" in the menu, to pin sites to it.
- **The installer is part of this repository** (about 400 lines), so no installer toolkit is needed.

## Passwords

Logins are kept in an encrypted vault, opened with a master password or Windows Hello. **A forgotten master password means a lost vault: there is no recovery.** How it works, what it protects against and where it stops is in [SECURITY.md](../SECURITY.md). In particular, it cannot protect against malware that runs as you while the vault is unlocked. It has not been audited.

- The key button in the address bar, or Ctrl+Shift+L, fills a login. Nothing is ever filled by itself, and nothing is submitted.
- Logins belong to one exact address. Each can be allowed on sibling subdomains separately.
- The vault locks after 10 idle minutes, when Windows locks or sleeps, on exit, and with the lock button. Idle means no input to Howl, whatever happens in other programs.
- "Clear browsing data" leaves the vault alone. The uninstaller deletes it only if asked to.
- If `vault.db` is damaged beyond opening, close Howl and move the file away. The next start offers a new vault.

## Network activity

Howl itself connects to `easylist.to` every four days and to `api.github.com` once a day, to look for a new version. Both can be turned off. A new version is only downloaded, from `github.com`, after a yes. If the breach check is turned on and started by hand, it also asks `api.pwnedpasswords.com`, sending five characters of each password's SHA-1 hash. Out of the box the WebView2 engine also contacts Microsoft's configuration and SmartScreen servers. Howl starts it with `--disable-background-networking`, `--disable-domain-reliability` and `--disable-features=msSmartScreenProtection`. With these, a network log (`--log-net-log`, runtime 150) shows no requests at all on an idle new tab page, and only the site's own requests with a page open.

Microsoft does not guarantee browser flags across runtime versions, and Windows' own "Diagnostic data" setting still governs what WebView2 reports as part of Windows.

## Known limits

- **Back and forward history of a tab** is not restored after a restart, a reopen or a duplicate. WebView2 has no way to save it.
- **Element hiding** applies only rules written for a specific site. The roughly 13,600 generic hiding rules in EasyList are skipped for speed, so an empty ad frame can remain. Rules with `csp`, `redirect`, `rewrite` and similar options are skipped too.
- **Background networking is off** in the engine, which also stops its component updates, such as certificate revocation sets and the Widevine module some streaming sites need.
- **Shortcuts win over pages.** Sites that bind keys like Ctrl+F or Ctrl+K themselves do not receive them.
- **Unsaved changes** are asked about when a tab is closed, not when a whole window is closed.
- **HSTS sites** with certificate errors can be bypassed like others; WebView2 does not say which sites use HSTS.
- **`view-source:`** tabs show the plain address in the address bar.
- **Files and links cannot be dropped** on the tab strip or toolbar. Dropping on pages works.
- **No** extensions, sync or tab tear-off.
- **The executables are not signed**, so Windows may warn when the installer is downloaded and run.

## Not verified

- Moving between monitors with different scaling. The code handles `WM_DPICHANGED`, but there was only one display to test on.
- Completing a sign-in through an OAuth popup. The flow was followed to Google's sign-in form, with the opener link intact.
- Windows Hello for the vault. The test computer has no Hello set up, so only the code around it was tested.
- Real camera, microphone and location input. Prompts and remembered choices were tested, without devices.
- Touch, pen, screen readers and high-contrast mode.
- A PC without the WebView2 Runtime, and Arm64.
- White flashes were checked by sampling the screen about 20 times a second, so a single-frame flash could have been missed.
