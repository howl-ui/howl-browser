# Third-party components

| Component | License | How it is used |
| --- | --- | --- |
| Prospect Browser | MIT, see [LICENSE](LICENSE) | Howl is a changed copy of it, published with its author's OK |
| [Microsoft.Web.WebView2 SDK](https://www.nuget.org/packages/Microsoft.Web.WebView2) | BSD-style, see package | Linked statically (loader) |
| [SQLite](https://sqlite.org) | Public domain | Compiled in |
| [nlohmann/json](https://github.com/nlohmann/json) | MIT | Compiled in |
| [libsodium 1.0.22](https://libsodium.org) | ISC | Compiled in from source. All cryptography of the password vault |
| [EFF large word list](https://www.eff.org/dice) | CC BY 3.0 US | Bundled unmodified, for passphrases |
| [EasyList and EasyPrivacy](https://easylist.to) | GPL-3.0 or CC BY-SA 3.0 | Bundled unmodified, used under CC BY-SA 3.0 |
| [Public Suffix List](https://publicsuffix.org) | MPL 2.0 | Bundled unmodified |
| Logos of DuckDuckGo, Brave, Startpage, Google and Bing | Trademarks of their owners | Shown next to the engine they stand for |
| [doctest](https://github.com/doctest/doctest) | MIT | Tests only |
| [TypeScript](https://www.typescriptlang.org) | Apache 2.0 | Build only |

## Why these were added for the password vault

- **libsodium** instead of the Windows crypto API, because Windows has neither Argon2id nor XChaCha20-Poly1305. Built from the release archive, pinned by SHA-256 in `cmake/dependencies.cmake`. Its minisign signature was checked against the key published by the project before pinning. Version 1.0.22 on purpose: 1.0.23 was three days old at the time and adds nothing used here.
- **EFF word list**, because a passphrase is only as strong as its list is long and well known. 7,776 words, about 12.9 bits each.
- **C++/WinRT** and the Windows Hello API come with the Windows SDK, so nothing is downloaded for them.
