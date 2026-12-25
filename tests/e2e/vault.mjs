// The password manager in the real browser.
import assert from 'node:assert/strict';
import { randomBytes } from 'node:crypto';
import { existsSync, readFileSync, readdirSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { sleep, until } from './browser.mjs';
import { native } from './native.mjs';

export const MASTER = 'correct horse battery staple';
const hex = text => Buffer.from(text).toString('hex');
export const unhex = secret => Buffer.from(secret.secretHex, 'hex').toString();

// Types into the native dialog the way a user would. `button`: 1 accepts, 2 cancels.
export async function dialog(b, title, texts, button = 1) {
  await until(`the dialog "${title}" is open`, async () => (await native({ do: 'title', pid: b.process.pid })).includes(title));
  await native({ do: 'fill', pid: b.process.pid, texts, button });
}
export async function closed(b) {
  await until('the dialog is closed', async () => (await native({ do: 'title', pid: b.process.pid })) === '', 20000);
}
export async function createVault(b) {
  const done = b.request('vaultUnlock');
  await dialog(b, 'Create your password vault', [MASTER, MASTER]);
  assert.equal(await done, true);
}
export async function unlock(b, password = MASTER) {
  const done = b.request('vaultUnlock');
  await dialog(b, 'Unlock passwords', [password]);
  return done;
}
export const add = (b, url, username, password, more = {}) => b.request('vaultSave', {
  title: more.title ?? '', url, username, siblings: more.siblings ?? false, hasPassword: true, passwordHex: hex(password),
  hasNotes: !!more.notes, ...(more.notes && { notesHex: hex(more.notes) }),
});
const state = b => b.request('vaultState');

// Every JavaScript context of a page, by asking the engine rather than the page.
async function contexts(target) {
  const from = target.events.length;
  await target.call('Runtime.enable');
  await sleep(300);
  await target.call('Runtime.disable');
  return target.events.slice(from).filter(e => e.method === 'Runtime.executionContextCreated').map(e => e.params.context);
}
const agentIn = list => list.filter(c => c.name === 'Howl');

export function hostileTests(test, { A, B }) {
  const shows = (b, what) => until(`the browser sees login: ${what}`, async () => (await b.tab()).login === what);
  const usable = `typeof howlAgent + ' ' + typeof howlAgent?.fill + ' ' + typeof howlNotify`;

  test('isolation: the agent runs in a world of its own', async b => {
    await b.go(`${A}/login`);
    await shows(b, 'form');
    const page = await b.target('/login');
    assert.deepEqual(await page.eval(`['howlAgent', 'howlNotify', 'howlCapture'].map(n => n in window)`), [false, false, false]);
    const list = await contexts(page);
    const [agent, ...rest] = agentIn(list);
    assert.ok(agent && !rest.length);
    assert.equal(agent.auxData.type, 'isolated');
    assert.equal(agent.auxData.isDefault, false);
    const inside = expression => page.call('Runtime.evaluate', { expression, contextId: agent.id, returnByValue: true }).then(r => r.result.result.value);
    assert.equal(await inside(usable), 'object function function');
    // What either side changes in JavaScript stays on that side.
    await page.eval(`window.marker = 1; document.getElementById('p').value2 = 1; HTMLInputElement.prototype.focus = 1`);
    assert.equal(await inside(`typeof marker + typeof document.getElementById('p').value2 + typeof HTMLInputElement.prototype.focus`), 'undefinedundefinedfunction');
  });

  test('isolation: also in frames of other sites, which run in other processes', async b => {
    await b.go(`${A}/frame?${encodeURIComponent(`${B}/login`)}`);
    await shows(b, 'frame');
    const frame = (await b.list()).find(t => t.type === 'iframe' && t.url.includes('/login'));
    assert.ok(frame, 'the frame is a target of its own, so it is out of process');
    const inner = await b.target(`${B.replace('http://', '')}/login`);
    const [agent] = agentIn(await contexts(inner));
    assert.equal(agent.auxData.type, 'isolated');
    assert.equal(await inner.eval(`'howlAgent' in window`), false);
  });

  test('isolation: every navigation, popup and frame gets a new agent', async b => {
    const count = async part => agentIn(await contexts(await b.target(part))).length;
    await b.go(`${A}/login`);
    await shows(b, 'form');
    await b.go(`${B}/second`); // another site, so another process
    await shows(b, 'none');
    assert.equal(await count('/second'), 1);
    await b.go(`${B}/login`);
    await shows(b, 'form');
    await b.command('back');
    await shows(b, 'none');
    await b.command('back');
    await shows(b, 'form');
    await b.go(`${A}/opener`);
    const opener = await b.target('/opener');
    await opener.eval(`!!window.open('/login', 'x')`, true);
    await until('the popup is up', async () => (await b.state()).tabs.length === 2);
    await shows(b, 'form');
    assert.equal(await count('/login'), 1);
    await b.go(`${A}/frame?${encodeURIComponent(`${A}/login`)}`); // same site, same process
    await shows(b, 'form');
    assert.equal(await count('/frame'), 2);
  });

  test('hostile: replaced prototypes and trapped globals see nothing', async b => {
    await b.go(`${A}/tampered`);
    await shows(b, 'form');
    const page = await b.target('/tampered');
    assert.deepEqual(await page.eval('window.stolen'), []);
    assert.deepEqual(await page.eval('window.calls'), []);
  });

  test('hostile: elements named after DOM methods do not get in the way', async b => {
    await b.go(`${A}/clobbered`);
    await shows(b, 'form');
  });

  test('hostile: hidden, tiny, covered and disabled password fields do not count', async b => {
    await b.go(`${A}/hidden`);
    await shows(b, 'form'); // because of the user name field
    const page = await b.target('/hidden');
    const [agent] = agentIn(await contexts(page));
    const describe = async () => (await page.call('Runtime.evaluate', { expression: 'howlAgent.describe()', contextId: agent.id, returnByValue: true })).result.result.value;
    assert.deepEqual(await describe(), { origin: A, top: true, username: true, password: false });
    for (let i = 0; i < await page.eval(`document.querySelectorAll('.h').length`); i++) {
      // One at a time, to be sure that each trick is refused for itself.
      await page.eval(`document.querySelectorAll('.h').forEach((e, i) => { e.toggleAttribute('data-off', i !== ${i}); if (i !== ${i}) e.type = 'hidden'; else e.type = 'password'; })`);
      assert.equal((await describe()).password, false, `field ${i}`);
    }
    await page.eval(`document.querySelector('form').insertAdjacentHTML('beforeend', '<div><span style="position:absolute">Password</span><input type=password id=real></div>')`);
    assert.equal((await describe()).password, true);
  });

  test('hostile: made-up messages and events reach nobody', async b => {
    await b.go(`${A}/login`);
    await shows(b, 'form');
    const page = await b.target('/login');
    const before = (await b.state()).tabs.length;
    await page.eval(`(() => {
      for (const n of ['howlNotify', 'howlAgent']) try { window[n]('login:u=61,p=62') } catch {}
      try { chrome.webview.postMessage({ type: 'request', id: 1, method: 'vaultList', params: {} }) } catch {}
      window.postMessage('login:u=61,p=62', '*');
      const p = document.getElementById('p'); p.value = 'forged';
      document.getElementById('f').addEventListener('submit', e => e.preventDefault());
      for (const e of [new Event('submit', { bubbles: true, cancelable: true }), new MouseEvent('click', { bubbles: true, cancelable: true }), new KeyboardEvent('keydown', { key: 'Enter', bubbles: true })])
        (e.type === 'submit' ? document.getElementById('f') : e.type === 'click' ? document.getElementById('go') : p).dispatchEvent(e);
    })()`);
    await sleep(1500);
    assert.equal(await b.panel(), '');
    assert.equal((await b.state()).tabs.length, before);
  });

  test('detection: shadow roots, late forms, and forms that go away', async b => {
    await b.go(`${A}/shadow`);
    await shows(b, 'form');
    await b.go(`${A}/late`);
    await shows(b, 'form');
    await (await b.target('/late')).eval(`document.body.innerHTML = '<p>done</p>'`);
    await shows(b, 'none');
    await b.go(`${A}/late-shadow`);
    await shows(b, 'form');
    await shows(b, 'none');
    await b.go(`${A}/plain`);
    assert.equal((await b.tab()).login, 'none');
  });
}

const values = page => page.eval(`[...document.querySelectorAll('#u, #p')].map(e => e.value)`);
const fill = (b, direct = true) => b.send({ type: 'fillLogin', anchor: { x: 300, y: 50, width: 20, height: 20 }, direct });
const asked = (b, what) => until(`it asks: ${what}`, async () => (await b.panel()).includes(what));
// Whatever would have happened has had the time to.
const quiet = async b => { await sleep(2200); assert.doesNotMatch(await b.panel(), /saved? th/i); };

async function logIn(b, page, username, password) {
  await until('the form is seen', async () => (await b.tab()).login === 'form' || (await b.tab()).security === 'certificate');
  if (username !== null) await b.type(page, '#u', username);
  await b.type(page, '#p', password);
  await b.click(page, '#go');
}

export function fillTests(test, { A, B, server }) {
  test('saving: a normal form, then an update, then nothing new', async b => {
    await createVault(b);
    await b.go(`${A}/login`);
    await logIn(b, await b.target('/login'), 'ann', 'first-pass');
    await asked(b, 'Save this password?');
    assert.ok((await b.panel()).includes(A)); // the exact origin
    assert.ok(!(await b.overlay.eval('document.documentElement.outerHTML')).includes('first-pass'));
    await b.clickPanel('Save');
    await until('it is stored', async () => (await b.request('vaultList')).length === 1);
    let [login] = await b.request('vaultList');
    assert.deepEqual([login.origin, login.username], [A, 'ann']);
    assert.equal(unhex(await b.request('vaultReveal', { id: login.id, notes: false })), 'first-pass');

    await b.go(`${A}/login`);
    await logIn(b, await b.target('/login'), 'ann', 'second-pass');
    await asked(b, 'Update the saved password?');
    await b.clickPanel('Update');
    await until('it is updated', async () => unhex(await b.request('vaultReveal', { id: login.id, notes: false })) === 'second-pass');
    assert.equal((await b.request('vaultList')).length, 1);

    await b.go(`${A}/login`);
    await logIn(b, await b.target('/login'), 'ann', 'second-pass');
    await until('it is in', async () => (await b.tab()).title === 'Welcome');
    await quiet(b);
  });

  test('saving: with a locked vault, a refused login, and "never"', async b => {
    await createVault(b);
    await b.request('vaultLock');
    await b.go(`${A}/login-wrong`);
    await logIn(b, await b.target('/login-wrong'), 'ann', 'wrong-pass');
    await until('the site says no', async () => (await b.tab()).url.endsWith('/login-again'));
    await quiet(b);
    await b.go(`${A}/login`);
    await logIn(b, await b.target('/login'), 'ann', 'right-pass');
    await asked(b, 'Save this password?');
    await b.clickPanel('Save');
    await dialog(b, 'Unlock passwords', [MASTER]);
    await until('it is stored', async () => (await b.request('vaultList').catch(() => [])).length === 1);
    await b.go(`${B}/login`);
    await logIn(b, await b.target('/login'), 'bob', 'x-pass');
    await asked(b, 'Save this password?');
    await b.clickPanel('Never for this site');
    await b.go(`${B}/login`);
    await logIn(b, await b.target('/login'), 'bob', 'y-pass');
    await quiet(b);
    assert.equal((await b.request('vaultList')).length, 1);
    assert.deepEqual((await b.request('sites')).permissions, [{ origin: B, kind: 'passwords', allowed: false }]);
  });

  test('filling: nothing on load, one match by shortcut, never submitted', async b => {
    await createVault(b);
    const id = await add(b, `${A}/login`, 'ann', 'p"ä\\ss');
    await b.go(`${A}/login`);
    const page = await b.target('/login');
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await sleep(1200);
    assert.deepEqual(await values(page), ['', '']);
    await page.eval(`window.events = []; for (const t of ['input', 'change', 'submit']) addEventListener(t, e => events.push(t + ' ' + e.target.id), true)`);
    await fill(b);
    await until('it is filled', async () => (await values(page))[1] !== '');
    assert.deepEqual(await values(page), ['ann', 'p"ä\\ss']);
    assert.deepEqual(await page.eval('events'), ['input u', 'change u', 'input p', 'change p']);
    await sleep(500);
    assert.equal((await b.tab()).title, 'Login');
    assert.ok((await b.request('vaultList')).find(l => l.id === id).used > 0);
  });

  test('filling: a choice of logins, only for the exact origin', async b => {
    await createVault(b);
    await add(b, A, 'ann', 'pw-a');
    await add(b, A, 'zoe', 'pw-z');
    await add(b, B, 'other-host', 'pw-b');
    await add(b, 'http://127.0.0.1:1', 'other-port', 'pw-c');
    await add(b, A.replace('http:', 'https:'), 'https', 'pw-d');
    await b.go(`${A}/login`);
    const page = await b.target('/login');
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await fill(b);
    await asked(b, 'Fill in a login');
    const text = await b.panel();
    assert.ok(text.includes('ann') && text.includes('zoe'));
    assert.doesNotMatch(text, /other-host|other-port|https\n|pw-/);
    await b.clickPanel('zoe');
    await until('it is filled', async () => (await values(page))[1] === 'pw-z');
    await b.go(`${B.replace(/\d+$/, server.port)}/login`);
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await fill(b, false);
    await asked(b, 'other-host');
    assert.doesNotMatch(await b.panel(), /ann|zoe/);
  });

  test('filling: sibling subdomains only when chosen', async b => {
    const at = name => `http://${name}.prospect-test.com:${server.port}`;
    await createVault(b);
    await add(b, at('www'), 'strict', 'pw-1');
    await add(b, at('login'), 'loose', 'pw-2', { siblings: true });
    await b.go(`${at('shop')}/login`);
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await fill(b, false);
    await asked(b, 'loose');
    assert.ok(!(await b.panel()).includes('strict'));
    assert.ok((await b.panel()).includes(at('login'))); // says where it comes from
  });

  test('two steps: saved as one login, and each step gets only its part', async b => {
    await createVault(b);
    await b.go(`${A}/step1`);
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await b.type(await b.target('/step1'), '#u', 'ann@a.test');
    await b.click(await b.target('/step1'), '#go');
    await until('step 2', async () => (await b.tab()).title === 'Step 2');
    await logIn(b, await b.target('/step2'), null, 'step-pass');
    await asked(b, 'Save this password?');
    assert.equal(await b.overlay.eval(`document.querySelector('.panel input').value`), 'ann@a.test');
    await b.clickPanel('Save');
    await until('it is stored', async () => (await b.request('vaultList')).length === 1);

    await b.go(`${A}/step1`);
    const first = await b.target('/step1');
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await first.call('Network.enable');
    await fill(b);
    await until('the name is filled', async () => (await first.eval(`document.querySelector('#u').value`)) === 'ann@a.test');
    await b.click(first, '#go');
    await until('step 2', async () => (await b.tab()).title === 'Step 2' && (await b.tab()).login === 'form');
    const second = await b.target('/step2');
    assert.equal(await second.eval(`document.querySelector('#p').value`), '');
    await fill(b);
    await until('the password is filled', async () => (await second.eval(`document.querySelector('#p').value`)) === 'step-pass');
  });

  test('single-page app: the framework notices, and saving works without a navigation', async b => {
    await createVault(b);
    await b.go(`${A}/spa`);
    const page = await b.target('/spa');
    await logIn(b, page, 'ann@a.test', 'spa-pass');
    await asked(b, 'Save this password?');
    await b.clickPanel('Save');
    await until('it is stored', async () => (await b.request('vaultList')).length === 1);
    await page.eval('show(); state.u = state.p = ""');
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await fill(b);
    await until('the app has both values', async () => (await page.eval('state.u + "/" + state.p')) === 'ann@a.test/spa-pass');
    assert.equal(await page.eval('state.sent'), 'ann@a.test/spa-pass'); // still the one from before
  });

  test('hostile: frames of other sites are never filled, same-origin frames are', async b => {
    await createVault(b);
    await add(b, A, 'ann', 'pw-a');
    await add(b, B, 'bob', 'pw-b');
    await b.go(`${A}/frame?${encodeURIComponent(`${B}/login`)}`);
    await until('the frame is seen', async () => (await b.tab()).login === 'frame');
    const foreign = await b.target(`${B.replace('http://', '')}/login`);
    await fill(b);
    await sleep(1200);
    assert.deepEqual(await values(foreign), ['', '']);
    assert.match(await b.panel(), /belongs to another site/);
    await b.go(`${A}/frame?${encodeURIComponent(`${A}/login`)}`);
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    const page = await b.target('/frame');
    await fill(b);
    await until('it is filled', () => page.eval(`document.querySelector('#i').contentDocument.querySelector('#p').value === 'pw-a'`));
  });

  test('hostile: a page that changes between choice and fill gets nothing', async b => {
    await createVault(b);
    await add(b, A, 'ann', 'pw-a');
    for (const next of [`${A}/greedy`, `${B}/login`, `${A}/login?again`]) {
      await b.go(`${A}/login`);
      await until('the form is seen', async () => (await b.tab()).login === 'form');
      const page = await b.target('/login');
      await fill(b, false);
      await asked(b, 'ann');
      await page.eval(`location.href = ${JSON.stringify(next)}`);
      await until('the page changed', async () => { const t = await b.tab(); return t.url === next && !t.loading && t.login === 'form'; });
      await b.clickPanel('ann').catch(() => {}); // the list may have closed already, which is fine too
      await sleep(900);
      assert.deepEqual(await values(await b.target(next.replace('http://', ''))), ['', ''], next);
    }
  });

  test('hostile: a field pulled away during the fill, and what the page gets to see', async b => {
    await createVault(b);
    await add(b, A, 'ann', 'pw-needle');
    await add(b, B, 'someone-else', 'pw-other');
    await b.go(`${A}/greedy`);
    const page = await b.target('/greedy');
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await fill(b);
    await until('the name is filled', async () => (await values(page))[0] === 'ann');
    await sleep(500);
    assert.equal((await values(page))[1], '');
    const got = JSON.stringify(await page.eval('got'));
    assert.doesNotMatch(got, /needle|someone|other|vault|unlocked|"message"/);
  });

  test('hostile: no filling or saving on a page with a certificate error', async b => {
    await createVault(b);
    const S = `https://localhost:${server.securePort}`;
    await add(b, S, 'ann', 'pw-a');
    await b.send({ type: 'submit', text: `${S}/login` });
    await until('the warning shows', async () => (await b.tab()).page === 'certificate');
    await b.send({ type: 'proceed' });
    await until('the page is open', async () => { const t = await b.tab(); return t.page === 'web' && !t.loading; });
    assert.equal((await b.tab()).security, 'certificate');
    const page = await b.target('/login');
    await sleep(800);
    await fill(b);
    await sleep(1000);
    assert.deepEqual(await values(page), ['', '']);
    assert.match(await b.panel(), /certificate errors/);
    await logIn(b, page, 'ann', 'typed');
    await quiet(b);
  });

  test('private windows fill on request and never offer to save', async b => {
    await createVault(b);
    await add(b, A, 'ann', 'pw-a');
    const known = (await b.list()).map(t => t.id);
    await b.command('new-private-window');
    b.ui = await b.target('howl.invalid/index.html', known);
    b.overlay = await b.target('howl.invalid/overlay.html', known);
    await until('it is private', async () => (await b.state().catch(() => null))?.private);
    await b.go(`${A}/login`);
    const page = await b.target('/login');
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await fill(b);
    await until('it is filled', async () => (await values(page))[1] === 'pw-a');
    await b.go(`${B}/login`);
    await logIn(b, await b.target('/login'), 'bob', 'secret');
    await until('it is in', async () => (await b.tab()).title === 'Welcome');
    await quiet(b);
  });
}

export const pickFile = (b, path) => until('the file dialog takes the path', async () => { await sleep(400); return native({ do: 'file', pid: b.process.pid, path }); });

export function fileTests(test) {
  test('import: preview, duplicates, conflicts, and a reminder', async b => {
    await createVault(b);
    await add(b, 'https://a.test', 'ann', 'same');
    const old = await add(b, 'https://b.test', 'bob', 'old', { notes: 'keep' });
    const csv = join(b.profile, 'chrome.csv');
    writeFileSync(csv, 'name,url,username,password,note\n<b>A</b>,https://a.test/x,ann,same,\nB,https://b.test,bob,new,\nC,https://c.test,<i>cat</i>,csv-pass,"a\nb"\nApp,android://x@y/,q,w,\n');
    let preview = b.request('vaultImport');
    await pickFile(b, csv);
    preview = await preview;
    assert.deepEqual([preview.new, preview.duplicate, preview.conflict, preview.invalid, preview.plain], [1, 1, 1, 1, true]);
    assert.ok(!JSON.stringify(preview).includes('csv-pass'));
    assert.equal(await b.request('vaultImportCommit', { conflicts: 'replace' }), 2);
    const list = await b.request('vaultList');
    assert.equal(list.length, 3);
    assert.equal(unhex(await b.request('vaultReveal', { id: old, notes: false })), 'new');
    assert.equal(unhex(await b.request('vaultReveal', { id: old, notes: true })), 'keep');
    assert.equal(unhex(await b.request('vaultReveal', { id: list.find(l => l.username === '<i>cat</i>').id, notes: true })), 'a\nb');
    await assert.rejects(b.request('vaultImportCommit', { conflicts: 'skip' }), /nothing to import/);

    // The same through the page, up to the reminder.
    writeFileSync(csv, 'url,username,password\nhttps://d.test,<img src=x>,d-pass\n');
    await b.command('passwords');
    await until('the page is there', () => b.ui.eval(`!!document.querySelector('#page .passwords [title="More"]')`));
    await b.ui.eval(`document.querySelector('#page .passwords [title="More"]').click()`);
    await asked(b, 'Import');
    await b.clickPanel('Import');
    await pickFile(b, csv);
    await until('the preview shows', () => b.ui.eval(`/1 new, 0 already/.test(document.querySelector('#page').innerText)`));
    assert.equal(await b.ui.eval(`document.querySelectorAll('#page .import img').length`), 0);
    await b.ui.eval(`document.querySelector('#page .import .primary').click()`);
    await until('it reminds', () => b.ui.eval(`/Delete it now and empty the recycle bin/.test(document.querySelector('#page').innerText)`));
  });

  test('export: encrypted by default, and it comes back', async b => {
    await createVault(b);
    await add(b, 'https://a.test', 'export-user', 'export-needle');
    const file = join(b.profile, 'out.howl-passwords');
    const done = b.request('vaultExport', { plain: false });
    await dialog(b, 'Export passwords', ['a password for the file', 'a password for the file']);
    await pickFile(b, file);
    assert.equal(await done, true);
    const bytes = readFileSync(file).toString('latin1');
    assert.ok(bytes.startsWith('PROSPECT-EXPORT1') && !bytes.includes('export-'));
    await b.request('vaultDelete', { id: (await b.request('vaultList'))[0].id });
    const preview = b.request('vaultImport');
    await pickFile(b, file);
    await dialog(b, 'Open the export', ['a wrong password here']);
    await sleep(1800);
    await dialog(b, 'Open the export', ['a password for the file']);
    assert.deepEqual([(await preview).new, (await preview).plain], [1, false]);
    assert.equal(await b.request('vaultImportCommit', { conflicts: 'skip' }), 1);
    assert.equal((await b.request('vaultList'))[0].username, 'export-user');
  });

  test('export: plain needs the master password', async b => {
    await createVault(b);
    await add(b, 'https://a.test', 'ann', 'plain-pass');
    const file = join(b.profile, 'out.csv');
    const refused = b.request('vaultExport', { plain: true });
    await dialog(b, 'Export without encryption', ['wrong password']);
    await sleep(1800);
    await dialog(b, 'Export without encryption', [], 2);
    assert.equal(await refused, false);
    assert.equal(existsSync(file), false);
    const done = b.request('vaultExport', { plain: true });
    await dialog(b, 'Export without encryption', [MASTER]);
    await pickFile(b, file);
    assert.equal(await done, true);
    assert.match(readFileSync(file, 'utf8'), /"https:\/\/a\.test","ann","plain-pass"/);
    rmSync(file);
  });

  test('clipboard: kept out of the history, cleared after 30 seconds if still there', async b => {
    if (!await native({ do: 'replaceable' })) return console.log('      skipped: the clipboard holds something that could not be put back');
    await createVault(b);
    const id = await add(b, 'https://a.test', 'ann', 'clip-pass');
    const before = await native({ do: 'clipboard' });
    try {
      await b.request('vaultCopy', { id, username: false });
      assert.equal(await native({ do: 'clipboard' }), 'clip-pass');
      assert.equal(await native({ do: 'excluded' }), true);
      await native({ do: 'setClipboard', text: 'something else' });
      await sleep(31500);
      assert.equal(await native({ do: 'clipboard' }), 'something else'); // not ours any more
      await b.request('vaultCopy', { id, username: false });
      await sleep(28000);
      assert.equal(await native({ do: 'clipboard' }), 'clip-pass');
      await until('it is cleared', async () => (await native({ do: 'clipboard' })) === '', 5000);
      await b.request('vaultCopy', { id, username: false });
      await b.request('vaultLock');
      assert.equal(await native({ do: 'clipboard' }), '');
    } finally {
      await native({ do: 'setClipboard', text: before });
    }
  });

  test('generator and breach check', async b => {
    const options = { words: 0, length: 20, lower: true, upper: true, digits: true, symbols: true };
    const make = more => b.request('vaultGenerate', { ...options, ...more }).then(unhex);
    assert.equal((await make()).length, 20); // works without a vault
    assert.match(await make({ length: 128, symbols: false, upper: false }), /^[a-z0-9]{128}$/);
    assert.equal((await make({ words: 6 })).split('-').length >= 6, true);
    await assert.rejects(make({ length: 7 }), /between 8 and 128/);
    await assert.rejects(make({ lower: false, upper: false, digits: false, symbols: false }), /at least one/);
    await b.request('vaultHide');
    await createVault(b);
    const bad = await add(b, 'https://a.test', 'ann', 'password');
    await add(b, 'https://b.test', 'bob', await make({ length: 40 }));
    await assert.rejects(b.request('vaultBreaches'), /turned off/);
    await b.request('setSettings', { breachCheck: true });
    assert.equal(await b.request('vaultBreaches'), 1); // asks the real service
    const found = (await b.request('vaultList')).filter(l => l.breached);
    assert.deepEqual([found.length, found[0].id, found[0].breached > 1e6], [1, bad, true]);
  });
}

// Every way in which a secret might be lying around: as UTF-8, UTF-16, and in the hexadecimal
// form used between processes, in both of those.
const forms = secret => [secret, hex(secret)].flatMap(s => [Buffer.from(s, 'utf8'), Buffer.from(s, 'utf16le')]);
export function traces(path, secrets) {
  const found = [];
  const look = file => {
    let bytes;
    try { bytes = readFileSync(file); } catch { return; } // held open by the engine
    for (const [name, secret] of Object.entries(secrets))
      forms(secret).forEach((form, i) => { if (bytes.includes(form)) found.push(`${name} as ${['UTF-8', 'UTF-16', 'hex', 'hex in UTF-16'][i]} in ${file.slice(path.length)}`); });
  };
  const walk = p => { if (statSync(p).isDirectory()) for (const e of readdirSync(p)) walk(join(p, e)); else look(p); };
  walk(path);
  return found;
}

export function leakTests(test, { A }) {
  test('leaks: canaries put through every feature are nowhere afterwards', async b => {
    const random = () => randomBytes(12).toString('base64url');
    const secrets = { master: `Master ${random()} ${random()}`, entry: `entry-${random()}`, typed: `typed-${random()}`, notes: `notes-${random()}`, imported: `imported-${random()}` };
    const created = b.request('vaultUnlock');
    await dialog(b, 'Create your password vault', [secrets.master, secrets.master]);
    await created;
    const id = await add(b, A, 'ann', secrets.entry, { notes: secrets.notes });
    await b.request('vaultReveal', { id, notes: false });
    await b.request('vaultReveal', { id, notes: true });
    await b.request('vaultHide');
    await b.go(`${A}/login`);
    const page = await b.target('/login');
    await until('the form is seen', async () => (await b.tab()).login === 'form');
    await fill(b);
    await until('it is filled', async () => (await values(page))[1] === secrets.entry);
    await page.eval(`document.querySelector('#u').value = document.querySelector('#p').value = ''`);
    await logIn(b, page, 'bob', secrets.typed);
    await asked(b, 'Save this password?');
    await b.clickPanel('Save');
    await until('it is stored', async () => (await b.request('vaultList')).length === 2);
    const csv = join(tmpdir(), `howl-canary-${process.pid}.csv`);
    writeFileSync(csv, `url,username,password\nhttps://c.test,cat,${secrets.imported}\n`);
    const preview = b.request('vaultImport');
    await pickFile(b, csv);
    await preview;
    rmSync(csv);
    await b.request('vaultImportCommit', { conflicts: 'both' });
    await assert.rejects(add(b, 'not a site', 'x', secrets.entry), /address/); // error paths too
    const rotated = b.request('vaultRotate');
    await dialog(b, 'Replace the vault key', [secrets.master]);
    await rotated;

    // Dumps as Windows would write them for a crash, of the browser and of the engine.
    const dump = (name, full) => native({ do: 'dump', pid: b.process.pid, path: join(b.profile, name), full });
    assert.equal(await dump('unlocked.dmp', false), true);
    await b.command('new-tab');
    page.call('Page.crash');
    await b.request('vaultLock');
    await sleep(1500);
    assert.equal(await dump('locked.dmp', false), true);
    assert.equal(await dump('full.dmp', true), true);
    await b.quit();
    await sleep(1200);
    // The search has to be able to find something: the tab's address is no secret.
    assert.ok(traces(b.profile, { control: `${A}/login` }).length > 0);
    const engineDumps = join(b.profile, 'WebView', 'EBWebView', 'Crashpad', 'reports');
    assert.ok(readdirSync(engineDumps).some(f => f.endsWith('.dmp')), 'the engine wrote a crash dump');
    const all = traces(b.profile, secrets);
    const inFull = all.filter(t => t.includes('full.dmp'));
    if (inFull.length) console.log(`      full memory dump after locking: ${inFull.join('; ')}`);
    assert.deepEqual(all.filter(t => !t.includes('full.dmp')), []);
  });
}

export function vaultTests(test) {
  test('vault: create, lock, wrong password, unlock', async b => {
    await b.command('passwords');
    await until('the page explains the vault', () => b.ui.eval(`/Nobody can reset it/.test(document.querySelector('#page').innerText)`));
    const created = b.request('vaultUnlock');
    await until('the dialog is open', async () => (await native({ do: 'title', pid: b.process.pid })) !== '');
    assert.equal(await native({ do: 'affinity', pid: b.process.pid, class: 'HowlBrowserPassword' }), 0x11); // not in screenshots
    await dialog(b, 'Create your password vault', ['short', 'short']);
    await sleep(300);
    await dialog(b, 'Create your password vault', ['Password2024!', 'Password2024!']); // long enough, but obvious
    await sleep(300);
    await dialog(b, 'Create your password vault', [MASTER, MASTER + 'x']);
    await sleep(300);
    assert.equal((await state(b)).exists, false);
    await dialog(b, 'Create your password vault', [MASTER, MASTER]);
    assert.equal(await created, true);
    await add(b, 'https://a.test/login', 'ann', 'pw-one');
    await b.request('vaultLock');
    await assert.rejects(b.request('vaultList'), /locked/);
    await until('the page shows the lock', () => b.ui.eval(`/Passwords are locked/.test(document.querySelector('#page').innerText)`));
    assert.equal(await b.ui.eval(`document.querySelector('#page').innerText.includes('ann')`), false);

    const wrong = b.request('vaultUnlock');
    await dialog(b, 'Unlock passwords', ['not the password']);
    await sleep(1800);
    assert.equal((await state(b)).unlocked, false);
    await dialog(b, 'Unlock passwords', [MASTER]);
    assert.equal(await wrong, true);
    assert.equal((await b.request('vaultList'))[0].username, 'ann');
    const cancelled = b.request('vaultLock').then(() => b.request('vaultUnlock'));
    await dialog(b, 'Unlock passwords', [], 2);
    assert.equal(await cancelled, false);
  });

  test('vault: repeated wrong passwords have to wait', async b => {
    await createVault(b);
    await b.request('vaultLock');
    const done = b.request('vaultUnlock');
    for (let i = 0; i < 3; i++) {
      await dialog(b, 'Unlock passwords', [`wrong ${i}`]);
      await sleep(1700);
    }
    await dialog(b, 'Unlock passwords', [MASTER]); // refused without a look at it
    await sleep(100);
    assert.equal((await state(b)).unlocked, false);
    await sleep(2500);
    await dialog(b, 'Unlock passwords', [MASTER]);
    assert.equal(await done, true);
  });

  test('vault: locks with Windows, on sleep, when idle, and on exit', async b => {
    await createVault(b);
    const pid = b.process.pid;
    for (const [message, wparam] of [[0x02B1, 7], [0x0218, 4]]) { // session lock, suspend
      await native({ do: 'tell', pid, message, wparam });
      assert.equal((await state(b)).unlocked, false);
      assert.equal(await unlock(b), true);
    }
    await b.quit();
    await b.start();
    assert.deepEqual([(await state(b)).exists, (await state(b)).unlocked], [true, false]);
    assert.equal(await unlock(b), true);
    await b.request('setSettings', { vaultLockMinutes: 1 });
    await b.send({ type: 'minimize' }); // input to other programs does not count
    await until('it locks by itself', async () => !(await b.ui.eval(`import('/ui.js').then(m => m.model.vault.unlocked)`)), 80000);
  });

  test('vault: the manager lists without passwords, reveals one and hides it', async b => {
    await createVault(b);
    const id = await add(b, 'https://a.test', '<b>ann</b>', 'S3cret-<i>x</i>', { title: '<img src=x onerror=alert(1)>', notes: 'note' });
    await add(b, 'https://b.test', 'bob', 'S3cret-<i>x</i>');
    const list = JSON.stringify(await b.request('vaultList'));
    assert.ok(!list.includes('S3cret') && !list.includes(hex('S3cret')) && !list.includes('"note"'));
    assert.deepEqual((await b.request('vaultList')).map(l => l.reused), [true, true]);
    await b.command('passwords');
    const page = expression => b.ui.eval(`(() => { const page = document.querySelector('#page'); return ${expression}; })()`);
    await until('both rows show', () => page(`page.querySelectorAll('.login').length === 2`));
    assert.equal(await page(`page.querySelectorAll('.login b, .login i, .login img[src="x"]').length`), 0);
    assert.ok(await page(`page.innerText.includes('<b>ann</b>')`));
    assert.ok(!(await page('page.innerText')).includes('S3cret'));
    const affinity = () => native({ do: 'affinity', pid: b.process.pid, class: 'HowlBrowserWindow' });
    assert.equal(await affinity(), 0);
    await b.ui.eval(`document.querySelector('#page .login [title^="Show the password for <img"]').click()`);
    await until('the password shows', async () => (await page('page.innerText')).includes('S3cret-<i>x</i>'));
    assert.equal(await affinity(), 0x11); // WDA_EXCLUDEFROMCAPTURE
    await b.ui.eval(`document.querySelector('#page .login [title^="Show the password for b.test"]').click()`);
    await until('only one shows at a time', async () => (await page('page.innerText')).split('S3cret').length === 2);
    await b.command('history');
    await until('leaving hides it', async () => (await affinity()) === 0);
    assert.equal(unhex(await b.request('vaultReveal', { id, notes: true })), 'note');
    await b.request('vaultHide');
  });

  test('vault: a revealed password hides after 30 seconds', async b => {
    await createVault(b);
    await add(b, 'https://a.test', 'ann', 'S3cret-xyz');
    await b.command('passwords');
    await until('the row shows', () => b.ui.eval(`!!document.querySelector('#page .login')`));
    await b.ui.eval(`document.querySelector('#page .login [title^="Show the password"]').click()`);
    const visible = () => b.ui.eval(`document.querySelector('#page').innerText.includes('S3cret')`);
    await until('it shows', visible);
    await sleep(28000);
    assert.equal(await visible(), true);
    await until('it hides', async () => !(await visible()), 4000);
    assert.equal(await native({ do: 'affinity', pid: b.process.pid, class: 'HowlBrowserWindow' }), 0);
  });

  test('vault: editing keeps what was not touched', async b => {
    await createVault(b);
    const id = await add(b, 'https://a.test', 'ann', 'first', { notes: 'keep' });
    await b.request('vaultSave', { id, title: 'New name', url: 'https://a.test', username: 'anna', siblings: true, hasPassword: false, hasNotes: false });
    let [login] = await b.request('vaultList');
    assert.deepEqual([login.title, login.username, login.siblings, login.notes], ['New name', 'anna', true, true]);
    assert.equal(unhex(await b.request('vaultReveal', { id, notes: false })), 'first');
    await b.request('vaultSave', { id, title: 'New name', url: 'https://a.test', username: 'anna', siblings: true, hasPassword: true, passwordHex: hex('sécond "\\'), hasNotes: false });
    assert.equal(unhex(await b.request('vaultReveal', { id, notes: false })), 'sécond "\\');
    await assert.rejects(add(b, 'javascript:alert(1)', 'x', 'y'), /address/);
    await assert.rejects(add(b, 'https://c.test', 'x', ''), /password/);
    await b.request('vaultDelete', { id });
    assert.equal((await b.request('vaultList')).length, 0);
  });

  test('vault: a new master password and a new key', async b => {
    await createVault(b);
    const id = await add(b, 'https://a.test', 'ann', 'pw-one');
    const next = 'another horse entirely, honest';
    const changed = b.request('vaultChangeMaster');
    await dialog(b, 'Change the master password', [MASTER, next, next]);
    assert.equal(await changed, true);
    const rotated = b.request('vaultRotate');
    await dialog(b, 'Replace the vault key', [next]);
    assert.equal(await rotated, true);
    await b.request('vaultLock');
    assert.equal(await unlock(b, next), true);
    assert.equal(unhex(await b.request('vaultReveal', { id, notes: false })), 'pw-one');
  });

  test('vault: the engine keeps no passwords of its own', async b => {
    await createVault(b);
    assert.ok(!('savePasswords' in (await b.request('setSettings', { savePasswords: true }))));
  });
}
