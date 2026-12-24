import { on, request, send } from './bridge.js';
import { formatBytes, h, moveFocus } from './dom.js';
import { icon, iconButton, type IconName } from './icons.js';
import type { Surface } from './overlay.js';
import type { Download, DownloadSummary, Overlays, PermissionPrompt, SaveLoginPrompt, SiteInfo } from './protocol.js';

type Done = (value: unknown) => void;

let downloads: Download[] = [];
let redrawDownloads: (() => void) | null = null;
on('downloads', (message: { items: Download[]; summary: DownloadSummary }) => {
  downloads = message.items;
  redrawDownloads?.();
});

// ---- Permission prompt

const asks: Record<string, [IconName, string]> = {
  camera: ['camera', 'use your camera'], microphone: ['microphone', 'use your microphone'], location: ['location', 'know your location'],
  notifications: ['notifications', 'show notifications'], clipboard: ['clipboard', 'read text and images you copied'],
  downloads: ['download', 'download several files'], files: ['edit', 'change files on this computer'], fonts: ['font', 'see the fonts on this computer'],
  midi: ['music', 'control your MIDI devices'], windows: ['windows', 'manage windows on all your displays'],
};
const names: Record<string, string> = {
  camera: 'Camera', microphone: 'Microphone', location: 'Location', notifications: 'Notifications', popups: 'Popups', passwords: 'Offer to save passwords', clipboard: 'Clipboard',
  downloads: 'Several downloads', files: 'Edit files', fonts: 'Fonts', midi: 'MIDI devices', windows: 'Manage windows',
};

export function permissionPanel({ origin, kind, private: inPrivate }: PermissionPrompt, done: Done): Surface {
  const [glyph, what] = asks[kind] ?? ['info', kind];
  const element = h('div', { class: 'panel dialog', aria: { role: 'alertdialog', label: `${origin} wants to ${what}` } },
    h('div', { class: 'title' }, h('div', { class: 'ask' }, icon(glyph), h('p', {}, h('b', {}, origin), ` wants to ${what}`))),
    h('p', { class: 'muted' }, inPrivate ? 'Remembered until the private windows close.' : 'Your choice is remembered for this site.'),
    h('div', { class: 'actions' },
      iconButton('close', 'Not now', () => done(null), 'start'),
      h('button', { type: 'button', class: 'button', onclick: () => done(false) }, 'Block'),
      h('button', { type: 'button', class: 'button', onclick: () => done(true) }, 'Allow')));
  element.addEventListener('keydown', event => {
    if (event.key === 'Escape') done(null);
  });
  // No focus grab: a page could time its request to catch a key press meant for something else.
  return { element, focus: false, place: 'top-left' };
}

// ---- Logins

export function loginsPanel({ origin, items, anchor }: Overlays['logins'], done: Done): Surface {
  const list = h('div', { class: 'logins', aria: { role: 'group', label: 'Saved logins' } }, ...items.map(item =>
    h('button', { type: 'button', class: 'login-choice', onclick: () => done(item.id) }, icon('key'),
      h('span', { class: 'names' }, h('span', { class: 'ellipsis' }, item.username || 'No user name'),
        h('span', { class: 'muted ellipsis' }, item.origin === origin ? item.title : `Saved for ${item.origin}`)))));
  list.onkeydown = event => {
    const step = event.key === 'ArrowDown' ? 1 : event.key === 'ArrowUp' ? -1 : 0;
    if (!step) return;
    event.preventDefault();
    moveFocus([...list.querySelectorAll('button')], document.activeElement, step);
  };
  const element = h('div', { class: 'panel info', aria: { role: 'dialog', label: 'Fill in a login' } },
    h('div', { class: 'title' }, h('div', {}, h('h1', {}, items.length ? 'Fill in a login' : 'No saved login'), h('p', { class: 'muted ellipsis' }, origin))),
    items.length ? list : h('p', { class: 'muted' }, 'Nothing is saved for exactly this address.'),
    h('div', { class: 'actions' }, h('button', { type: 'button', class: 'button', onclick: () => done('manage') }, 'All passwords')));
  return { element, anchor, align: 'right', focus: true };
}

export function saveLoginPanel({ origin, username, update }: SaveLoginPrompt, done: Done): Surface {
  const name = h('input', { class: 'field', type: 'text', value: username, spellcheck: false, autocomplete: 'off' });
  const title = update ? 'Update the saved password?' : 'Save this password?';
  const element = h('form', { class: 'panel dialog', aria: { role: 'alertdialog', label: `${title} ${origin}` }, onsubmit: (event: SubmitEvent) => {
    event.preventDefault();
    done({ username: name.value });
  } },
    h('div', { class: 'title' }, h('div', {}, h('h1', {}, title), h('p', { class: 'origin' }, origin))),
    h('label', {}, h('span', { class: 'muted' }, 'User name'), name),
    h('div', { class: 'actions' },
      h('button', { type: 'button', class: 'button start', onclick: () => done({ never: true }) }, 'Never for this site'),
      h('button', { type: 'button', class: 'button', onclick: () => done(null) }, 'Not now'),
      h('button', { type: 'submit', class: 'button primary' }, update ? 'Update' : 'Save')));
  element.addEventListener('keydown', event => {
    if (event.key === 'Escape') done(null);
  });
  return { element, focus: false, place: 'top-left' };
}

// ---- Site information

const date = (seconds: number) => new Date(seconds * 1000).toLocaleDateString(undefined, { dateStyle: 'medium' });

const states: Record<SiteInfo['security'], [IconName, string, string]> = {
  secure: ['lock', 'Connection is secure', 'What you send and receive is encrypted.'],
  insecure: ['warning', 'Connection is not secure', 'Others on the network can read or change what you send. Do not enter passwords here.'],
  certificate: ['warning', 'Identity not verified', 'You accepted an invalid certificate for this site. Someone may be impersonating it.'],
  local: ['info', 'This computer', 'The page is served from this computer.'],
  file: ['document', 'Local file', 'The page is a file on this computer.'],
  internal: ['info', 'Howl', 'This page is part of the browser.'],
};

export function sitePanel({ anchor }: Overlays['site'], done: Done): Surface {
  const element = h('div', { class: 'panel info', aria: { role: 'dialog', label: 'Site information' } });
  void request('siteInfo', {}).then(info => {
    if (!info) return done(null);
    const [glyph, title, text] = states[info.security];
    const bad = info.security === 'insecure' || info.security === 'certificate';
    const kinds = [...new Set(['camera', 'microphone', 'location', 'notifications', 'popups', ...Object.keys(info.permissions)])];
    const c = info.certificate;
    element.replaceChildren(
      h('div', { class: 'title' }, h('h1', { class: 'ellipsis' }, info.host || 'Local file')),
      h('div', { class: `ask ${bad ? 'bad' : ''}` }, icon(glyph), h('div', {}, h('p', {}, title), h('p', { class: 'muted' }, text))),
      ...(c ? [h('details', {}, h('summary', { class: 'muted' }, 'Certificate'), h('dl', {},
        h('dt', {}, 'Issued to'), h('dd', {}, c.subject), h('dt', {}, 'Issued by'), h('dd', {}, c.issuer),
        h('dt', {}, 'Valid'), h('dd', {}, `${date(c.validFrom)} to ${date(c.validTo)}`),
        h('dt', {}, 'Encryption'), h('dd', {}, `${c.protocol}, ${c.cipher}`)))] : []),
      h('h2', {}, 'Permissions'),
      ...kinds.map(kind => {
        const select = h('select', { aria: { label: names[kind] ?? kind } },
          h('option', { value: '' }, kind === 'popups' ? 'Block (default)' : 'Ask (default)'), h('option', { value: 'true' }, 'Allow'), h('option', { value: 'false' }, 'Block'));
        select.value = kind in info.permissions ? String(info.permissions[kind]) : '';
        select.onchange = () => void request('setPermission', { origin: info.origin, kind, allowed: select.value ? select.value === 'true' : null });
        return h('label', { class: 'permission' }, h('span', {}, names[kind] ?? kind), select);
      }),
      h('p', { class: 'muted' }, 'Changes apply when the page is reloaded.'),
      h('div', { class: 'actions' }, h('button', { type: 'button', class: 'button', autofocus: true, onclick: () => { done(null); send({ type: 'command', name: 'reload' }); } }, 'Reload page')));
    element.querySelector<HTMLElement>('summary, select')?.focus();
  });
  return { element, anchor, align: 'left', focus: true };
}

// ---- Ad and tracker blocking

export function shieldPanel({ anchor }: Overlays['shield'], done: Done): Surface {
  const element = h('div', { class: 'panel info', aria: { role: 'dialog', label: 'Ad and tracker blocking' } });
  void request('siteInfo', {}).then(info => {
    if (!info) return done(null);
    const on = info.shield && info.blocking;
    const count = info.blockedHosts.reduce((sum, b) => sum + b.count, 0);
    const toggle = h('button', {
      type: 'button', class: 'switch', disabled: !info.blocking, aria: { role: 'switch', checked: String(on), label: `Block ads and trackers on ${info.host}` },
      onclick: async () => {
        await request('setBlocking', { host: info.host, enabled: !info.shield, reload: true });
        done(null);
      },
    });
    element.replaceChildren(
      h('div', { class: 'permission' }, h('div', {}, h('h1', { class: 'ellipsis' }, info.host),
        h('p', { class: 'muted' }, on ? `${count} ads and trackers blocked on this page` : info.blocking ? 'Blocking is off for this site' : 'Blocking is off in Settings')), toggle),
      ...(info.blockedHosts.length ? [h('h2', {}, 'Blocked'), h('div', { class: 'hosts' },
        ...info.blockedHosts.map(b => h('div', { class: 'permission' }, h('span', { class: 'ellipsis' }, b.host), h('span', { class: 'muted' }, String(b.count)))))] : []));
    (toggle.disabled ? element : toggle).focus();
  });
  return { element, anchor, align: 'right', focus: true };
}

// ---- Downloads

function describe(d: Download): string {
  const size = d.total > 0 ? `${formatBytes(d.received)} of ${formatBytes(d.total)}` : formatBytes(d.received);
  if (d.state === 'active') {
    const left = d.speed > 0 && d.total > 0 ? (d.total - d.received) / d.speed : 0;
    const eta = left > 3600 ? `${Math.floor(left / 3600)} h ${Math.round((left % 3600) / 60)} min left` : left > 60 ? `${Math.round(left / 60)} min left` : left > 0 ? `${Math.ceil(left)} s left` : '';
    return [size, d.speed > 0 ? `${formatBytes(d.speed)}/s` : '', eta].filter(Boolean).join(', ');
  }
  if (d.state === 'paused') return `Paused, ${size}`;
  if (d.state === 'cancelled') return 'Cancelled';
  if (d.state === 'failed') return d.problem || 'Did not finish';
  return d.missing ? 'Moved or deleted' : `${formatBytes(Math.max(d.total, d.received))}, ${d.host}`;
}

export function downloadsPanel({ anchor }: Overlays['downloads'], _done: Done): Surface {
  const list = h('div', { class: 'downloads' });
  const clear = h('button', { type: 'button', class: 'button', onclick: () => void request('clearDownloads', {}) }, 'Clear list');
  const element = h('div', { class: 'panel info wide', aria: { role: 'dialog', label: 'Downloads' } },
    h('div', { class: 'permission' }, h('h1', {}, 'Downloads'), iconButton('folderOpen', 'Open downloads folder', () => void request('openDownloadFolder', {}))), list,
    h('div', { class: 'actions' }, clear));
  const rows = new Map<number, { element: HTMLElement; signature: string }>();

  function row(d: Download): HTMLElement {
    const act = (action: 'pause' | 'resume' | 'cancel' | 'open' | 'show' | 'remove') => () => void request('download', { id: d.id, action });
    const running = d.state === 'active' || d.state === 'paused';
    const progress = d.total > 0 ? d.received / d.total : 0;
    const bar = h('div', { class: 'bar', hidden: !running, aria: { role: 'progressbar', valuenow: String(Math.round(progress * 100)), label: d.name } }, h('i'));
    (bar.firstElementChild as HTMLElement).style.scale = `${progress} 1`;
    const usable = d.state === 'complete' && !d.missing;
    return h('div', { class: 'download' }, icon('document'),
      h('div', { class: 'about' },
        usable ? h('button', { type: 'button', class: 'name ellipsis', title: `Open ${d.name}`, onclick: act('open') }, d.name) : h('span', { class: 'name ellipsis', title: d.name }, d.name),
        h('span', { class: `ellipsis ${d.state === 'failed' ? 'bad' : 'muted'}` }, describe(d)), bar),
      d.state === 'active' && iconButton('pause', `Pause ${d.name}`, act('pause')),
      (d.state === 'paused' || (d.state === 'failed' && d.canResume)) && iconButton('play', `Resume ${d.name}`, act('resume')),
      running && iconButton('close', `Cancel ${d.name}`, act('cancel')),
      usable && iconButton('folder', `Show ${d.name} in folder`, act('show')),
      !running && iconButton('close', `Remove ${d.name} from the list`, act('remove')));
  }

  function draw(): void {
    if (!downloads.length) {
      rows.clear();
      list.replaceChildren(h('div', { class: 'nothing muted' }, 'Files you download appear here.'));
    } else {
      const focus = [...list.querySelectorAll('button')].indexOf(document.activeElement as HTMLButtonElement);
      const next: HTMLElement[] = [];
      for (const d of downloads) {
        const signature = JSON.stringify(d);
        const old = rows.get(d.id);
        const element = old?.signature === signature ? old.element : row(d);
        rows.set(d.id, { element, signature });
        next.push(element);
      }
      list.replaceChildren(...next);
      if (focus >= 0) moveFocus([...list.querySelectorAll('button')].slice(focus), null, 1);
    }
    clear.disabled = !downloads.some(d => d.state !== 'active' && d.state !== 'paused');
  }
  redrawDownloads = draw;
  draw();
  return { element, anchor, align: 'right', focus: true };
}
