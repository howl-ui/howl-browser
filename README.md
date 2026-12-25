<p align="center"><img src="resources/art/howl.png" width="160" alt=""></p>
<h1 align="center">Howl</h1>
<p align="center">A quiet, dark web browser for Windows 11, with ad blocking built in.</p>

![Howl's start page: the logo above a search box drawn like a pencil line](docs/screenshots/start.png)

- **Blocks ads and trackers** with EasyList and EasyPrivacy, about 116,000 rules. The shield counts what was blocked and turns blocking off for a single site.
- **No telemetry.** Howl itself contacts easylist.to, to keep the block lists fresh, and GitHub, to look for new versions. You can turn both off.
- **Your search engine, one click away**: DuckDuckGo to begin with, or Brave, Startpage, Google, Bing, Ecosia, Kagi, or an address of your own.
- **A password vault** on your own computer, encrypted with a master password only you know. It fills a login only when you ask it to.
- **Bring your bookmarks along** from Chrome, Edge, Brave, Firefox, Opera, Vivaldi and others, or from a bookmarks file.
- **A start page of your own**: put a picture you like in the corner, and let it snow.
- **Private windows** keep history, cookies and site data in memory only.
- **Small**: one 7 MB program. It runs on the Edge WebView2 engine that Windows 11 already has, so sites work as they do in Edge.

| The menu | Settings |
| --- | --- |
| ![The menu, with search engines at the top](docs/screenshots/menu.png) | ![The settings page](docs/screenshots/settings.png) |

## Install

Download `HowlBrowserSetup.exe` from the [latest release](https://github.com/howl-ui/howl-browser/releases/latest) and run it. It installs for your account only and needs no administrator rights. `HowlBrowser.exe` is the browser alone; it runs from any folder.

The programs are not signed yet, so Windows may warn you the first time.

## Good to know

- Windows 11 only.
- There are no extensions and no sync.
- With one empty tab it uses about 220 MB of memory. Nearly all of that is the engine.
- The password vault has not been audited. [SECURITY.md](SECURITY.md) says what it protects against and where it stops. **A forgotten master password cannot be recovered.**

## Build it yourself

You need Visual Studio 2022 or later with "Desktop development with C++", and Node.js 20 or later.

```powershell
.\build.cmd
```

The browser and its installer end up in `build\release`. [docs/DEVELOPING.md](docs/DEVELOPING.md) explains how it works inside, how to run the tests, and what is known not to work.

## Credits

Howl is made from **Prospect Browser**. The browser underneath is Prospect's; the look is Howl's. Everything else it uses is listed in [THIRD-PARTY.md](THIRD-PARTY.md).

## License

[MIT](LICENSE). The block lists and other bundled parts keep their own licenses, listed in [THIRD-PARTY.md](THIRD-PARTY.md).
