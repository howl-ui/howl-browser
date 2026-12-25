import { openOverlay, request, send } from './bridge.js';
import { h } from './dom.js';
import { rectOf } from './menus.js';
import type { BookmarkImport } from './protocol.js';
import { activeTab } from './ui.js';

const many = (count: number) => `${count.toLocaleString('en')} ${count === 1 ? 'bookmark' : 'bookmarks'}`;

function outcome({ added, known, unusable, error }: BookmarkImport): string {
  if (error) return error;
  if (!added && known) return 'Nothing new. Howl already has all of these bookmarks.';
  if (!added) return 'There are no bookmarks to import.';
  return [
    `${many(added)} imported.`,
    known ? `${known.toLocaleString('en')} ${known === 1 ? 'was' : 'were'} here already.` : '',
    unusable ? `${unusable.toLocaleString('en')} left out, because ${unusable === 1 ? 'it does' : 'they do'} not lead to a website.` : '',
  ].filter(Boolean).join(' ');
}

async function importBookmarks(button: HTMLButtonElement): Promise<void> {
  const sources = await request('bookmarkSources', {});
  const choice = await openOverlay('menu', {
    anchor: rectOf(button),
    items: [
      ...(sources.length ? [{ label: 'Import from', heading: true }, ...sources.map((s, i) => ({ id: String(i), label: s.name, icon: 'globe' })), { separator: true }] : []),
      { id: 'file', label: 'Bookmarks file (HTML)', icon: 'document' },
    ],
  });
  if (typeof choice !== 'string') return;
  button.disabled = true;
  try {
    const result = await request('importBookmarks', { source: choice === 'file' ? '' : sources[Number(choice)]!.id });
    if (!result) return;
    if (result.added && activeTab()?.page !== 'bookmarks') send({ type: 'command', name: 'bookmarks' });
    void openOverlay('toast', { text: outcome(result) });
  } finally {
    button.disabled = false;
  }
}

export function importButton(): HTMLButtonElement {
  const button = h('button', { type: 'button', class: 'button', aria: { haspopup: 'menu' }, onclick: () => void importBookmarks(button) }, 'Import');
  return button;
}
