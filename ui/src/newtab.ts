import { siteIcons } from './bookmarksbar.js';
import { openOverlay, request, send } from './bridge.js';
import { h, hostOf, logo } from './dom.js';
import { currentEngine } from './engines.js';
import { icon, siteIcon } from './icons.js';
import { pointOf, showEngineMenu } from './menus.js';
import type { Page } from './pages.js';
import type { Settings } from './protocol.js';
import { sketchOutline } from './sketch.js';
import { snowfall } from './snow.js';
import { model } from './ui.js';

type Site = Settings['pinnedSites'][number];
const MAX_SITES = 24;
const save = (pinnedSites: Site[]) => request('setSettings', { pinnedSites });

// Whether a page can go on the start page: not if it is there already.
export function pinnable(url: string): boolean {
  const sites = model.settings!.pinnedSites;
  return /^https?:/.test(url) && sites.length < MAX_SITES && !sites.some(s => s.url === url);
}
export function pinPage(url: string, title: string): void {
  if (pinnable(url)) void save([...model.settings!.pinnedSites, { url, title: title || hostOf(url) }]);
}

async function editSite(sites: Site[], index: number): Promise<void> {
  const site = sites[index];
  const result = (await openOverlay('form', {
    title: site ? 'Edit site' : 'Pin a site',
    fields: [
      { name: 'url', label: 'Address', value: site?.url ?? '' },
      { name: 'title', label: 'Name (optional)', value: site?.title ?? '' },
    ],
    accept: site ? 'Save' : 'Pin',
  })) as { url: string; title: string } | null;
  let url = result?.url.trim() ?? '';
  if (!url) return;
  if (!/^[a-z][a-z0-9+.-]*:\/\//i.test(url)) url = `https://${url}`;
  const parsed = URL.parse(url);
  if (!parsed || !/^https?:$/.test(parsed.protocol)) return;
  const next = [...sites];
  next[index] = { url: parsed.href, title: result!.title.trim() || parsed.host.replace(/^www\./, '') };
  await save(next);
}

// What is typed here waits while another tab is in front.
let query = '';
// The tab whose search box takes the cursor as soon as it is on screen. Native code asks for it,
// sometimes before the tab itself has been announced.
let wanted = 0;
let focusShown: (() => void) | null = null;
export function focusStartPage(tab: number): void {
  wanted = tab;
  focusShown?.();
}

export function newTabPage(): Page {
  const input = h('input', {
    type: 'text', spellcheck: false, autocomplete: 'off', placeholder: 'Search or enter an address', value: query,
    aria: { label: 'Search the web or enter an address' },
  });
  const engine = h('button', { type: 'button', class: 'engine', title: 'Search engine', aria: { haspopup: 'menu' }, onclick: () => void showEngineMenu(engine) });
  const enter = h('button', { type: 'submit', class: 'icon-button', title: 'Go (Enter)', aria: { label: 'Go' } }, icon('forward'));
  const form = h('form', { class: 'search', onsubmit: (event: SubmitEvent) => {
    event.preventDefault();
    if (!input.value.trim()) return;
    send({ type: 'submit', text: input.value });
    query = '';
  } }, engine, input, enter);
  sketchOutline(form);
  const typed = () => {
    query = input.value;
    enter.disabled = !query.trim();
  };
  input.addEventListener('input', typed);
  typed();
  const grid = h('div', { class: 'sites' });
  const note = h('p', { class: 'muted note', hidden: true },
    'This is a private window. History, cookies and site data are kept in memory and are gone once the last private window closes. Files you download and bookmarks you save stay.');
  const snow = snowfall();
  const corner = h('img', { class: 'picture', alt: '', draggable: false, hidden: true, onerror: () => { corner.hidden = true; } });
  const element = h('div', { class: 'newtab' }, snow.behind, corner, ...snow.before, logo('howl'), form, note, grid);

  // The page stays as empty as it looks: the first site is pinned from here, or from the menu of a page.
  element.addEventListener('contextmenu', async event => {
    if (event.defaultPrevented || event.target instanceof HTMLInputElement) return;
    event.preventDefault();
    const sites = model.settings!.pinnedSites;
    const action = await openOverlay('menu', {
      items: [{ id: 'pin', label: 'Pin a site', icon: 'pin', enabled: sites.length < MAX_SITES }], point: pointOf(event, element),
    });
    if (action === 'pin') await editSite(sites, sites.length);
  });

  focusShown = () => {
    const tab = model.state?.tabs.find(t => t.id === wanted);
    if (!element.isConnected || !tab || tab.id !== model.state!.active) return;
    wanted = 0;
    input.focus();
    input.select();
  };

  let drawn = '';
  let drawnEngine = '';
  const update = () => {
    const settings = model.settings!;
    const sites = settings.pinnedSites;
    note.hidden = !model.state?.private;
    element.classList.toggle('snowy', settings.snow);
    snow.show(settings.snow, model.inUse);
    if (corner.getAttribute('src') !== model.homePicture) {
      corner.src = model.homePicture;
      corner.hidden = !model.homePicture;
    }
    focusShown?.();
    const { id, name, logo: picture, glyph } = currentEngine(settings);
    if (drawnEngine !== id + name) {
      drawnEngine = id + name;
      engine.replaceChildren(picture ? siteIcon(picture) : icon(glyph), h('span', { class: 'ellipsis' }, name), icon('chevronDown'));
      engine.setAttribute('aria-label', `Search engine: ${name}`);
    }
    const iconOf = siteIcons(sites.map(s => s.url), update);
    const signature = JSON.stringify(sites.map(s => [s, iconOf(s.url)?.length]));
    if (signature === drawn) return;
    drawn = signature;
    grid.replaceChildren(
      ...sites.map((site, index) => {
        const tile = h('button', {
          type: 'button', class: 'site', title: site.url,
          onclick: event => send({ type: 'open', url: site.url, background: event.ctrlKey }),
        }, siteIcon(iconOf(site.url)), h('span', { class: 'ellipsis' }, site.title || hostOf(site.url)));
        tile.addEventListener('auxclick', event => {
          if (event.button === 1) send({ type: 'open', url: site.url, background: true });
        });
        tile.addEventListener('contextmenu', async event => {
          event.preventDefault();
          const action = await openOverlay('menu', {
            items: [
              { id: 'edit', label: 'Edit' },
              { id: 'left', label: 'Move left', enabled: index > 0 },
              { id: 'right', label: 'Move right', enabled: index < sites.length - 1 },
              { id: 'remove', label: 'Remove' },
            ],
            point: pointOf(event, tile),
          });
          const next = [...sites];
          if (action === 'edit') await editSite(sites, index);
          else if (action === 'remove') await save(next.toSpliced(index, 1));
          else if (action === 'left' || action === 'right') {
            next.splice(index, 1);
            next.splice(action === 'left' ? index - 1 : index + 1, 0, site);
            await save(next);
          }
        });
        return tile;
      }),
      h('button', { type: 'button', class: 'site add', hidden: !sites.length || sites.length >= MAX_SITES, onclick: () => void editSite(sites, sites.length) },
        icon('add'), h('span', { class: 'ellipsis' }, 'Pin a site')),
    );
  };
  return { element, update, leave: () => { focusShown = null; snow.stop(); } };
}
