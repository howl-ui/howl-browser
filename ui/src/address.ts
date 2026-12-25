import { openOverlay, request, send } from './bridge.js';
import { byId, h, hostOf } from './dom.js';
import { currentEngine } from './engines.js';
import { icon, iconButton } from './icons.js';
import { editBookmark, rectOf, showMainMenu } from './menus.js';
import { BOOKMARKS_BAR, OTHER_BOOKMARKS, type Security, type Suggestion, type Tab } from './protocol.js';
import { siteIcons } from './bookmarksbar.js';
import { activeTab, model, openDownloads } from './ui.js';
import { updateButton } from './update.js';

const command = (name: string) => () => send({ type: 'command', name });
const back = iconButton('back', 'Back (Alt+Left)', command('back'));
const forward = iconButton('forward', 'Forward (Alt+Right)', command('forward'));
const reload = iconButton('reload', 'Reload (Ctrl+R)', event =>
  send({ type: 'command', name: activeTab()?.loading ? 'stop' : event.shiftKey ? 'hard-reload' : 'reload' }));

const security = h('button', { type: 'button', class: 'text-button security' });
const input = h('input', {
  type: 'text', spellcheck: false, autocomplete: 'off',
  aria: { label: 'Address and search', role: 'combobox', expanded: 'false', autocomplete: 'both' },
});
const shown = h('span', { class: 'shown ellipsis', aria: { hidden: 'true' } });
const zoom = h('button', { type: 'button', class: 'text-button', title: 'Reset zoom (Ctrl+0)', onclick: command('zoom-reset') });
const popups = iconButton('popup', 'Popups were blocked', () => void showPopups());
const login = iconButton('key', 'Fill in a login (Ctrl+Shift+L)', () => fillLogin(false));
const shield = h('button', { type: 'button', id: 'shield' });
const star = iconButton('bookmark', 'Bookmark this page (Ctrl+D)', () => void bookmarkPage());
const address = h('div', { id: 'address' }, security, h('div', { class: 'field-area' }, input, shown), zoom, login, popups, star);

const bar = h('span', { class: 'bar', hidden: true }, h('i'));
const downloads = iconButton('download', 'Downloads (Ctrl+J)', openDownloads);
downloads.id = 'downloads-button';
downloads.append(bar);
const menu = iconButton('settings', 'Settings and more (Alt+F)', () => void showMainMenu());
menu.id = 'menu-button';
menu.setAttribute('aria-haspopup', 'menu');
byId('toolbar').append(back, forward, reload, address, shield, downloads, updateButton, menu);

security.onclick = () => void openOverlay('site', { anchor: rectOf(security) });
shield.onclick = () => void openOverlay('shield', { anchor: rectOf(shield) });

const securityLabels: Record<Security, [Parameters<typeof icon>[0], string, string]> = {
  secure: ['lock', '', 'The connection is encrypted'],
  insecure: ['warning', 'Not secure', 'The connection is not encrypted'],
  certificate: ['warning', 'Certificate error', 'The identity of this site could not be verified'],
  local: ['info', '', 'This page comes from this computer'],
  file: ['document', '', 'This is a file on this computer'],
  internal: ['search', '', ''],
};

const isInternal = (tab: Tab) => tab.url.startsWith('howl://');
const bookmarkOf = (tab: Tab) => model.bookmarks.find(b => !b.folder && b.url === tab.url);

function showUrl(url: string): void {
  const parsed = URL.parse(url);
  if (!parsed || !parsed.host) {
    shown.replaceChildren(h('b', {}, url));
    return;
  }
  // The part that says who you are talking to stands out; https is what everyone expects.
  const lead = parsed.protocol === 'https:' ? '' : `${parsed.protocol}//`;
  let rest = parsed.pathname + parsed.search + parsed.hash;
  if (rest === '/') rest = '';
  shown.replaceChildren(lead, h('b', {}, parsed.host), rest);
}

let editing = false;
let shownTab = 0;
let shownUrl = '';
let drawn: unknown[] = [];

export function renderAddress(tab: Tab): void {
  const now = [tab, editing, model.bookmarks, model.summary, model.downloads, model.settings];
  if (now.every((value, i) => value === drawn[i])) return;
  drawn = now;
  input.placeholder = `Search ${currentEngine(model.settings).name} or enter an address`;
  back.disabled = !tab.canGoBack;
  forward.disabled = !tab.canGoForward;
  const busy = tab.loading;
  reload.replaceChildren(icon(busy ? 'close' : 'reload'));
  reload.title = busy ? 'Stop (Esc)' : 'Reload (Ctrl+R)';
  reload.setAttribute('aria-label', busy ? 'Stop' : 'Reload');
  reload.disabled = isInternal(tab) && !busy;

  const url = tab.url === 'howl://newtab' || tab.url === 'about:blank' ? '' : tab.url;
  if (tab.id !== shownTab || (url !== shownUrl && !editing)) {
    const switched = tab.id !== shownTab;
    shownTab = tab.id;
    shownUrl = input.value = url;
    showUrl(url);
    if (switched) {
      stopEditing();
      if (document.activeElement === input) {
        startEditing(); // a new tab opens with the cursor already here
        input.select();
      }
    }
  }

  const [glyph, label, description] = securityLabels[tab.security];
  security.replaceChildren(icon(glyph), ...(label ? [h('span', {}, label)] : []));
  security.className = `text-button security ${tab.security}`;
  security.title = description;
  security.disabled = tab.security === 'internal';
  security.setAttribute('aria-label', description || 'Search');

  const web = tab.page === 'web' && !isInternal(tab);
  zoom.hidden = !web || Math.abs(tab.zoom - 1) < 0.005;
  zoom.textContent = `${Math.round(tab.zoom * 100)}%`;
  popups.hidden = !web || !tab.blockedPopups;
  login.hidden = !web || tab.login === 'none';
  const site = web && !!hostOf(tab.url);
  const count = !site ? 0 : tab.blocked;
  shield.disabled = !site;
  shield.classList.toggle('none', !count || !tab.shield);
  shield.replaceChildren(icon('shield'), h('span', {}, site && !tab.shield ? 'Off' : count > 999 ? '999+' : String(count)));
  shield.title = site && !tab.shield ? 'Blocking is off for this site' : `${count} ads and trackers blocked`;
  shield.setAttribute('aria-label', shield.title);
  star.hidden = !web;
  const saved = bookmarkOf(tab);
  star.replaceChildren(icon(saved ? 'bookmarked' : 'bookmark'));
  star.title = saved ? 'Edit bookmark (Ctrl+D)' : 'Bookmark this page (Ctrl+D)';
  star.setAttribute('aria-label', star.title);

  const { active, progress } = model.summary;
  downloads.hidden = !active && !model.downloads.length;
  bar.hidden = !active;
  (bar.firstElementChild as HTMLElement).style.scale = `${progress < 0 ? 1 : progress} 1`;
}

// Native code decides what may be filled, and where; this only says where to put the list.
function fillLogin(direct: boolean): void {
  send({ type: 'fillLogin', anchor: rectOf(login.hidden ? address : login), direct });
}

async function bookmarkPage(): Promise<void> {
  const tab = activeTab();
  if (!tab || tab.page !== 'web') return;
  const saved = bookmarkOf(tab);
  const parent = model.settings?.bookmarksBar ? BOOKMARKS_BAR : OTHER_BOOKMARKS;
  const id = saved?.id ?? (await request('addBookmark', { parent, folder: false, title: tab.title, url: tab.url }));
  await editBookmark(id, rectOf(star), saved ? 'Edit bookmark' : 'Bookmark added');
}

async function showPopups(): Promise<void> {
  const info = await request('siteInfo', {});
  if (!info) return;
  const choice = await openOverlay('menu', {
    items: [
      ...info.popups.map(url => ({ id: url, label: url || 'about:blank', icon: 'popup' })),
      { separator: true },
      { id: 'allow', label: `Always allow popups from ${info.host}` },
    ],
    anchor: rectOf(popups),
  });
  if (choice === 'allow') {
    await request('setPermission', { origin: info.origin, kind: 'popups', allowed: true });
    send({ type: 'command', name: 'reload' });
  } else if (typeof choice === 'string') {
    send({ type: 'open', url: choice, newTab: true });
  }
}

// ---- Editing and suggestions

let items: Suggestion[] = [];
let selected = 0;
let typed = '';
let completion: { text: string; url: string } | null = null;
let sequence = 0;
let open = false;

function startEditing(): void {
  editing = true;
  address.classList.add('editing');
}
function stopEditing(): void {
  editing = false;
  address.classList.remove('editing');
  closeList();
}
function closeList(): void {
  sequence++; // answers still on their way are stale now
  if (!open) return;
  open = false;
  input.setAttribute('aria-expanded', 'false');
  send({ type: 'closeOverlay' });
}
function revert(): void {
  input.value = shownUrl;
  typed = '';
  completion = null;
}

const bare = (url: string) => url.replace(/^https?:\/\/(www\.)?/, '');

// "git" -> "github.com/" when that is where this usually goes.
function complete(text: string): typeof completion {
  if (!text || /\s/.test(text)) return null;
  for (const item of items) {
    if (item.kind !== 'history' && item.kind !== 'bookmark') continue;
    const plain = bare(item.url);
    if (!plain.toLowerCase().startsWith(text.toLowerCase()) || !/^https?:/.test(item.url)) continue;
    const host = plain.split('/')[0]! + '/';
    if (text.length < host.length) return { text: text + host.slice(text.length), url: item.url.slice(0, item.url.length - plain.length) + host };
    if (plain.length > text.length) return { text: text + plain.slice(text.length), url: item.url };
  }
  return null;
}

async function suggest(mayComplete: boolean): Promise<void> {
  const mine = ++sequence;
  typed = input.value;
  completion = null;
  if (!typed.trim()) return closeList();
  const found = await request('suggest', { text: typed });
  if (mine !== sequence || document.activeElement !== input) return;
  items = found;
  selected = 0;
  completion = mayComplete ? complete(typed) : null;
  if (completion) {
    const { text, url } = completion;
    input.value = text;
    input.setSelectionRange(typed.length, text.length);
    const known = items.find(i => i.url === url);
    items = [{ kind: known?.kind ?? 'history', url, title: known?.title ?? '' }, ...items.filter(i => i !== known && i.kind !== 'url')];
  }
  showList();
}

function showList(): void {
  const iconOf = siteIcons(items.filter(i => i.kind !== 'search').map(i => i.url), () => open && showList());
  const icons: Record<string, string> = {};
  for (const item of items) {
    const url = iconOf(item.url);
    if (url) icons[item.url] = url;
  }
  open = true;
  input.setAttribute('aria-expanded', 'true');
  void openOverlay('suggest', { items, icons, selected, anchor: rectOf(address) }).then(value => {
    if (typeof value === 'number' && items[value]) go(items[value].url, false);
  });
}

function go(text: string, newTab: boolean): void {
  send({ type: 'submit', text, newTab });
  if (newTab) revert();
  else input.value = text.startsWith('? ') ? text.slice(2) : text;
  stopEditing();
  input.blur();
}

input.addEventListener('focus', () => {
  if (!editing) {
    startEditing();
    input.select();
  }
});
// Select everything on the first click, but let a drag or a second click place the caret.
let selectOnRelease = false;
input.addEventListener('pointerdown', () => { selectOnRelease = document.activeElement !== input; });
input.addEventListener('pointerup', () => {
  if (selectOnRelease && input.selectionStart === input.selectionEnd) input.select();
  selectOnRelease = false;
});
input.addEventListener('blur', () => {
  // The overlay takes the focus when a suggestion is clicked, just before it reports the click.
  if (!document.hasFocus()) {
    setTimeout(() => document.activeElement === input && document.hasFocus() || closeList(), 250);
    return;
  }
  revert();
  stopEditing();
});
input.addEventListener('input', event => {
  startEditing();
  const inserting = (event as InputEvent).inputType.startsWith('insert') && input.selectionEnd === input.value.length;
  void suggest(inserting && !(event as InputEvent).isComposing);
});
input.addEventListener('keydown', event => {
  if (event.isComposing) return;
  if ((event.key === 'ArrowDown' || event.key === 'ArrowUp') && !event.altKey) {
    if (!open) void suggest(false);
    else if (items.length) {
      selected = (selected + (event.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length;
      const item = items[selected]!;
      input.value = selected === 0 && !completion ? typed : item.kind === 'search' ? item.title : item.url;
      showList();
    }
  } else if (event.key === 'Enter') {
    const picked = open && selected > 0 ? items[selected]!.url : completion && input.value === completion.text ? completion.url : input.value;
    if (picked.trim()) go(picked, event.altKey);
  } else if (event.key === 'Escape') {
    if (open) {
      closeList();
      if (completion) input.value = typed;
      completion = null;
    } else {
      revert();
      stopEditing();
      send({ type: 'focusPage' });
    }
  } else return;
  event.preventDefault();
});

export function addressCommand(name: string): void {
  if (name === 'focus-address' || name === 'focus-search') {
    input.focus();
    startEditing();
    if (name === 'focus-search') input.value = '? ';
    if (name === 'focus-search') input.setSelectionRange(2, 2);
    else input.select();
  } else if (name === 'fill-login') fillLogin(true);
  else if (name === 'bookmark-page') void bookmarkPage();
  else if (name === 'bookmark-all') void bookmarkAll();
}

async function bookmarkAll(): Promise<void> {
  const result = (await openOverlay('form', {
    title: 'Bookmark all tabs', accept: 'Save',
    fields: [{ name: 'title', label: 'Folder name', value: new Date().toLocaleDateString(undefined, { dateStyle: 'long' }) }],
  })) as Record<string, string> | null;
  if (result?.title?.trim()) await request('bookmarkAllTabs', { title: result.title.trim() });
}

// Called when the page takes the focus without a blur event reaching this document first.
export function leaveAddress(): void {
  if (!editing) return;
  revert();
  stopEditing();
  input.blur();
}
