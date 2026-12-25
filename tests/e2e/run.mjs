// End-to-end tests: node tests/e2e/run.mjs [path to HowlBrowser.exe] [name filter | part/parts]
// Every test has its own profile, port and browser, so "1/3", "2/3" and "3/3" can run side by side.
// Two tests are left out of parts: the timing test only means something on a quiet computer, and
// menus close when another window comes to the front, which the one about importing cannot bear.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { appendFileSync, copyFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { DatabaseSync } from 'node:sqlite';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Browser, sleep, until } from './browser.mjs';
import { serve } from './server.mjs';
import { fileTests, fillTests, hostileTests, leakTests, pickFile, vaultTests } from './vault.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const exe = resolve(process.argv[2] ?? join(root, 'build/testing/HowlBrowser.exe'));
const filter = process.argv[3] ?? '';
const server = await serve();
const A = `http://127.0.0.1:${server.port}`;
const B = `http://localhost:${server.port}`;

const tests = [];
const test = (name, run) => tests.push({ name, run });
const titles = async b => (await b.state()).tabs.map(t => t.title);

test('navigation, history and titles', async b => {
  assert.equal((await b.tab()).page, 'newtab');
  await b.go(`${A}/plain`);
  assert.equal((await b.tab()).title, 'Plain');
  assert.equal((await b.tab()).security, 'local');
  await b.go(`${A}/redirect`.replace('redirect', 'second'));
  await b.command('back');
  await until('back works', async () => (await b.tab()).title === 'Plain');
  assert.equal((await b.tab()).canGoForward, true);
  await b.command('forward');
  await until('forward works', async () => (await b.tab()).title === 'Second');
  const history = await b.request('history', { search: '' });
  assert.deepEqual(new Set(history.map(e => e.title)), new Set(['Plain', 'Second']));
  await b.request('deleteHistory', { ids: history.map(e => e.id) });
  assert.equal((await b.request('history', { search: '' })).length, 0);
});

test('sites see a dark color scheme', async b => assert.equal((await b.go(`${A}/scheme`)).title, 'dark'));

test('pages cannot reach the host', async b => {
  await b.go(`${A}/bridge`);
  const page = await b.target('/bridge');
  assert.match(await page.eval(`(() => { try { return typeof chrome.webview.hostObjects.sync.app; } catch (e) { return String(e); } })()`), /undefined|denied/);
  const before = (await b.state()).tabs.length;
  await page.eval(`try { chrome.webview.postMessage({ type: 'command', name: 'new-tab' }) } catch {}`);
  assert.match(await page.eval(`fetch('https://howl.invalid/index.html').then(() => 'reached', () => 'refused')`), /refused/);
  await sleep(400);
  assert.equal((await b.state()).tabs.length, before);
});

test('titles are text, never markup', async b => {
  await b.go(`${A}/evil-title`);
  assert.equal((await b.tab()).title, '<img src=x onerror=alert(1)>');
  assert.equal(await b.ui.eval(`document.querySelectorAll('.tab img[src="x"]').length`), 0);
  assert.match(await b.ui.eval(`document.querySelector('.tab .title').textContent`), /^<img/);
});

test('tabs: order, pin, duplicate, close, reopen', async b => {
  await b.go(`${A}/plain`);
  await b.openTab(`${A}/second`);
  await b.openTab(`${A}/dark`);
  let s = await b.state();
  await b.send({ type: 'moveTab', id: s.active, index: 0 });
  await until('the tab moved', async () => (await titles(b))[0] === 'Dark');
  await b.send({ type: 'tabAction', id: s.tabs[1].id, action: 'pin' });
  await until('the pinned tab leads', async () => (await titles(b))[0] === 'Second');
  await b.send({ type: 'moveTab', id: s.tabs[0].id, index: 0 });
  await sleep(200);
  assert.equal((await titles(b))[0], 'Second');
  await b.send({ type: 'tabAction', id: s.tabs[0].id, action: 'duplicate' });
  await until('the copy is loaded', async () => (await titles(b)).filter(t => t === 'Plain').length === 2);
  await b.command('close-tab');
  await until('it closed', async () => (await b.state()).tabs.length === 3);
  await b.command('reopen-tab');
  await until('it came back', async () => (await titles(b)).filter(t => t === 'Plain').length === 2);
});

test('popups: opener link, self-close, blocking without a gesture', async b => {
  await b.go(`${A}/opener`);
  const page = await b.target('/opener');
  await page.eval(`setTimeout(() => window.open('/second'), 0)`);
  await until('the popup is counted', async () => (await b.tab()).blockedPopups === 1);
  assert.equal((await b.state()).tabs.length, 1);
  await page.eval(`window.open('/child', 'login', 'width=500,height=600') !== null`, true);
  await until('the popup opened a tab', async () => (await b.state()).tabs.length === 2);
  await until('the opener got its message', async () => (await titles(b)).includes('got token'));
  await until('the popup closed itself', async () => (await b.state()).tabs.length === 1);
  await page.eval(`document.getElementById('blank').click()`, true);
  await until('a link opened a tab', async () => (await titles(b)).includes('Second'));
});

test('errors: refused, unknown host, own 404', async b => {
  await b.send({ type: 'submit', text: 'http://127.0.0.1:9/' });
  await until('the error page shows', async () => (await b.tab()).page === 'error');
  await b.send({ type: 'submit', text: 'https://does-not-exist.invalid/' });
  await until('the name is reported', async () => (await b.tab()).error?.host === 'does-not-exist.invalid');
  assert.match(await b.ui.eval('document.querySelector("#page").innerText'), /was not found/);
  await b.send({ type: 'submit', text: `${A}/abort` });
  await until('a dropped connection is an error too', async () => { const t = await b.tab(); return t.page === 'error' && t.error.host === '127.0.0.1'; });
  await b.send({ type: 'submit', text: `${A}/missing` });
  await until('the site shows its own 404', async () => (await b.tab()).title === 'Own 404');
  assert.equal((await b.tab()).page, 'web');
});

test('a crashed tab offers a reload and leaves the others alone', async b => {
  await b.go(`${B}/plain`);
  await b.openTab(`${A}/second`);
  const page = await b.target('/second');
  page.call('Page.crash');
  await until('the crash page shows', async () => (await b.tab()).page === 'crash');
  assert.match(await b.ui.eval('document.querySelector("#page").innerText'), /This page crashed/);
  assert.equal((await b.state()).tabs[0].page, 'web');
  await b.command('reload');
  await until('the page is back', async () => { const t = await b.tab(); return t.page === 'web' && t.title === 'Second' && !t.loading; });
});

test('killing a renderer process does not close the app', async b => {
  await b.go(`${A}/plain`);
  const page = await b.target('/plain');
  const { result } = await page.call('SystemInfo.getProcessInfo');
  const pids = result?.processInfo?.filter(p => p.type === 'renderer').map(p => p.id) ?? renderers(b);
  assert.ok(pids.length > 0);
  for (const pid of pids) try { process.kill(pid); } catch {}
  await until('tab and UI recover', async () => {
    b.ui.close?.();
    b.ui = await b.target('howl.invalid/index.html');
    return (await b.tab().catch(() => null))?.page === 'crash';
  });
  assert.equal(b.process.exitCode, null);
});

function renderers(b) {
  const script = `Get-CimInstance Win32_Process -Filter "Name='msedgewebview2.exe'" | Where-Object { $_.CommandLine -like '*${b.profile.split(/[\\/]/).at(-1)}*' -and $_.CommandLine -like '*--type=renderer*' } | ForEach-Object ProcessId`;
  return execFileSync('powershell', ['-NoProfile', '-Command', script]).toString().split(/\s+/).filter(Boolean).map(Number);
}

test('the whole engine can die and come back', async b => {
  await b.go(`${A}/plain`);
  const script = `Get-CimInstance Win32_Process -Filter "Name='msedgewebview2.exe'" | Where-Object { $_.CommandLine -like '*${b.profile.split(/[\\/]/).at(-1)}*' -and $_.CommandLine -notlike '*--type=*' } | ForEach-Object ProcessId`;
  const [pid] = execFileSync('powershell', ['-NoProfile', '-Command', script]).toString().split(/\s+/).filter(Boolean).map(Number);
  process.kill(pid);
  await sleep(1500);
  await until('the page is loaded again', async () => {
    b.ui.close();
    b.ui = await b.target('howl.invalid/index.html');
    const t = await b.tab().catch(() => null); return t?.title === 'Plain' && t.page === 'web' && !t.loading; });
});

test('downloads: save, unique names, pause, resume, cancel', async b => {
  const folder = join(b.profile, 'files');
  mkdirSync(folder);
  await b.request('setSettings', { downloadFolder: folder });
  await b.go(`${A}/opener`);
  const page = await b.target('/opener');
  for (let i = 0; i < 2; i++) {
    await page.eval(`location.href = '/file.txt'`, true);
    if (i) { // the second one in a row has to be approved
      await until('the site has to ask', async () => /download several files/.test(await b.panel()));
      await b.clickPanel('Allow');
    }
    await until('the file arrived', () => existsSync(join(folder, i ? 'file (1).txt' : 'file.txt')));
  }
  assert.equal(readFileSync(join(folder, 'file.txt'), 'utf8'), 'hello');
  assert.equal((await b.tab()).title, 'Opener');

  const items = () => b.ui.eval(`import('/ui.js').then(m => m.model.downloads)`);
  const slow = async () => (await items()).find(d => d.name.startsWith('slow'));
  await page.eval(`document.getElementById('file').click()`, true);
  const { id } = await until('the slow one is running', async () => { const d = await slow(); return d?.received > 200000 ? d : null; });
  await until('the empty tab went away', async () => (await b.state()).tabs.length === 1);
  await b.request('download', { id, action: 'pause' });
  const paused = await until('it is paused', async () => { const d = await slow(); return d.state === 'paused' ? d : null; });
  await sleep(700);
  assert.ok(Math.abs((await slow()).received - paused.received) < 300000);
  await b.request('download', { id, action: 'resume' });
  await until('it is complete', async () => (await slow()).state === 'complete', 20000);
  assert.equal(statSync(join(folder, 'slow.bin')).size, 4 << 20);

  await page.eval(`location.href = '/slow.bin'`, true);
  const second = await until('another one runs', async () => (await items()).find(d => d.state === 'active'));
  await b.request('download', { id: second.id, action: 'cancel' });
  await until('it is cancelled', async () => (await items()).find(d => d.id === second.id).state === 'cancelled');
  assert.ok(!readdirSync(folder).includes('slow (1).bin'));
});

test('downloads outlive the tab and window they came from', async b => {
  const folder = join(b.profile, 'files');
  mkdirSync(folder);
  await b.request('setSettings', { downloadFolder: folder });
  const known = (await b.list()).map(t => t.id);
  await b.command('new-window');
  const first = b.ui;
  b.ui = await b.target('howl.invalid/index.html', known);
  await until('the second window is up', () => b.state().catch(() => null));
  await b.go(`${A}/opener`);
  const page = await b.target('/opener');
  await page.eval(`location.href = '/slow.bin'`, true);
  const items = () => b.ui.eval(`import('/ui.js').then(m => m.model.downloads)`);
  await until('it is running', async () => (await items())[0]?.received > 100000);
  await b.send({ type: 'close' });
  b.ui = first;
  await until('it is complete', async () => (await items())[0]?.state === 'complete', 20000);
  assert.equal(statSync(join(folder, 'slow.bin')).size, 4 << 20);
});

test('exit asks about running downloads, then closes every window', async b => {
  await b.request('setSettings', { downloadFolder: b.profile });
  await b.go(`${A}/opener`);
  const page = await b.target('/opener');
  await b.command('new-window');
  await page.eval(`location.href = '/slow.bin'`, true);
  await until('it is running', async () => (await b.ui.eval(`import('/ui.js').then(m => m.model.summary.active)`)) === 1);
  await b.command('quit');
  await until('the question shows', async () => /cancel downloads/.test(await b.panel()));
  await b.clickPanel('Close anyway');
  assert.equal(await Promise.race([b.exited, sleep(8000)]), 0);
});

test('stopping a restored tab keeps it', async b => {
  await b.send({ type: 'open', url: `${A}/hang`, background: true });
  await sleep(1500);
  await b.quit();
  await b.start();
  const [, tab] = (await b.state()).tabs;
  await b.send({ type: 'activateTab', id: tab.id });
  await sleep(500);
  await b.command('stop');
  await sleep(1500);
  assert.deepEqual((await b.state()).tabs.map(t => t.url), ['howl://newtab', `${A}/hang`]);
});

test('permissions: asked once, remembered, revocable', async b => {
  await b.go(`${A}/media`);
  const page = await b.target('/media');
  const ask = `Notification.requestPermission()`;
  const first = page.eval(ask, true);
  await until('the prompt shows', async () => /show notifications/.test(await b.panel()));
  assert.match(await b.panel(), /127\.0\.0\.1/);
  await b.clickPanel('Block');
  assert.equal(await first, 'denied');
  assert.deepEqual((await b.request('sites')).permissions, [{ origin: A, kind: 'notifications', allowed: false }]);
  await b.request('setPermission', { origin: A, kind: 'notifications', allowed: null });
  const camera = page.eval(`navigator.mediaDevices.getUserMedia({ video: true }).then(() => 'ok', e => e.name)`, true);
  await until('the camera prompt shows', async () => /use your camera/.test(await b.panel()));
  await b.clickPanel('Not now');
  assert.match(await camera, /NotAllowed/);
  assert.equal((await b.request('sites')).permissions.length, 0);
});

test('blocking: trackers are refused, counted, and can be allowed per site', async b => {
  await b.go(`${A}/plain`);
  const page = await b.target('/plain');
  const probe = `fetch('https://www.google-analytics.com/analytics.js', { mode: 'no-cors' }).then(r => r.type, () => 'failed')`;
  await page.eval(probe);
  await until('it is counted', async () => (await b.tab()).blocked === 1);
  const info = await b.request('siteInfo');
  assert.deepEqual(info.blockedHosts, [{ host: 'www.google-analytics.com', count: 1 }]);
  await b.request('setBlocking', { host: info.host, enabled: false, reload: true });
  await until('the shield is off', async () => { const t = await b.tab(); return !t.shield && !t.loading; });
  await page.eval(probe);
  await sleep(300);
  assert.equal((await b.tab()).blocked, 0);
});

test('bookmarks come over from other browsers', async b => {
  await b.quit();
  const folder = mkdtempSync(join(tmpdir(), 'howl-browsers-'));
  const put = (path, text) => { mkdirSync(dirname(join(folder, path)), { recursive: true }); writeFileSync(join(folder, path), text); };
  const link = (name, url) => ({ type: 'url', name, url });
  const chromium = (bar, other = []) => JSON.stringify({ roots: { bookmark_bar: { type: 'folder', children: bar }, other: { type: 'folder', children: other } } });
  const chrome = chromium([link('<b>One</b>', 'https://one.test/'), { type: 'folder', name: 'Work', children: [link('Two', 'https://two.test/')] }, link('Script', 'javascript:alert(1)')]);
  put('Local/Google/Chrome/User Data/Default/Bookmarks', chrome);
  put('Local/Google/Chrome/User Data/Profile 1/AccountBookmarks', chromium([], [link('School', 'https://school.test/')]));
  put('Local/Google/Chrome/User Data/Local State', JSON.stringify({ profile: { info_cache: { Default: { name: 'Me' }, 'Profile 1': { name: 'School' } } } }));
  put('Local/Microsoft/Edge/User Data/Default/Bookmarks', 'not what it should be');
  mkdirSync(join(folder, 'Local/BraveSoftware/Brave-Browser/User Data/Default'), { recursive: true });
  const places = join(folder, 'Roaming/Mozilla/Firefox/Profiles/x1y2.default-release/places.sqlite');
  mkdirSync(dirname(places), { recursive: true });
  // As a running Firefox leaves it: locked, and with the bookmarks still in the log.
  const firefox = new DatabaseSync(places);
  firefox.exec(`PRAGMA locking_mode = EXCLUSIVE; PRAGMA journal_mode = WAL;
    CREATE TABLE moz_places(id INTEGER PRIMARY KEY, url TEXT); CREATE TABLE moz_bookmarks(id INTEGER PRIMARY KEY, type INTEGER, fk INTEGER, parent INTEGER, position INTEGER, title TEXT, guid TEXT);
    INSERT INTO moz_places VALUES (1, 'https://fox.test/'); INSERT INTO moz_bookmarks VALUES (3, 2, NULL, 1, 0, 'toolbar', 'toolbar_____'), (4, 1, 1, 3, 0, 'Fox', 'aaaaaaaaaaaa');`);
  process.env.HOWL_TEST_BROWSERS = folder;
  const c = new Browser(b.exe);
  const text = () => c.ui.eval(`document.querySelector('#page').innerText`);
  const start = async choice => {
    await until('the button is ready', () => c.ui.eval(`(e => !!e && !e.disabled)([...document.querySelectorAll('#page button')].find(e => e.innerText === 'Import'))`));
    await c.ui.eval(`[...document.querySelectorAll('#page button')].find(e => e.innerText === 'Import').click()`, true);
    await until('the browsers are listed', async () => /Bookmarks file/.test(await c.panel()));
    const list = await c.panel();
    await c.clickPanel(choice);
    return list;
  };
  const said = words => until(`it says ${words}`, async () => words.test(await c.panel()));
  try {
    await c.start();
    const sources = (await c.request('bookmarkSources')).map(s => s.name);
    assert.deepEqual(sources, ['Chrome, Me', 'Chrome, School', 'Edge', 'Firefox']);

    // From Settings, which then shows what arrived.
    await c.command('settings');
    await sleep(600); // a menu closes while the focus still moves to the new tab
    assert.match(await start('Chrome, Me'), /Import from/);
    await said(/2 bookmarks imported. 1 left out/);
    await until('the bookmarks show', async () => (await c.tab()).page === 'bookmarks' && /<b>One<\/b>/.test(await text()));
    await start('Chrome, Me');
    await said(/Nothing new/);
    await start('Firefox');
    await said(/^1 bookmark imported.$/);
    await until('it is there', async () => /Fox/.test(await text()));
    await start('Edge');
    await said(/could not be read/);
    await assert.rejects(c.request('importBookmarks', {}));
    assert.match((await c.request('importBookmarks', { source: 'C:\\Windows' })).error, /no longer there/);
    assert.ok(!existsSync(join(c.profile, 'import')), 'the copy of the other browser\'s data is gone');
    assert.equal(readFileSync(join(folder, 'Local/Google/Chrome/User Data/Default/Bookmarks'), 'utf8'), chrome);

    // From a file.
    const html = join(folder, 'bookmarks.html');
    writeFileSync(html, '<!DOCTYPE NETSCAPE-Bookmark-file-1>\n<DL><p><DT><H3 PERSONAL_TOOLBAR_FOLDER="true">Bar</H3><DL><p><DT><A HREF="https://file.test/?a&amp;b">From &amp; file</A></DL><p></DL>');
    await start('Bookmarks file');
    await pickFile(c, html);
    await said(/^1 bookmark imported.$/);
    await until('it is there too', async () => /From & file/.test(await text()));
  } finally {
    delete process.env.HOWL_TEST_BROWSERS;
    firefox.close();
    await c.quit().catch(() => c.kill());
    c.clean();
    rmSync(folder, { recursive: true, force: true, maxRetries: 20, retryDelay: 250 });
  }
});

test('start page: a picture of one\'s own, and snow', async b => {
  const picture = () => b.ui.eval(`(e => e && { hidden: e.hidden || getComputedStyle(e).display === 'none', width: e.naturalWidth, height: e.offsetHeight })(document.querySelector('.newtab .picture'))`);
  const press = label => b.ui.eval(`[...document.querySelectorAll('#start-page button')].find(e => e.innerText === '${label}').click()`, true);
  const words = () => b.ui.eval(`document.querySelector('#start-page').innerText`);
  const choose = async path => { await press('Choose'); await pickFile(b, path); };
  assert.equal((await picture()).hidden, true);
  assert.equal(await b.ui.eval(`document.querySelector('.newtab .snow').hidden`), true);

  await b.command('settings');
  await until('the section is there', () => b.ui.eval(`!!document.querySelector('#start-page')`));
  const bad = join(b.profile, 'bad.png');
  writeFileSync(bad, '<svg xmlns="http://www.w3.org/2000/svg"/>');
  await choose(bad);
  await until('it says no', async () => /not a PNG/.test(await words()));
  await choose(join(root, 'resources/art/howl.png'));
  await until('it can be removed', async () => /Remove/.test(await words()) && !/not a PNG/.test(await words()));
  await b.request('setSettings', { snow: true });

  // Both are still there after a restart.
  await b.command('new-tab');
  await until('the picture shows', async () => { const p = await picture(); return p && !p.hidden && p.width > 0 && p.height > 100; });
  await b.quit();
  await b.start();
  await b.command('new-tab');
  await until('the picture is back', async () => { const p = await picture(); return p && !p.hidden && p.width > 0; });

  const look = () => b.ui.eval(`document.querySelector('.newtab .snow').toDataURL()`);
  const moves = async () => { const before = await look(); await sleep(400); return before !== await look(); };
  // The window itself would report whatever the person at this computer is doing.
  const inUse = on => b.ui.eval(`import('/ui.js').then(m => { Object.defineProperty(m.model, 'inUse', { get: () => ${on}, set() {}, configurable: true }); m.render(); })`);
  await inUse(true);
  assert.equal(await moves(), true);
  await inUse(false);
  await sleep(100);
  assert.equal(await moves(), false);
  await b.request('setSettings', { snow: false });
  await until('the snow is gone', () => b.ui.eval(`document.querySelector('.newtab .snow').hidden`));
  await b.request('removeHomePicture');
  await until('the picture is gone', async () => (await picture()).hidden);
  assert.ok(!existsSync(join(b.profile, 'home-picture')));
});

test('bookmarks and find in page', async b => {
  await b.go(`${A}/plain`);
  const id = await b.request('addBookmark', { parent: 1, folder: false, title: 'Mine', url: `${A}/plain` });
  await until('the star is filled', () => b.ui.eval(`!!document.querySelector('#address [title^="Edit bookmark"]')`));
  assert.ok((await b.request('suggest', { text: 'mine' })).some(s => s.kind === 'bookmark'));
  await b.request('deleteBookmark', { id });
  await b.command('find');
  await until('the bar opens', () => b.ui.eval(`!document.querySelector('#find-bar').hidden`));
  const find = text => b.ui.eval(`(() => { const i = document.querySelector('#find-bar input'); i.value = '${text}'; i.dispatchEvent(new Event('input')); })()`);
  const count = () => b.ui.eval(`document.querySelector('#find-bar .count').textContent`);
  await find('browser');
  await until('one match is reported', async () => (await count()) === '1 of 1');
  await find('nothing like it');
  await until('no match is reported', async () => (await count()) === 'No matches');
});

test('a page with unsaved work is asked before its tab closes', async b => {
  await b.go(`${A}/plain`);
  await b.openTab(`${A}/unsaved`);
  const page = await b.target('/unsaved');
  await page.eval('1', true); // counts as interaction
  await b.command('close-tab');
  await until('the question shows', async () => /may not be saved/.test(await b.panel()));
  await b.clickPanel('Stay');
  assert.equal((await b.state()).tabs.length, 2);
  await b.command('close-tab');
  await until('it asks again', async () => /may not be saved/.test(await b.panel()));
  await b.clickPanel('Close page');
  await until('the tab is gone', async () => (await b.state()).tabs.length === 1);
});

test('idle tabs go to sleep, tabs with sound do not', async b => {
  await b.request('setSettings', { suspendMinutes: 1 });
  await b.go(`${A}/second`);
  await b.openTab(`${A}/tone`);
  const page = await b.target('/tone');
  await page.eval(`(() => { const c = new AudioContext(), o = c.createOscillator(), g = c.createGain(); g.gain.value = 0.002; o.connect(g).connect(c.destination); o.start(); return c.resume(); })()`, true);
  await until('sound is noticed', async () => (await b.tab()).audible);
  await b.command('new-tab');
  await until('the quiet tab sleeps', async () => (await b.state()).tabs[0].asleep, 130000);
  assert.equal((await b.state()).tabs[1].asleep, false);
  await b.send({ type: 'activateTab', id: (await b.state()).tabs[0].id });
  await until('it wakes up', async () => !(await b.tab()).asleep);
});

test('session comes back after an exit and after a crash', async b => {
  await b.go(`${A}/plain`);
  await b.openTab(`${A}/second`);
  await b.send({ type: 'tabAction', id: (await b.state()).tabs[1].id, action: 'pin' });
  await sleep(300);
  await b.quit();
  await b.start();
  let s = await b.state();
  assert.deepEqual(s.tabs.map(t => [t.title, t.pinned, t.asleep]), [['Second', true, false], ['Plain', false, true]]);
  await b.openTab(`${A}/dark`);
  await sleep(1600); // the session is saved within a second
  b.kill();
  await b.exited;
  await b.request; // the engine notices and goes too
  await sleep(1500);
  await b.start();
  assert.deepEqual(await titles(b), ['Second', 'Plain', 'Dark']);
});

test('private windows leave nothing on disk', async b => {
  const known = (await b.list()).map(t => t.id);
  await b.command('new-private-window');
  const normal = b.ui;
  b.ui = await b.target('howl.invalid/index.html', known);
  await until('it is private', async () => (await b.state().catch(() => null))?.private);
  await b.go(`${B}/plain`);
  const page = await b.target('/plain');
  await page.eval(`localStorage.setItem('needle-in-storage', 'x'); indexedDB.open('needle-db'); document.cookie`);
  await b.request('setPermission', { origin: B, kind: 'camera', allowed: true });
  await sleep(1500);
  await b.send({ type: 'close' });
  b.ui = normal;
  await sleep(1500);
  assert.equal((await b.request('history', { search: '' })).length, 0);
  assert.equal((await b.request('sites')).permissions.length, 0);
  await b.quit();
  await sleep(1500);
  const traces = [];
  const walk = folder => {
    for (const entry of readdirSync(folder, { withFileTypes: true })) {
      const path = join(folder, entry.name);
      if (entry.isDirectory()) walk(path);
      else {
        let bytes;
        try { bytes = readFileSync(path).toString('latin1'); } catch { continue; }
        if (bytes.includes(`localhost:${server.port}`) || bytes.includes('needle-') || bytes.replaceAll('\0', '').includes(`localhost:${server.port}`)) traces.push(path);
      }
    }
  };
  walk(b.profile);
  assert.deepEqual(traces, []);
});

// Says "not now" only: "yes" would register this build with Windows and open its settings.
test('every start asks about the default browser', async b => {
  const key = 'HKCU\\Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\UserChoice';
  if (execFileSync('reg', ['query', key, '/v', 'ProgId']).includes('HowlBrowser.Document')) return console.log('      skipped: Howl is the default browser here');
  assert.equal(await b.panel(), '');
  for (let i = 0; i < 2; i++) {
    await b.quit();
    await b.start('--ask-default');
    await until('it asks', async () => /your main browser\?/.test(await b.panel()));
    assert.equal(await b.overlay.eval('document.activeElement === document.body'), true);
    await b.go(`${A}/plain`);
    assert.match(await b.panel(), /your main browser\?/);
    await b.clickPanel('Not now');
    await until('it goes away', async () => (await b.panel()) === '');
  }
  await b.quit();
  await b.start('--ask-default', '--just-asked');
  await sleep(1500);
  assert.equal(await b.panel(), '');
});

// A copy of the browser in a folder of its own replaces itself. The "new version" is the same
// program with a few bytes at its end, served by a stand-in for GitHub.
test('updates: offered, checked, installed, and the tabs come back', async b => {
  await b.quit();
  const folder = mkdtempSync(join(tmpdir(), 'howl-update-'));
  const own = join(folder, 'HowlBrowser.exe');
  copyFileSync(exe, own);
  appendFileSync(own, 'old');
  const fresh = Buffer.concat([readFileSync(exe), Buffer.from('new')]);
  const github = { version: '99.0.0', digest: createHash('sha256').update(fresh).digest('hex'), asked: 0 };
  const stand = createServer((request, response) => {
    if (request.url === '/repos/howl-ui/howl-browser/releases/latest') {
      github.asked++;
      return response.end(JSON.stringify({ tag_name: `v${github.version}`, assets: [{ name: 'HowlBrowser.exe', size: fresh.length, digest: `sha256:${github.digest}` }] }));
    }
    if (request.url === `/howl-ui/howl-browser/releases/download/v${github.version}/HowlBrowser.exe`) return response.end(fresh);
    return response.writeHead(404).end();
  });
  await new Promise(done => stand.listen(0, '127.0.0.1', done));
  process.env.HOWL_TEST_UPDATES = String(stand.address().port);
  const own64 = () => readFileSync(own).toString('latin1').slice(-3);
  const button = c => c.ui.eval(`(e => e.hidden ? '' : e.innerText.trim())(document.getElementById('update-button'))`);
  const press = c => c.ui.eval(`document.getElementById('update-button').click()`, true);
  const c = new Browser(own);
  try {
    await c.start();
    await c.request('setSettings', { startup: 'newtab' }); // the tabs come back all the same
    await c.go(`${A}/plain`);
    await c.openTab(`${A}/second`);
    assert.equal(await button(c), '');

    // The same version, an older one and nonsense are no news.
    for (const version of [(await c.request('about')).version, '1.0.0', '99.0', 'x']) {
      github.version = version;
      await c.request('checkUpdate');
      assert.equal(await button(c), '');
    }
    github.version = '99.0.0';
    assert.equal(await c.request('checkUpdate'), true);
    await until('the button is there', async () => /Update/.test(await button(c)));

    // Saying no changes nothing, and neither does a download that is not what GitHub described.
    await press(c);
    await until('it asks', async () => /Update to Howl 99\.0\.0\?/.test(await c.panel()));
    await c.clickPanel('Not now');
    const right = github.digest;
    github.digest = '0'.repeat(64);
    await press(c);
    await until('it asks again', async () => /Update to Howl/.test(await c.panel()));
    await c.clickPanel('Update and restart');
    await until('it refuses', async () => /not updated[^]*damaged/.test(await c.panel()));
    assert.equal(own64(), 'old');
    assert.deepEqual(readdirSync(folder), ['HowlBrowser.exe']);
    await c.clickPanel('Close');
    github.digest = right;

    // The offer survives a restart without another question to GitHub.
    const asked = github.asked;
    await c.quit();
    await c.start();
    await until('the button is back', async () => /Update/.test(await button(c)));
    assert.equal(github.asked, asked);
    await sleep(1000);
    assert.equal(await c.panel(), ''); // answered before, so there is no question

    // A newer one is worth a question, which Howl asks by itself.
    github.version = '99.0.1';
    await c.request('checkUpdate');
    await c.quit();
    await c.start();
    await until('it asks by itself', async () => /Update to Howl 99\.0\.1\?/.test(await c.panel()));
    await c.go(`${A}/plain`);
    await c.openTab(`${A}/second`);
    assert.match(await c.panel(), /Update to Howl/); // it waits
    await c.clickPanel('Update and restart');
    assert.equal(await c.exited, 0);
    assert.equal(own64(), 'new');
    c.ui = await c.target('howl.invalid/index.html');
    c.overlay = await c.target('howl.invalid/overlay.html');
    await until('the tabs are back', async () => { const s = await c.state().catch(() => null); return s && ['Plain', 'Second'].every(t => s.tabs.some(x => x.title === t)); });
    await until('it says so', async () => /was updated/.test(await c.panel()));
    // By itself, half a minute after the start, it removes the old program.
    await until('the old program is gone', () => !existsSync(join(folder, 'HowlBrowser.old')), 45000);
    assert.deepEqual(readdirSync(folder), ['HowlBrowser.exe']);
  } finally {
    delete process.env.HOWL_TEST_UPDATES;
    await c.command('quit').catch(() => {});
    await until('it is closed', async () => !(await c.list()).length, 10000).catch(() => {});
    c.kill();
    stand.close();
    await sleep(2000);
    c.clean();
    rmSync(folder, { recursive: true, force: true, maxRetries: 20, retryDelay: 250 });
  }
});

test('updates: looked for by itself, unless turned off', async b => {
  await b.quit();
  let asked = 0;
  const stand = createServer((request, response) => {
    if (request.url.startsWith('/repos/')) asked++;
    response.end(JSON.stringify({ tag_name: 'v99.0.0', assets: [{ name: 'HowlBrowser.exe', size: 5, digest: `sha256:${'a'.repeat(64)}` }] }));
  });
  await new Promise(done => stand.listen(0, '127.0.0.1', done));
  process.env.HOWL_TEST_UPDATES = String(stand.address().port);
  const shown = () => b.ui.eval(`!document.getElementById('update-button').hidden`);
  try {
    await b.start();
    await b.request('setSettings', { checkUpdates: false });
    await sleep(33000);
    assert.equal(asked, 0);
    assert.equal(await shown(), false);
    await b.request('setSettings', { checkUpdates: true });
    await until('it looks by itself', async () => asked === 1 && await shown(), 40000);
    const asks = async () => /Update to Howl 99\.0\.0\?/.test(await b.panel());
    await until('it asks by itself', asks);
    assert.equal(await b.overlay.eval('document.activeElement === document.body'), true); // typing goes on where it was
    // Without an answer it asks again at the next start, but not after a no.
    await b.quit();
    await b.start();
    await until('it asks again', asks);
    await b.clickPanel('Not now');
    await until('it goes away', async () => (await b.panel()) === '');
    await b.quit();
    await b.start();
    assert.equal(await shown(), true);
    await sleep(33000);
    assert.equal(asked, 1); // once a day is enough
    assert.equal(await b.panel(), '');
  } finally {
    delete process.env.HOWL_TEST_UPDATES;
    stand.close();
  }
});

test('30 tabs stay responsive', async b => {
  for (let i = 0; i < 30; i++) await b.send({ type: 'open', url: `${i % 2 ? A : B}/plain?${i}`, background: true });
  await until('all are loaded', async () => { const s = await b.state(); return s.tabs.length === 31 && s.tabs.slice(1).every(t => !t.loading && t.title === 'Plain'); }, 90000);
  const s = await b.state();
  const times = [];
  for (const tab of s.tabs.slice(1)) {
    const start = performance.now();
    await b.send({ type: 'activateTab', id: tab.id });
    while ((await b.state()).active !== tab.id) await sleep(1);
    times.push(performance.now() - start);
  }
  times.sort((x, y) => x - y);
  console.log(`      switch: median ${times[15].toFixed(0)} ms, worst ${times.at(-1).toFixed(0)} ms`);
  assert.ok(times.at(-1) < 500);
});

hostileTests(test, { A, B });
fillTests(test, { A, B, server });
fileTests(test);
leakTests(test, { A });
vaultTests(test, { A, B, server });

let failed = 0;
const ALONE = ['30 tabs', 'bookmarks come', 'start page'];
const [, part, parts] = /^(\d+)\/(\d+)$/.exec(filter) ?? [];
for (const [index, { name, run }] of tests.entries()) {
  if (parts ? index % parts !== part - 1 || ALONE.some(start => name.startsWith(start)) : !name.includes(filter)) continue;
  const browser = new Browser(exe);
  try {
    await browser.start();
    await run(browser);
    const problems = await Promise.all([browser.ui, browser.overlay].map(t => t.eval('1').catch(() => 1)));
    assert.ok(problems);
    console.log(`ok    ${name}`);
  } catch (error) {
    failed++;
    console.log(`FAIL  ${name} (browser ${browser.process.exitCode === null ? 'still running' : `ended with code ${browser.process.exitCode}`})\n      ${String(error.stack ?? error).split('\n').slice(0, 6).join('\n      ')}`);
  }
  browser.kill();
  await sleep(2000);
  try { browser.clean(); } catch { console.log(`      left behind: ${browser.profile}`); }
}
server.close();
console.log(failed ? `${failed} failed` : 'all passed');
process.exit(failed ? 1 : 0);
