import { openOverlay, request, send } from './bridge.js';
import { byId, h, hostOf } from './dom.js';
import { icon, siteIcon } from './icons.js';
import { rectOf, showBookmarkMenu } from './menus.js';
import { BOOKMARKS_BAR, type Bookmark, type MenuItem } from './protocol.js';
import { model } from './ui.js';

// Icons of sites that are not open, by host. Looked up once each.
const known = new Map<string, string>();
const asked = new Set<string>();

export function siteIcons(urls: string[], loaded: () => void): (url: string) => string | undefined {
  const hosts = [...new Set(urls.map(u => URL.parse(u)?.hostname ?? ''))].filter(host => host && !asked.has(host));
  if (hosts.length) {
    for (const host of hosts) asked.add(host);
    void request('icons', { hosts }).then(found => {
      for (const [host, url] of Object.entries(found)) known.set(host, url);
      // A site without an icon yet may get one later in this session.
      for (const host of hosts) if (!found[host]) setTimeout(() => asked.delete(host), 30000);
      if (Object.keys(found).length) loaded();
    });
  }
  return url => known.get(URL.parse(url)?.hostname ?? '');
}

function menuItems(parent: number): MenuItem[] {
  const children = model.bookmarks.filter(b => b.parent === parent);
  if (!children.length) return [{ label: 'Empty', enabled: false }];
  return children.map(b =>
    b.folder
      ? { label: b.title, icon: 'folder', children: menuItems(b.id) }
      : { id: b.url, label: b.title || b.url, icon: 'globe', ...(known.has(hostOf(b.url)) && { image: known.get(hostOf(b.url))! }) },
  );
}

async function openFolder(items: MenuItem[], from: Element): Promise<void> {
  const url = await openOverlay('menu', { items, anchor: rectOf(from) });
  if (typeof url === 'string') send({ type: 'open', url });
}

function button(item: Bookmark, iconOf: (url: string) => string | undefined): HTMLElement {
  const element = h('button', {
    type: 'button',
    title: item.folder ? item.title : `${item.title}\n${item.url}`,
    onclick: event => {
      if (item.folder) void openFolder(menuItems(item.id), element);
      else send({ type: 'open', url: item.url, background: event.ctrlKey });
    },
  }, item.folder ? icon('folder') : siteIcon(iconOf(item.url)), h('span', { class: 'ellipsis' }, item.title || hostOf(item.url)));
  element.addEventListener('auxclick', event => {
    if (event.button === 1 && !item.folder) send({ type: 'open', url: item.url, background: true });
  });
  element.addEventListener('contextmenu', event => {
    event.preventDefault();
    void showBookmarkMenu(item.id, event, element);
  });
  return element;
}

let drawn: unknown[] = [];

export function renderBookmarksBar(): void {
  const bar = byId('bookmarks-bar');
  bar.hidden = !model.settings?.bookmarksBar;
  if (bar.hidden) return;
  const now = [innerWidth, known.size, model.bookmarks];
  if (now.every((value, i) => value === drawn[i])) return;
  drawn = now;

  const items = model.bookmarks.filter(b => b.parent === BOOKMARKS_BAR);
  const iconOf = siteIcons(items.map(b => b.url), renderBookmarksBar);
  bar.replaceChildren(...items.map(b => button(b, iconOf)));
  if (!items.length) bar.append(h('span', { class: 'muted empty' }, 'Bookmarks you save to the bar appear here.'));
  // Whatever does not fit moves into a menu at the end.
  const buttons = [...bar.children] as HTMLElement[];
  const limit = bar.clientWidth - 48;
  const first = buttons.findIndex(b => b.offsetLeft + b.offsetWidth > limit);
  if (first >= 0 && items.length) {
    for (const b of buttons.slice(first)) b.remove();
    const more = h('button', { type: 'button', class: 'more', title: 'More bookmarks', aria: { label: 'More bookmarks' } }, icon('chevronDown'));
    more.onclick = () => void openFolder(menuItems(BOOKMARKS_BAR).slice(first), more);
    bar.append(more);
  }
}
