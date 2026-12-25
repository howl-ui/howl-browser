import { siteIcons } from './bookmarksbar.js';
import { openOverlay, request, send } from './bridge.js';
import { h, hostOf } from './dom.js';
import { icon, iconButton, siteIcon } from './icons.js';
import { importButton } from './import.js';
import { editBookmark, newFolder, showBookmarkMenu } from './menus.js';
import type { Page } from './pages.js';
import { BOOKMARKS_BAR, OTHER_BOOKMARKS, type Bookmark } from './protocol.js';
import { model } from './ui.js';

export function bookmarksPage(): Page {
  let folder = BOOKMARKS_BAR;
  let drawn = '';
  const search = h('input', { class: 'field', type: 'search', placeholder: 'Search bookmarks', spellcheck: false, aria: { label: 'Search bookmarks' } });
  const tree = h('nav', { class: 'tree', aria: { label: 'Folders' } });
  const list = h('div', { class: 'list' });
  const element = h('div', { class: 'content bookmarks' },
    h('header', {}, h('h1', {}, 'Bookmarks'), search,
      h('button', { type: 'button', class: 'button', onclick: () => void addBookmark() }, 'Add bookmark'),
      h('button', { type: 'button', class: 'button', onclick: () => void newFolder(folder) }, 'New folder'),
      importButton()),
    h('div', { class: 'columns' }, tree, list));

  const children = (parent: number) => model.bookmarks.filter(b => b.parent === parent);

  async function addBookmark(): Promise<void> {
    const result = (await openOverlay('form', {
      title: 'Add bookmark', accept: 'Add',
      fields: [{ name: 'title', label: 'Name', value: '' }, { name: 'url', label: 'Address', value: '' }],
    })) as { title: string; url: string } | null;
    let url = result?.url.trim() ?? '';
    if (!url) return;
    if (!/^[a-z][a-z0-9+.-]*:/i.test(url)) url = `https://${url}`;
    if (URL.canParse(url)) await request('addBookmark', { parent: folder, folder: false, title: result!.title.trim() || hostOf(url), url });
  }

  // Dragging: drop on a folder to file the item there, or between rows to reorder. Built on
  // pointer events, because this document is not registered as an OLE drop target.
  type Place = { parent: number; index: number };
  const targets = new Map<Element, (dragged: Bookmark, y: number) => Place | null>();

  function makeDraggable(element: HTMLElement, item: Bookmark): void {
    element.addEventListener('pointerdown', start => {
      if (start.button !== 0 || (start.target as Element).closest('.icon-button')) return;
      let active = false;
      let over: HTMLElement | null = null;
      let place: Place | null = null;
      const clear = () => over?.classList.remove('drop-before', 'drop-after', 'drop-into');
      const move = (event: PointerEvent) => {
        if (!active && Math.hypot(event.clientX - start.clientX, event.clientY - start.clientY) < 6) return;
        if (!active) {
          active = true;
          element.setPointerCapture(event.pointerId);
          element.classList.add('dragging');
        }
        clear();
        over = null;
        place = null;
        for (let e = document.elementFromPoint(event.clientX, event.clientY); e; e = e.parentElement) {
          const find = targets.get(e);
          if (!find) continue;
          const box = e.getBoundingClientRect();
          const y = (event.clientY - box.top) / box.height;
          over = e as HTMLElement;
          place = find(item, y);
          if (place) over.classList.add(place.index < 0 ? 'drop-into' : y < 0.5 ? 'drop-before' : 'drop-after');
          break;
        }
      };
      const end = (event: Event) => {
        element.removeEventListener('pointermove', move);
        element.removeEventListener('pointerup', end);
        element.removeEventListener('pointercancel', end);
        clear();
        element.classList.remove('dragging');
        if (!active) return;
        // The click that follows a drag must not open the bookmark.
        addEventListener('click', e => e.stopPropagation(), { capture: true, once: true });
        setTimeout(() => dispatchEvent(new Event('click')));
        if (event.type === 'pointerup' && place) void request('moveBookmark', { id: item.id, ...place });
      };
      element.addEventListener('pointermove', move);
      element.addEventListener('pointerup', end);
      element.addEventListener('pointercancel', end);
    });
  }

  function drawTree(parent: number, depth: number): Node[] {
    const item = model.bookmarks.find(b => b.id === parent);
    if (!item) return [];
    const button = h('button', {
      type: 'button', aria: { current: String(parent === folder) },
      onclick: () => {
        folder = parent;
        search.value = '';
        draw(true);
      },
    }, icon('folder'), h('span', { class: 'ellipsis' }, item.title));
    button.style.paddingLeft = `${8 + depth * 16}px`;
    targets.set(button, dragged => (dragged.id === parent ? null : { parent, index: -1 }));
    return [button, ...children(parent).filter(b => b.folder).flatMap(b => drawTree(b.id, depth + 1))];
  }

  function row(item: Bookmark, iconOf: (url: string) => string | undefined, sortable: boolean): HTMLElement {
    const open = (event: MouseEvent) => {
      if (!item.folder) return send({ type: 'open', url: item.url, newTab: !event.ctrlKey, background: event.ctrlKey });
      folder = item.id;
      search.value = '';
      draw(true);
    };
    const element = h('div', { class: 'row' },
      h('button', { type: 'button', class: 'link', title: item.url || item.title, onclick: open },
        item.folder ? icon('folder') : siteIcon(iconOf(item.url)),
        h('span', { class: 'ellipsis' }, item.title || item.url),
        h('span', { class: 'muted ellipsis' }, hostOf(item.url))),
      iconButton('edit', `Edit ${item.title}`, () => void editBookmark(item.id), 'small'),
      iconButton('delete', `Delete ${item.title}`, () => void removeItem(item), 'small'));
    element.addEventListener('contextmenu', event => {
      event.preventDefault();
      void showBookmarkMenu(item.id, event, element);
    });
    makeDraggable(element, item);
    targets.set(element, (dragged, y) => {
      if (dragged.id === item.id) return null;
      if (item.folder && y > 0.25 && y < 0.75) return { parent: item.id, index: -1 };
      if (!sortable) return null;
      const siblings = children(item.parent).filter(b => b.id !== dragged.id);
      return { parent: item.parent, index: siblings.findIndex(b => b.id === item.id) + (y < 0.5 ? 0 : 1) };
    });
    return element;
  }

  async function removeItem(item: Bookmark): Promise<void> {
    const inside = children(item.id).length;
    if (inside) {
      const sure = await openOverlay('confirm', {
        title: `Delete \u201c${item.title}\u201d?`, text: `The folder and the ${inside === 1 ? 'item' : `${inside} items`} in it will be deleted.`,
        accept: 'Delete', cancel: 'Cancel',
      });
      if (sure !== true) return;
    }
    await request('deleteBookmark', { id: item.id });
  }

  function draw(force = false): void {
    if (!model.bookmarks.some(b => b.id === folder)) folder = BOOKMARKS_BAR;
    const signature = JSON.stringify([folder, search.value, model.bookmarks]);
    if (signature === drawn && !force) return;
    drawn = signature;
    const terms = search.value.toLowerCase().split(/\s+/).filter(Boolean);
    const items = terms.length
      ? model.bookmarks.filter(b => b.parent && terms.every(t => `${b.title} ${b.url}`.toLowerCase().includes(t)))
      : children(folder);
    targets.clear();
    tree.replaceChildren(...drawTree(BOOKMARKS_BAR, 0), ...drawTree(OTHER_BOOKMARKS, 0));
    const iconOf = siteIcons(items.map(b => b.url), () => draw(true));
    list.replaceChildren(...items.map(b => row(b, iconOf, !terms.length)));
    if (!items.length) list.append(h('p', { class: 'muted empty' }, terms.length ? 'No bookmarks match.' : 'This folder is empty.'));
  }
  search.addEventListener('input', () => draw());
  return { element, update: () => draw() };
}
