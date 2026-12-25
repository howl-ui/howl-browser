# Security of the password vault

This describes what the vault does, how, and where it stops. It was written along with the code and tested as described at the end. **It has not been audited** by anyone else.

## Threat model

Meant to protect against:

| Threat | How |
| --- | --- |
| A stolen disk, or a copy of the vault file | Everything about an entry is encrypted. The key depends on the master password through Argon2id |
| Someone changing the vault file | Entries, header and the set of entries are authenticated |
| A malicious web page | Pages get no access to the vault, no list, no status. Filling needs the user |
| A phishing domain | Logins match one exact origin, taken from the browser process |
| A compromised page renderer | It can receive at most the login the user chooses for the site it is showing |
| Leaks through logs, clipboard, screenshots, crash dumps | See "Leaks" |

**Out of scope:** malware running as the same user while the vault is unlocked. It can read this process's memory, watch the keyboard, and imitate the browser. The same goes for an administrator and for a changed copy of Howl. No password manager on a normal desktop can prevent this.

## Vault file

`%LOCALAPPDATA%\HowlBrowser\vault.db`, an SQLite database of its own. Cryptography is libsodium 1.0.22, without home-made primitives.

**Header** (one row)

| Field | Contents |
| --- | --- |
| `vault_id` | 16 random bytes |
| `kdf`, `ops`, `memory`, `salt` | `argon2id13`, passes, bytes, 16 random bytes |
| `nonce`, `wrapped_key` | The vault key, sealed under the key derived from the master password |
| `manifest` | Keyed BLAKE2b over the vault ID and every entry |
| `hello_challenge`, `hello_nonce`, `hello_wrapped_key` | The vault key once more, sealed under a Windows Hello secret, or empty |

**Entry**: a random 16-byte ID, a random 24-byte nonce, and one sealed block with URL, title, user name, password, notes, times and flags, padded to a multiple of 128 bytes. Visible without the key: how many entries there are, and their size in steps of 128 bytes.

Sealing is XChaCha20-Poly1305 with a fresh random nonce each time. Bound as associated data:

- for the wrapped key: purpose, schema version, vault ID, KDF name, passes, memory and salt;
- for an entry: purpose, schema version, vault ID and entry ID, so entries cannot be swapped, renamed or moved between vaults;
- for the Hello wrap: purpose, schema version, vault ID and challenge.

If an entry is damaged, or the manifest shows that one is missing or was put back in an older version, the vault opens read-only and says so.

Writes are SQLite transactions with full synchronisation. Before a schema change the file is copied to `vault.db.v<version>.bak`. Changing the password or the key deletes these copies, since the old password would open them.

## Keys

```
master password --Argon2id--> wrapping key --opens--> vault key --+--> entry key
                                                  ^               +--> manifest key
Windows Hello signature --BLAKE2b--> Hello secret +
```

- **The vault key** is 256 random bits. The entry and manifest keys are derived from it with libsodium's KDF.
- **Argon2id** is measured at setup to take about one second on this computer. Memory grows first, up to 512 MiB or an eighth of the RAM. It never goes below 64 MiB and 3 passes. When opening a file, settings below that floor, above 1 GiB or above 32 passes are refused before any password is asked for.
- **Changing the master password** seals the same vault key again. Replacing the vault key encrypts every entry again, in one transaction.
- **There is no recovery** and no back door. The setup dialog says so.
- **Master passwords** need 12 characters and must pass a rough check for obvious choices. They are normalised (NFC), so the same characters typed on another keyboard work.
- **Wrong attempts** have to wait from the third one on, up to a minute. This slows down someone at this keyboard until the browser restarts. It does nothing for a copied file; only Argon2id and the password count there.

### Windows Hello

Optional. Windows creates an RSA key for this vault, in the TPM where there is one, and uses it only after a face, fingerprint or PIN, each time. Its signature over a stored random challenge is hashed into the secret that opens the second wrap. The vault file alone, or the vault file with the user's DPAPI keys, is not enough. The signature has to be PKCS #1 v1.5, which always comes out the same; this is checked at setup. The master password always works.

Other programs of the same user can ask Windows for the same signature, but Windows asks for the gesture then too.

## Pages

**Isolated world.** The form detection script (`ui/src/agent.ts`) does not run in the page's JavaScript world, where a page could replace the functions it uses. `Page.addScriptToEvaluateOnNewDocument` with a `worldName` puts it into an isolated world of every document. Frames of other sites run in other processes; `Target.setAutoAttach` makes them separate DevTools sessions, which get the same script. `Runtime.enable` is not used, since pages can detect it. The price is that each document has to be joined by hand after it loads, using the `executionContextId` parameter of `Runtime.addBinding`, which is marked as deprecated. If a future runtime drops it, detection and filling stop working. Nothing falls back to the page's world.

**Hints.** Messages from the script only make a button appear or a question be asked. The origin comes from `ICoreWebView2::get_Source`, never from a message.

**Filling** happens only after a choice in the overlay, or Ctrl+Shift+L when exactly one login matches. It requires:

1. the same scheme, host and port as the login. With "other subdomains" on for that login, the same registrable domain by the Public Suffix List; `github.io`, `co.uk`, IP addresses and unknown endings never count as one;
2. no certificate error, even an accepted one;
3. the top document, or a frame that shares its origin and process;
4. a visible, enabled, writable field that is not covered by something else.

The origin is checked again right before sending. The call goes to the DevTools object of that one document. After a navigation the object no longer exists, in any process, so the call fails. The script checks origin and fields once more, and again between user name and password, because page code runs in between. A step that asks only for a user name gets only that. Nothing is submitted.

**Saving** is offered after a real click, key press or submit, when the page no longer shows a password field. Private windows never offer it, and their script does not report what is typed.

## Leaks

- **Master password:** typed into a native window, never a web view.
- **Memory:** keys, passwords and notes live in `sodium_malloc` memory: guard pages, locked against paging where possible, wiped on release, registered for exclusion from Windows Error Reporting. Pages with keys are unreadable except while in use.
- **Manager:** lists never contain passwords or notes. Showing one sends that one, hides it after 30 seconds, and keeps the window out of screenshots and recordings meanwhile.
- **Clipboard:** copies are marked to stay out of the clipboard history and the cloud clipboard. After 30 seconds, or on lock, the clipboard is cleared if nothing else was copied since.
- **Messages:** secrets cross between processes as hexadecimal and are cut out before the message is parsed. They are never logged, and error texts never quote input.
- **Engine:** its own password saving and form filling are always off.

## Known limits

- **JavaScript strings cannot be wiped.** A password shown, typed or generated in the manager, or filled into a page, stays in that process's memory until the engine reuses it.
- **WebView2's client library** keeps copies of messages in this process. In the tests a full memory dump of the browser, taken after locking, still contained a filled password in hexadecimal form. Ordinary crash dumps did not contain any. Be careful with full dumps.
- **User names, titles and addresses** are in ordinary memory while unlocked, and are only overwritten on a best-effort basis.
- **The page has the password** once it is filled, along with every script it includes.
- **Going back in time:** someone who can write to the disk can replace the whole vault with an older copy of itself. This is not noticed.
- **Old copies** of the vault, in backups or shadow copies, open with the password and key of their time. Deleted data may survive on an SSD.
- **A compromised renderer** can lie about what a page looks like, and about a same-process frame's origin. It then receives the chosen login of the site it is showing, as it would anyway.
- **Covered fields:** a cover that ignores the mouse (`pointer-events: none`) is not noticed.
- **"Never for this site"** and the addresses of ignored sites are in `profile.db`, unencrypted, like the history.
- **HTTP pages:** logins saved for an `http://` address are filled there. The connection protects neither the page nor the password.
- **The weak password check** is a rough filter, not an estimate of strength.
- **Screenshots:** Windows does not stop a camera, and capture exclusion is a request that privileged software can ignore.

## Updates of Howl

Once a day, unless that is turned off, Howl asks GitHub for the newest release. It downloads and installs one only after a click. The download must come over HTTPS from this repository and match the size and SHA-256 that GitHub states for it, or nothing is changed. That protects against damaged or swapped downloads. It does not protect against somebody who takes over the GitHub account: the releases are not signed with a key of their own.

## Tests

`build.cmd` runs the unit tests: wrong password, flipped bytes in every field, swapped, removed and replayed records, records from another vault, truncated and foreign files, weakened and absurd KDF settings, a write cut off halfway, a failed batch, migrations, origin matching, generator, import and export, and a search of a full memory dump for keys and passwords.

`node tests\e2e\run.mjs` runs the real browser: replaced prototypes, elements named after DOM methods, forged messages and events, hidden and covered fields, frames of other sites, navigation between choice and fill, certificate errors, private windows, saving, updating and filling on a plain form, a two-step login and a single-page app. It ends with canary passwords put through every feature, then searched for in the data folder, engine crash dumps and browser crash dumps, in UTF-8, UTF-16 and hexadecimal.

Not tested: Windows Hello with a real gesture, a real session lock or sleep (the messages Windows sends for them were), and real login pages of large sites.
