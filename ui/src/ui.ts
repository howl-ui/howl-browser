import { addressCommand, leaveAddress, renderAddress } from './address.js';
import { renderBookmarksBar } from './bookmarksbar.js';
import { on, openOverlay, send } from './bridge.js';
import { byId, h } from './dom.js';
import { openFindBar, closeFindBar } from './findbar.js';
import { icon } from './icons.js';
import { rectOf, showMainMenu } from './menus.js';
import { focusStartPage } from './newtab.js';
import { renderPage } from './pages.js';
import type { Bookmark, Download, DownloadSummary, PixelRect, Settings, UpdateInfo, VaultState, WindowState } from './protocol.js';
import { renderTabs } from './tabs.js';
import { renderUpdate } from './update.js';

// What native code last told us. Everything on screen is derived from this.
export const model = {
  state: null as WindowState | null,
  settings: null as Settings | null,
  bookmarks: [] as Bookmark[],
  downloads: [] as Download[],
  summary: { active: 0, progress: -1 } as DownloadSummary,
  vault: { exists: false, unlocked: false, damaged: 0, helloAvailable: false, hello: false } as VaultState,
  update: { state: 'none', version: '' } as UpdateInfo,
  vaultVersion: 0, // grows with every change, so that the manager knows when to ask again
  icons: new Map<string, string>(),
  homePicture: '',
  inUse: true,
};

export function activeTab() {
  return model.state?.tabs.find(t => t.id === model.state!.active);
}

function windowButton(name: 'minimize' | 'maximize' | 'windowClose', label: string, onclick: () => void) {
  return h('button', { type: 'button', aria: { label }, class: name === 'windowClose' ? 'close' : '', onclick }, icon(name));
}
const maximize = windowButton('maximize', 'Maximize', () => send({ type: 'maximize' }));
byId('window-buttons').append(
  windowButton('minimize', 'Minimize', () => send({ type: 'minimize' })),
  maximize,
  windowButton('windowClose', 'Close window', () => send({ type: 'close' })),
);

// Native code places the page below our toolbars and needs to know which parts of the title
// bar take clicks; the rest of it drags the window.
let lastLayout = '';
function reportLayout(): void {
  const scale = devicePixelRatio;
  const pixels = (e: Element): PixelRect => {
    const r = e.getBoundingClientRect();
    return [Math.round(r.left * scale), Math.round(r.top * scale), Math.round(r.width * scale), Math.round(r.height * scale)];
  };
  const buttons = [...byId('window-buttons').children].filter(b => b !== maximize);
  const page = byId('page').getBoundingClientRect();
  const message = {
    type: 'layout',
    top: Math.round((page.top + 1) * scale), // +1: that line has the toolbar's colour
    caption: Math.round(byId('strip').getBoundingClientRect().bottom * scale),
    interactive: [byId('tabs'), byId('new-tab-slot'), ...buttons].map(pixels),
    maximize: pixels(maximize),
  } as const;
  const text = JSON.stringify(message);
  if (text === lastLayout) return;
  lastLayout = text;
  send(message);
}

export function render(): void {
  const { state, settings } = model;
  if (!state || !settings) return;
  byId('private-badge').hidden = !state.private;
  if (maximize.ariaLabel !== (state.maximized ? 'Restore' : 'Maximize')) {
    maximize.replaceChildren(icon(state.maximized ? 'restore' : 'maximize'));
    maximize.ariaLabel = state.maximized ? 'Restore' : 'Maximize';
  }
  const tab = activeTab();
  if (!tab) return;
  renderTabs(state);
  renderAddress(tab);
  renderUpdate();
  renderBookmarksBar();
  renderPage(tab);
  reportLayout();
}

on('state', message => {
  const switched = message.active !== model.state?.active;
  const known = new Map(model.state?.tabs.map(t => [t.id, t]));
  model.state = { ...message, tabs: message.tabs.map(t => (typeof t === 'number' ? known.get(t)! : t)) };
  if (switched || activeTab()?.page !== 'web') closeFindBar(false);
  render();
});
on('pageFocused', leaveAddress);
on('icon', ({ key, url }) => model.icons.set(key, url));
on('settings', message => {
  model.settings = message.settings;
  render();
});
on('bookmarks', message => {
  model.bookmarks = message.items;
  render();
});
on('homePicture', message => {
  model.homePicture = message.url;
  render();
});
on('inUse', message => {
  model.inUse = message.on;
  render();
});
on('downloads', message => {
  model.downloads = message.items;
  model.summary = message.summary;
  render();
});
on('vault', message => {
  model.vault = message;
  model.vaultVersion++;
  render();
});
on('update', message => {
  model.update = message;
  render();
});
on('downloadStarted', message => {
  if (message.private === model.state?.private) openDownloads();
});

export function openDownloads(): void {
  // The button is only there while there is something to list.
  const button = byId('downloads-button');
  void openOverlay('downloads', { anchor: rectOf(button.hidden ? byId('menu-button') : button) });
}

on('command', ({ name, tab }) => {
  if (name === 'focus-start') focusStartPage(tab!);
  else if (name === 'find') openFindBar();
  else if (name === 'menu') showMainMenu();
  else if (name === 'downloads') openDownloads();
  else if (name === 'install-update') return; // update.ts
  else if (name === 'clear-data') document.getElementById('clear-data')?.scrollIntoView();
  else addressCommand(name);
});

// F6 and Tab leave the toolbars for the page; Escape does the same from anywhere up here.
byId('chrome').addEventListener('keydown', event => {
  if (event.key === 'Escape' && !event.defaultPrevented) send({ type: 'focusPage' });
});
// Arrow keys work inside each toolbar.
for (const id of ['toolbar', 'bookmarks-bar']) {
  byId(id).addEventListener('keydown', event => {
    if (event.key !== 'ArrowLeft' && event.key !== 'ArrowRight') return;
    if (document.activeElement instanceof HTMLInputElement) return;
    const items = [...byId(id).querySelectorAll<HTMLElement>('button:not(:disabled), input')].filter(e => e.offsetParent);
    const index = items.indexOf(document.activeElement as HTMLElement);
    items[(index + (event.key === 'ArrowRight' ? 1 : -1) + items.length) % items.length]?.focus();
    event.preventDefault();
  });
}

addEventListener('resize', () => render());
document.fonts.ready.then(reportLayout);
send({ type: 'ready' });
