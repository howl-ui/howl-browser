import { openOverlay, request, send } from './bridge.js';
import { siteIcons } from './bookmarksbar.js';
import { h, hostOf } from './dom.js';
import { iconButton, siteIcon } from './icons.js';
import type { Page } from './pages.js';
import type { HistoryEntry } from './protocol.js';

export const RANGES: { value: string; label: string }[] = [
  { value: '60', label: 'Last hour' },
  { value: '1440', label: 'Last 24 hours' },
  { value: '10080', label: 'Last 7 days' },
  { value: '40320', label: 'Last 4 weeks' },
  { value: '0', label: 'All time' },
];

export function historyPage(): Page {
  const search = h('input', { class: 'field', type: 'search', placeholder: 'Search history', spellcheck: false, aria: { label: 'Search history' } });
  const list = h('div', { class: 'list' });
  const empty = h('p', { class: 'muted empty', hidden: true });
  const removeSelected = h('button', { type: 'button', class: 'button', hidden: true, onclick: () => void remove([...selected]) });
  const removeRange = h('button', { type: 'button', class: 'button', onclick: () => void deleteRange() }, 'Delete by time');
  const end = h('div', { class: 'end' });
  const element = h('div', { class: 'content' }, h('header', {}, h('h1', {}, 'History'), search, removeSelected, removeRange), empty, list, end);

  const selected = new Set<number>();
  let entries: HistoryEntry[] = [];
  let complete = false;
  let loading = false;
  let generation = 0;

  const refreshSelection = () => {
    removeSelected.hidden = !selected.size;
    removeSelected.textContent = `Delete ${selected.size} selected`;
  };
  const day = (time: number) => new Date(time).toLocaleDateString(undefined, { weekday: 'long', day: 'numeric', month: 'long', year: 'numeric' });

  function draw(): void {
    const iconOf = siteIcons(entries.map(e => e.url), draw);
    const rows: Node[] = [];
    let last = '';
    for (const entry of entries) {
      const heading = day(entry.time);
      if (heading !== last) rows.push(h('h2', {}, (last = heading)));
      const box = h('input', { type: 'checkbox', checked: selected.has(entry.id), aria: { label: `Select ${entry.title || entry.url}` } });
      box.onchange = () => {
        if (box.checked) selected.add(entry.id);
        else selected.delete(entry.id);
        refreshSelection();
      };
      const link = h('button', {
        type: 'button', class: 'link', title: entry.url,
        onclick: event => send({ type: 'open', url: entry.url, newTab: !event.ctrlKey, background: event.ctrlKey }),
      }, siteIcon(iconOf(entry.url)), h('span', { class: 'ellipsis' }, entry.title || entry.url), h('span', { class: 'muted ellipsis' }, hostOf(entry.url)));
      link.addEventListener('auxclick', event => {
        if (event.button === 1) send({ type: 'open', url: entry.url, background: true });
      });
      rows.push(h('div', { class: 'row' }, box,
        h('time', { class: 'muted' }, new Date(entry.time).toLocaleTimeString(undefined, { hour: '2-digit', minute: '2-digit' })),
        link, iconButton('close', `Delete ${entry.title || entry.url}`, () => void remove([entry.id]), 'small')));
    }
    list.replaceChildren(...rows);
    empty.hidden = !!entries.length || !complete;
    empty.replaceChildren(search.value ? 'Nothing in your history matches.' : 'Pages you visit appear here.');
  }

  async function more(): Promise<void> {
    if (loading || complete) return;
    loading = true;
    const mine = generation;
    // Several visits can share a millisecond, so the page boundary overlaps and is filtered.
    const before = entries.length ? entries.at(-1)!.time + 1 : undefined;
    const found = await request('history', { search: search.value, ...(before && { before }) });
    if (mine !== generation) return;
    const seen = new Set(entries.map(e => e.id));
    const fresh = found.filter(e => !seen.has(e.id));
    entries.push(...fresh);
    complete = fresh.length === 0 || found.length < 150;
    loading = false;
    draw();
    if (!complete && end.getBoundingClientRect().top < innerHeight) void more();
  }
  function restart(): void {
    generation++;
    entries = [];
    complete = loading = false;
    selected.clear();
    refreshSelection();
    void more();
  }
  async function remove(ids: number[]): Promise<void> {
    await request('deleteHistory', { ids });
    entries = entries.filter(e => !ids.includes(e.id));
    for (const id of ids) selected.delete(id);
    refreshSelection();
    draw();
  }
  async function deleteRange(): Promise<void> {
    const result = (await openOverlay('form', {
      title: 'Delete history', accept: 'Delete',
      fields: [{ name: 'minutes', label: 'Time range', value: '60', options: RANGES }],
    })) as { minutes: string } | null;
    if (!result) return;
    await request('clearData', { kinds: { history: true }, minutes: Number(result.minutes) });
    restart();
  }

  let typing = 0;
  search.addEventListener('input', () => {
    clearTimeout(typing);
    typing = setTimeout(restart, 150);
  });
  new IntersectionObserver(seen => seen.some(s => s.isIntersecting) && void more(), { rootMargin: '600px' }).observe(end);
  queueMicrotask(() => search.focus());
  return { element };
}
