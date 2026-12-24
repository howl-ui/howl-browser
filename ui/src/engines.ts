import type { IconName } from './icons.js';
import type { Settings } from './protocol.js';

// The engines on Howl's own menus. Settings offers a few more, and any address of one's own.
export const ENGINES = [
  { id: 'duckduckgo', name: 'DuckDuckGo' },
  { id: 'brave', name: 'Brave Search' },
  { id: 'startpage', name: 'Startpage' },
  { id: 'google', name: 'Google' },
  { id: 'bing', name: 'Bing' },
];
const OTHERS: Record<string, string> = { ecosia: 'Ecosia', kagi: 'Kagi' };

export interface Engine {
  id: string;
  name: string;
  logo?: string; // built in, so that showing it contacts nobody
  glyph: IconName; // instead of a logo
}

export function currentEngine(settings: Settings | null): Engine {
  const id = settings?.searchEngine ?? 'duckduckgo';
  const known = ENGINES.find(e => e.id === id);
  if (known) return { ...known, logo: `${id}.png`, glyph: 'search' };
  const name = id === 'custom' ? URL.parse(settings?.customSearchUrl ?? '')?.host || 'DuckDuckGo' : OTHERS[id] ?? id;
  return { id, name, glyph: 'search' };
}
