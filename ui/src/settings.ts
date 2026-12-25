import { openOverlay, request, send } from './bridge.js';
import { type Child, h, logo } from './dom.js';
import { iconButton } from './icons.js';
import { RANGES } from './history.js';
import { importButton } from './import.js';
import type { Page } from './pages.js';
import type { FilterInfo, Settings } from './protocol.js';
import { model } from './ui.js';
import { offerUpdate, updateLabel } from './update.js';

const set = (change: Partial<Settings>) => request('setSettings', change);
let nextId = 1;

function setting(title: string, detail: Child, control: HTMLElement): HTMLElement {
  const id = `setting-${nextId++}`;
  control.setAttribute('aria-labelledby', id);
  return h('div', { class: 'setting' }, h('div', { class: 'text' }, h('span', { id }, title), detail && h('p', { class: 'muted' }, detail)), control);
}

export function permissionLabel(kind: string): string {
  return ({
    camera: 'Camera', microphone: 'Microphone', location: 'Location', notifications: 'Notifications', popups: 'Popups', passwords: 'Offer to save passwords',
    clipboard: 'Read the clipboard', downloads: 'Download several files', files: 'Edit files', fonts: 'List your fonts',
    midi: 'MIDI devices', windows: 'Manage windows',
  } as Record<string, string>)[kind] ?? kind;
}

export function settingsPage(): Page {
  const updates: (() => void)[] = [];
  type Flags = { [K in keyof Settings]: Settings[K] extends boolean ? K : never }[keyof Settings];

  function toggle(key: Flags, title: string, detail?: string): HTMLElement {
    const control = h('button', { type: 'button', class: 'switch', aria: { role: 'switch' }, onclick: () => void set({ [key]: !model.settings![key] }) });
    updates.push(() => control.setAttribute('aria-checked', String(model.settings![key])));
    return setting(title, detail, control);
  }
  function choice<K extends keyof Settings>(key: K, title: string, options: { value: string; label: string }[], detail?: string,
      parse: (value: string) => Settings[K] = v => v as Settings[K]): HTMLElement {
    const control = h('select', { onchange: () => void set({ [key]: parse(control.value) }) },
      ...options.map(o => h('option', { value: o.value }, o.label)));
    updates.push(() => { control.value = String(model.settings![key]); });
    return setting(title, detail, control);
  }
  const button = (label: string, onclick: () => void, className = '') => h('button', { type: 'button', class: `button ${className}`, onclick }, label);
  const section = (title: string, ...children: Child[]) => h('section', { id: title.toLowerCase().replaceAll(' ', '-') }, h('h2', {}, title), ...children);

  // Native dialogs do the talking; this only has to report what went wrong.
  function vaultRow(title: string, detail: string, label: string, method: 'vaultChangeMaster' | 'vaultRotate'): HTMLElement {
    const text = h('span', {}, detail);
    const control = button(label, () => {
      void request(method, {}).then(done => { text.textContent = done ? 'Done.' : detail; }, (e: Error) => { text.textContent = e.message; });
    });
    updates.push(() => { control.disabled = !model.vault.unlocked; });
    return setting(title, text, control);
  }

  const helloText = h('span', {});
  const helloSwitch = h('button', { type: 'button', class: 'switch', aria: { role: 'switch' }, onclick: () => {
    helloSwitch.disabled = true;
    void request('vaultHello', { on: !model.vault.hello }).catch((e: Error) => { helloText.textContent = e.message; }).finally(() => { helloSwitch.disabled = false; });
  } });
  const helloRow = setting('Unlock with Windows Hello', helloText, helloSwitch);
  updates.push(() => {
    helloSwitch.setAttribute('aria-checked', String(model.vault.hello));
    helloSwitch.disabled = !model.vault.unlocked || !model.vault.helloAvailable;
    helloText.textContent = !model.vault.helloAvailable ? 'Windows Hello is not set up on this computer.'
      : model.vault.unlocked ? 'Asks for your face, fingerprint or PIN each time. The master password always works too.' : 'Unlock the vault to change this.';
  });

  // ---- Search
  const engine = h('select', { onchange: () => void set({ searchEngine: engine.value }) });
  const custom = h('input', { class: 'field wide', type: 'url', placeholder: 'https://example.com/search?q=%s', spellcheck: false });
  const customRow = setting('Search address', '%s stands for the search terms.', custom);
  custom.onchange = () => {
    const valid = /^https?:\/\/.+%s/.test(custom.value);
    custom.setCustomValidity(valid ? '' : 'Enter an address that starts with https:// and contains %s');
    custom.reportValidity();
    if (valid) void set({ customSearchUrl: custom.value });
  };
  void request('engines', {}).then(engines => {
    engine.append(...engines.map(e => h('option', { value: e.id }, e.name)), h('option', { value: 'custom' }, 'Custom'));
    engine.value = model.settings!.searchEngine;
  });
  updates.push(() => {
    engine.value = model.settings!.searchEngine;
    customRow.hidden = model.settings!.searchEngine !== 'custom';
    if (document.activeElement !== custom) custom.value = model.settings!.customSearchUrl;
  });

  // ---- Start page
  const pictureText = h('span');
  const removePicture = button('Remove', () => {
    pictureProblem = '';
    void request('removeHomePicture', {});
  });
  const pictureButtons = h('div', { class: 'pair', aria: { role: 'group' } }, removePicture, button('Choose', async () => {
    pictureProblem = await request('chooseHomePicture', {});
    drawPicture();
  }));
  let pictureProblem = '';
  const drawPicture = () => {
    removePicture.hidden = !model.homePicture;
    pictureText.textContent = pictureProblem || 'Stands in the corner. One with a transparent background looks best. It stays on this computer.';
  };
  updates.push(drawPicture);

  // ---- Downloads
  const folder = h('span', { class: 'muted ellipsis' });
  const folderRow = setting('Save files to', folder, button('Change', async () => {
    const chosen = await request('chooseFolder', {});
    if (chosen) await set({ downloadFolder: chosen });
  }));

  // ---- Filter lists
  const lists = h('span');
  const showLists = (f: FilterInfo) => {
    lists.textContent = `EasyList and EasyPrivacy, ${f.rules.toLocaleString()} rules. ` +
      (f.updated ? `Updated ${new Date(f.updated).toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' })}.` : 'Using the copy that came with Howl.');
  };
  const updateButton = button('Update now', async () => {
    updateButton.disabled = true;
    updateButton.textContent = 'Updating';
    const { ok, filters } = await request('updateFilters', {});
    updateButton.disabled = false;
    updateButton.textContent = 'Update now';
    if (ok) setTimeout(() => void request('about', {}).then(a => showLists(a.filters)), 1000);
    else lists.textContent = `The lists could not be updated. Check the connection and try again. ${filters.rules.toLocaleString()} rules are active.`;
  });

  // ---- New versions
  const version = h('span', { aria: { role: 'status' } });
  let installed = '';
  let checked = ''; // how the last check on this page went
  const checkButton = button('Check now', async () => {
    if (model.update.state !== 'none') return offerUpdate();
    checkButton.disabled = true;
    checkButton.textContent = 'Checking';
    const answered = await request('checkUpdate', {});
    checked = answered ? 'This is the newest version.' : 'GitHub could not be reached. Check the connection and try again.';
    showVersion();
    await offerUpdate(); // asks only if there is one
  });
  const showVersion = () => {
    const { state, version: newer } = model.update;
    checkButton.disabled = state === 'installing';
    checkButton.textContent = state === 'none' ? 'Check now' : state === 'installing' ? 'Updating' : state === 'ready' ? 'Restart' : 'Update';
    version.textContent = [installed && `You have Howl ${installed}.`,
      state === 'none' ? checked : state === 'available' ? `Howl ${newer} is out.` : `${updateLabel()}.`].filter(Boolean).join(' ');
  };
  updates.push(showVersion);

  // ---- Site exceptions
  const sites = h('div', { class: 'exceptions' });
  const drawSites = async () => {
    const { permissions, unblocked } = await request('sites', {});
    const row = (name: string, what: string, remove: () => Promise<unknown>) =>
      h('div', { class: 'row' }, h('span', { class: 'ellipsis' }, name), h('span', { class: 'muted' }, what),
        iconButton('close', `Forget the choice for ${name}`, () => void remove().then(drawSites), 'small'));
    sites.replaceChildren(
      ...permissions.map(p => row(p.origin, `${permissionLabel(p.kind)}: ${p.allowed ? 'allowed' : 'blocked'}`,
        () => request('setPermission', { origin: p.origin, kind: p.kind, allowed: null }))),
      ...unblocked.map(host => row(host, 'Ads and trackers: not blocked', () => request('setBlocking', { host, enabled: true }))));
    if (!sites.childElementCount) sites.append(h('p', { class: 'muted' }, 'Choices you make for single sites appear here.'));
  };

  // ---- Clearing data
  const range = h('select', {}, ...RANGES.map(r => h('option', { value: r.value }, r.label)));
  const kinds: [string, string, boolean][] = [
    ['history', 'Browsing history', true], ['cookies', 'Cookies and site data (signs you out of most sites)', true],
    ['cache', 'Cached files', true], ['downloads', 'Download history (files stay)', false], ['passwords', 'Passwords the browser engine saved before Howl had a vault', false],
    ['autofill', 'Form entries the browser engine saved', false], ['sites', 'Site permissions, zoom levels and exceptions (all time)', false],
  ];
  const boxes = kinds.map(([name, label, checked]) => {
    const box = h('input', { type: 'checkbox', checked, name });
    return { box, element: h('label', { class: 'check' }, box, label) };
  });
  const result = h('span', { class: 'muted', aria: { role: 'status' } });
  const clear = button('Clear data', async () => {
    const chosen = Object.fromEntries(boxes.map(b => [b.box.name, b.box.checked]));
    if (!Object.values(chosen).some(Boolean)) {
      result.textContent = 'Choose what to clear first.';
      return;
    }
    const label = RANGES.find(r => r.value === range.value)!.label.toLowerCase();
    const sure = await openOverlay('confirm', { title: 'Clear browsing data?', text: `This deletes the selected data from: ${label}. It cannot be undone.`, accept: 'Clear', cancel: 'Cancel' });
    if (sure !== true) return;
    clear.disabled = true;
    result.textContent = 'Clearing';
    const ok = await request('clearData', { kinds: chosen, minutes: Number(range.value) });
    clear.disabled = false;
    result.textContent = ok ? 'Done.' : 'Some data could not be cleared.';
    void drawSites();
  }, 'danger');

  const policy = [{ value: 'ask', label: 'Ask' }, { value: 'block', label: 'Block' }];
  const versions = h('p', { class: 'muted' });
  const element = h('div', { class: 'content settings' }, h('header', {}, h('h1', {}, 'Settings')),
    section('General',
      choice('startup', 'When Howl starts', [{ value: 'restore', label: 'Bring back the last session' }, { value: 'newtab', label: 'Open a new tab' }],
        'After a crash the session always comes back.'),
      setting('Default browser', 'Windows asks you to confirm this in its own settings.', button('Open Windows settings', () => void request('defaultBrowser', {}))),
      toggle('bookmarksBar', 'Show the bookmarks bar'),
      setting('Bookmarks from another browser', 'Copies them into Howl. The other browser keeps its own.', importButton()),
      setting('Search engine', null, engine), customRow,
      choice('suspendMinutes', 'Put background tabs to sleep', [
        { value: '5', label: 'After 5 minutes' }, { value: '15', label: 'After 15 minutes' }, { value: '30', label: 'After 30 minutes' },
        { value: '60', label: 'After 1 hour' }, { value: '240', label: 'After 4 hours' }, { value: '0', label: 'Never' },
      ], 'Sleeping tabs use less memory and no processor time. Tabs that play audio stay awake.', Number)),
    section('Start page',
      setting('Picture', pictureText, pictureButtons),
      toggle('snow', 'Let it snow', 'It rests while you use another program.')),
    section('Privacy',
      toggle('blocking', 'Block ads and trackers', 'The shield next to the address bar turns this off for single sites.'),
      toggle('updateFilters', 'Keep the block lists up to date', 'Downloads the lists from easylist.to every four days.'),
      setting('Block lists', lists, updateButton),
      toggle('smartscreen', 'Check sites with Microsoft Defender SmartScreen',
        'Warns about known phishing sites and malware. It sends the addresses you visit to Microsoft, so it is off unless you want it. Takes effect when Howl restarts.')),
    section('Passwords',
      setting('Saved logins', 'Encrypted with your master password.', button('Open passwords', () => send({ type: 'command', name: 'passwords' }))),
      toggle('offerPasswords', 'Offer to save passwords', 'After you log in to a site. Never in private windows.'),
      choice('vaultLockMinutes', 'Lock when idle', [
        { value: '1', label: 'After 1 minute' }, { value: '5', label: 'After 5 minutes' }, { value: '10', label: 'After 10 minutes' },
        { value: '30', label: 'After 30 minutes' }, { value: '60', label: 'After 1 hour' }, { value: '240', label: 'After 4 hours' },
      ], 'The vault also locks when Windows is locked or goes to sleep, and when Howl closes.', Number),
      helloRow,
      toggle('breachCheck', 'Allow checking for known breaches', 'Adds a check to the passwords page. It asks Have I Been Pwned about the first five characters of each password\u2019s SHA-1 hash, never about the password.'),
      vaultRow('Master password', 'Changing it does not touch the saved logins.', 'Change', 'vaultChangeMaster'),
      vaultRow('Vault key', 'Encrypts every login again with a new key.', 'Replace', 'vaultRotate')),
    section('Permissions',
      choice('camera', 'Camera', policy), choice('microphone', 'Microphone', policy),
      choice('location', 'Location', policy), choice('notifications', 'Notifications', policy),
      h('h3', {}, 'Exceptions'), sites),
    section('Downloads', folderRow, toggle('askDownload', 'Ask where to save each file')),
    section('Clear data', h('div', { class: 'clear' }, h('label', { class: 'check' }, 'Time range', range), ...boxes.map(b => b.element),
      h('div', { class: 'actions' }, clear, result))),
    section('Updates', setting('New versions', version, checkButton),
      toggle('checkUpdates', 'Look for new versions every day', 'Asks GitHub, where Howl is published. When there is one, Howl asks before it updates.')),
    section('About', logo('howl', 'about'), versions, h('p', { class: 'muted' }, 'Howl sends no telemetry. Filter lists by the EasyList authors, CC BY-SA 3.0. Public Suffix List by Mozilla, MPL 2.0. Passphrase words by the Electronic Frontier Foundation, CC BY 3.0 US. Made from Prospect Browser.')));

  let folderShown: string | null = null;
  return {
    element,
    update() {
      for (const f of updates) f();
      if (folderShown === model.settings!.downloadFolder) return;
      folderShown = model.settings!.downloadFolder;
      void drawSites();
      void request('about', {}).then(about => {
        folder.textContent = about.downloadFolder;
        installed = about.version;
        showVersion();
        versions.textContent = `Howl ${about.version}, WebView2 Runtime ${about.engine}`;
        showLists(about.filters);
      });
    },
  };
}
