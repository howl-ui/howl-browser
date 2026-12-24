import { openOverlay, send } from './bridge.js';
import { byId, h, logo } from './dom.js';
import { icon, iconButton, siteIcon, type IconName } from './icons.js';
import { pointOf } from './menus.js';
import type { MenuItem, PageName, Tab, WindowState } from './protocol.js';
import { model } from './ui.js';

const strip = byId('tabs');
const elements = new Map<number, HTMLElement>();
const drawn = new WeakMap<HTMLElement, { tab: Tab; active: boolean; signature: string }>();

byId('new-tab-slot').append(iconButton('add', 'New tab (Ctrl+T)', () => send({ type: 'command', name: 'new-tab' })));

const pageIcons: Partial<Record<PageName, IconName>> = {
  settings: 'settings', history: 'history', bookmarks: 'bookmark', passwords: 'key', crash: 'warning', error: 'warning', certificate: 'warning',
};

function tabIcon(tab: Tab): HTMLElement {
  if (tab.loading) return h('span', { class: 'spinner', aria: { label: 'Loading', role: 'img' } });
  const name = pageIcons[tab.page];
  if (name) return icon(name);
  // Pages without an icon of their own, and new tabs, carry the logo.
  const own = model.icons.get(tab.icon);
  return own ? siteIcon(own) : logo('howl_small', 'site-icon');
}

function create(id: number): HTMLElement {
  const element = h('div', { class: 'tab', tabIndex: -1, aria: { role: 'tab' }, data: { id: String(id) } });
  element.addEventListener('pointerdown', event => startDrag(event, id, element));
  element.addEventListener('auxclick', event => {
    if (event.button === 1) send({ type: 'closeTab', id });
  });
  element.addEventListener('contextmenu', event => {
    event.preventDefault();
    showTabMenu(id, event);
  });
  element.addEventListener('keydown', event => {
    if (event.target !== element) return;
    const all = [...strip.children] as HTMLElement[];
    const step = event.key === 'ArrowRight' ? 1 : event.key === 'ArrowLeft' ? -1 : 0;
    if (step) all[(all.indexOf(element) + step + all.length) % all.length]?.focus();
    else if (event.key === 'Enter' || event.key === ' ') send({ type: 'activateTab', id });
    else if (event.key === 'Delete') send({ type: 'closeTab', id });
    else return;
    event.preventDefault();
  });
  return element;
}

function update(element: HTMLElement, tab: Tab, active: boolean): void {
  const before = drawn.get(element);
  if (before?.tab === tab && before.active === active) return;
  const signature = JSON.stringify([tab.title, tab.icon, tab.loading, tab.audible, tab.muted, tab.pinned, tab.asleep, tab.page, active]);
  drawn.set(element, { tab, active, signature });
  if (before?.signature === signature) return;
  element.classList.toggle('pinned', tab.pinned);
  element.classList.toggle('asleep', tab.asleep);
  element.setAttribute('aria-selected', String(active));
  element.setAttribute('aria-label', tab.title + (tab.muted ? ', muted' : tab.audible ? ', playing audio' : ''));
  element.tabIndex = active ? 0 : -1;
  element.title = tab.title;
  const sound = tab.audible || tab.muted
    ? iconButton(tab.muted ? 'mute' : 'sound', tab.muted ? 'Unmute tab' : 'Mute tab',
        () => send({ type: 'tabAction', id: tab.id, action: 'mute' }), 'small sound')
    : null;
  const close = iconButton('close', 'Close tab', () => send({ type: 'closeTab', id: tab.id }), 'small close');
  close.tabIndex = -1; // Delete and Ctrl+W do this from the keyboard
  element.replaceChildren(tabIcon(tab), h('span', { class: 'title ellipsis' }, tab.title), ...(sound ? [sound] : []), close);
}

let dragging = false;
let shownActive = 0;

export function renderTabs(state: WindowState): void {
  if (dragging) return;
  const open = new Set(state.tabs.map(t => t.id));
  for (const [id, element] of elements) {
    if (open.has(id)) continue;
    element.remove();
    elements.delete(id);
  }
  state.tabs.forEach((tab, index) => {
    let element = elements.get(tab.id);
    if (!element) elements.set(tab.id, (element = create(tab.id)));
    update(element, tab, tab.id === state.active);
    if (strip.children[index] !== element) strip.insertBefore(element, strip.children[index] ?? null);
  });
  const active = elements.get(state.active);
  if (active && shownActive !== state.active) active.scrollIntoView({ block: 'nearest', inline: 'nearest' });
  shownActive = state.active;
}

strip.addEventListener('wheel', event => {
  strip.scrollLeft += event.deltaY || event.deltaX;
});

function startDrag(event: PointerEvent, id: number, element: HTMLElement): void {
  if (event.button !== 0 || (event.target as Element).closest('button')) return;
  send({ type: 'activateTab', id });
  const all = [...strip.children] as HTMLElement[];
  const from = all.indexOf(element);
  const pinned = element.classList.contains('pinned');
  // Pinned tabs trade places only with each other.
  const peers = all.map((e, i) => ({ e, i, box: e.getBoundingClientRect() })).filter(p => p.e.classList.contains('pinned') === pinned);
  const own = element.getBoundingClientRect();
  const low = peers[0]!.box.left - own.left;
  const high = peers.at(-1)!.box.right - own.right;
  let target = from;

  const move = (e: PointerEvent) => {
    let offset = e.clientX - event.clientX;
    if (!dragging && Math.abs(offset) < 6) return;
    if (!dragging) {
      dragging = true;
      element.setPointerCapture(event.pointerId);
      element.classList.add('dragging');
      for (const p of peers) if (p.e !== element) p.e.classList.add('shifting');
    }
    offset = Math.min(high, Math.max(low, offset));
    element.style.translate = `${offset}px`;
    target = from;
    for (const p of peers) {
      if (p.e === element) continue;
      const middle = p.box.left + p.box.width / 2;
      const shift = p.i > from && own.right + offset > middle ? -own.width : p.i < from && own.left + offset < middle ? own.width : 0;
      p.e.style.translate = shift ? `${shift}px` : '';
      if (shift) target = shift < 0 ? Math.max(target, p.i) : Math.min(target, p.i);
    }
  };
  const end = (e: Event) => {
    element.removeEventListener('pointermove', move);
    element.removeEventListener('pointerup', end);
    element.removeEventListener('pointercancel', end);
    removeEventListener('keydown', cancel, true);
    if (!dragging) return;
    dragging = false;
    for (const p of peers) {
      p.e.classList.remove('shifting', 'dragging');
      p.e.style.translate = '';
    }
    if (e.type === 'pointerup' && target !== from) {
      // Show the new order now; native code confirms it with the next state.
      strip.insertBefore(element, target > from ? all[target]!.nextSibling : all[target]!);
      send({ type: 'moveTab', id, index: target });
    }
  };
  const cancel = (e: KeyboardEvent) => {
    if (e.key === 'Escape') end(e);
  };
  element.addEventListener('pointermove', move);
  element.addEventListener('pointerup', end);
  element.addEventListener('pointercancel', end);
  addEventListener('keydown', cancel, true);
}

async function showTabMenu(id: number, event: MouseEvent): Promise<void> {
  const tab = model.state?.tabs.find(t => t.id === id);
  if (!tab || !model.state) return;
  const count = model.state.tabs.length;
  const items: MenuItem[] = [
    { id: 'new', label: 'New tab to the right' },
    { separator: true },
    { id: 'reload', label: 'Reload', shortcut: 'Ctrl+R' },
    { id: 'duplicate', label: 'Duplicate' },
    { id: 'pin', label: tab.pinned ? 'Unpin' : 'Pin' },
    { id: 'mute', label: tab.muted ? 'Unmute tab' : 'Mute tab' },
    { separator: true },
    { id: 'close', label: 'Close', shortcut: 'Ctrl+W' },
    { id: 'close-others', label: 'Close other tabs', enabled: count > 1 },
    { id: 'close-right', label: 'Close tabs to the right', enabled: model.state.tabs.at(-1)?.id !== id },
    { separator: true },
    { id: 'reopen', label: 'Reopen closed tab', shortcut: 'Ctrl+Shift+T' },
  ];
  const action = await openOverlay('menu', { items, point: pointOf(event, elements.get(id)!) });
  if (action === 'reopen') send({ type: 'command', name: 'reopen-tab' });
  else if (typeof action === 'string') send({ type: 'tabAction', id, action });
}
