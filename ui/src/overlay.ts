import { on, send } from './bridge.js';
import { type Child, h, moveFocus } from './dom.js';
import { icon, siteIcon, type IconName } from './icons.js';
import { downloadsPanel, loginsPanel, permissionPanel, saveLoginPanel, shieldPanel, sitePanel } from './panels.js';
import { updateQuestion } from './offer.js';
import type { FormField, MenuItem, Overlays, PermissionPrompt, PixelRect, Rect, SaveLoginPrompt } from './protocol.js';

// This document covers the whole window but native code shows only the part taken by `panel`,
// so everything outside it stays with the page below.

export interface Surface {
  element: HTMLElement;
  anchor?: Rect; // hangs below this
  align?: 'left' | 'right';
  point?: [number, number]; // or opens at this
  place?: 'center' | 'bottom' | 'top-left';
  focus: boolean;
}

interface Showing extends Surface {
  token: number; // of an `open` message, or 0
  prompt: number; // of a `prompt` message, or 0
}

let panel: Showing | null = null; // a menu or panel
let prompt: Showing | null = null; // waits behind it until answered
let shown: Showing | null = null;

function current(): Showing | null {
  return panel ?? prompt;
}

const MARGIN = 8;

function position(s: Showing): PixelRect {
  const { element } = s;
  element.style.maxHeight = `${innerHeight - 2 * MARGIN}px`;
  element.style.maxWidth = `${innerWidth - 2 * MARGIN}px`;
  if (s.anchor && element.classList.contains('suggest')) element.style.width = `${s.anchor.width}px`;
  const { width, height } = element.getBoundingClientRect();
  let x = MARGIN;
  let y = MARGIN;
  if (s.point) {
    x = s.point[0] / devicePixelRatio;
    y = s.point[1] / devicePixelRatio;
    if (x + width > innerWidth - MARGIN) x -= width;
    if (y + height > innerHeight - MARGIN) y = Math.max(MARGIN, innerHeight - MARGIN - height);
  } else if (s.anchor) {
    x = s.align === 'right' ? s.anchor.x + s.anchor.width - width : s.anchor.x;
    y = s.anchor.y + s.anchor.height + 4;
    const room = innerHeight - MARGIN - y;
    if (height > room) element.style.maxHeight = `${Math.max(120, room)}px`;
  } else if (s.place === 'center') {
    x = (innerWidth - width) / 2;
    y = Math.max(MARGIN, (innerHeight - height) / 3);
  } else if (s.place === 'bottom') {
    x = (innerWidth - width) / 2;
    y = innerHeight - height - 48;
  } else {
    y = 92; // below the tabs and the toolbar
  }
  x = Math.max(MARGIN, Math.min(x, innerWidth - MARGIN - width));
  // Whole pixels keep the text sharp and the native clip exact.
  const scale = devicePixelRatio;
  const left = Math.round(x * scale);
  const top = Math.round(y * scale);
  element.style.left = `${left / scale}px`;
  element.style.top = `${top / scale}px`;
  const box = element.getBoundingClientRect();
  return [left, top, Math.ceil(box.width * scale), Math.ceil(box.height * scale)];
}

let lastRect = '';
function report(): void {
  const s = shown;
  if (!s) return;
  const rect = position(s);
  const key = `${s.token} ${s.prompt} ${rect}`;
  if (key === lastRect) return;
  const moved = lastRect.startsWith(`${s.token} ${s.prompt} `);
  lastRect = key;
  send({ type: 'panel', rect, focus: s.focus, token: s.token, prompt: s.prompt, moved });
}
const observer = new ResizeObserver(report);

function refresh(): void {
  const next = current();
  if (next === shown) return;
  observer.disconnect();
  shown = next;
  lastRect = '';
  document.body.replaceChildren(...(next ? [next.element] : []));
  if (!next) {
    send({ type: 'panel', rect: null, focus: false, token: 0, prompt: 0 });
    return;
  }
  position(next);
  if (next.focus) (next.element.querySelector<HTMLElement>('[autofocus]') ?? next.element.querySelector<HTMLElement>('input, button, select'))?.focus();
  // Native code reveals the panel once it has been drawn, never before.
  requestAnimationFrame(() => {
    report();
    observer.observe(next.element);
  });
}
addEventListener('resize', () => { lastRect = ''; report(); });

function finish(token: number, value: unknown): void {
  if (panel?.token !== token) return;
  panel = null;
  send({ type: 'result', token, value });
  refresh();
}

on('open', ({ token, kind, data }) => {
  const done = (value: unknown) => finish(token, value);
  const build: { [K in keyof Overlays]: (d: Overlays[K], done: (value: unknown) => void) => Surface } = {
    menu, suggest, form, confirm, toast,
    site: sitePanel, shield: shieldPanel, downloads: downloadsPanel, logins: loginsPanel,
  };
  const surface = (build[kind] as (d: unknown, done: (value: unknown) => void) => Surface)(data, done);
  // Replacing the suggestion list in place avoids a flicker on every keystroke.
  panel = { ...surface, token, prompt: 0 };
  refresh();
});
on('close', ({ token }) => {
  if (panel?.token !== token) return;
  panel = null;
  refresh();
});
on('prompt', ({ id, kind, data }) => {
  if (!id) prompt = null;
  else {
    const done = (value: unknown) => {
      if (prompt?.prompt !== id) return;
      prompt = null;
      refresh();
      send({ type: 'promptResult', id, value });
    };
    const surface = kind === 'permission' ? permissionPanel(data as PermissionPrompt, done)
      : kind === 'login' ? saveLoginPanel(data as SaveLoginPrompt, done)
      : kind === 'update' ? confirm(updateQuestion((data as { version: string }).version), done) : confirm(data as Overlays['confirm'], done);
    // These two come by themselves, so they must not catch what is being typed.
    prompt = { ...surface, focus: surface.focus && kind !== 'default' && kind !== 'update', token: 0, prompt: id };
  }
  refresh();
});

document.addEventListener('keydown', event => {
  if (event.key === 'Escape' && panel) {
    event.preventDefault();
    const { token } = panel;
    finish(token, null);
  }
});

// Tab stays inside a panel.
document.addEventListener('keydown', event => {
  if (event.key !== 'Tab' || !shown) return;
  const items = [...shown.element.querySelectorAll<HTMLElement>('button:not(:disabled), input, select, summary, a')].filter(e => e.offsetParent && e.tabIndex >= 0);
  event.preventDefault();
  moveFocus(items, document.activeElement, event.shiftKey ? -1 : 1);
});

// ---- Menu

function menu({ items, anchor, point, width }: Overlays['menu'], done: (value: unknown) => void): Surface {
  const element = h('div', { class: 'panel menu', aria: { role: 'menu' } });
  if (width) element.style.width = `${width}px`;

  function fill(list: MenuItem[], back?: () => void): void {
    const icons = list.some(i => i.icon || i.image);
    const rows: Child[] = list.map(item => {
      if (item.separator) return h('hr');
      if (item.heading) return h('div', { class: 'heading muted' }, item.label ?? '');
      const open = () => {
        if (item.children) fill(item.children, () => fill(list, back));
        else done(item.id);
      };
      return h('button', {
        type: 'button', disabled: item.enabled === false, tabIndex: -1,
        aria: { role: item.checked === undefined ? 'menuitem' : 'menuitemcheckbox', ...(item.children && { haspopup: 'menu' }), ...(item.checked !== undefined && { checked: String(item.checked) }) },
        onclick: open, onpointermove: event => (event.currentTarget as HTMLElement).focus({ preventScroll: true }),
      },
        icons && h('span', { class: 'slot' }, item.image ? siteIcon(item.image) : item.icon ? icon(item.icon as IconName) : null),
        h('span', { class: 'label ellipsis' }, item.label ?? ''),
        item.shortcut ? h('span', { class: 'muted shortcut' }, item.shortcut) : null,
        item.checked ? icon('check') : null,
        item.children ? icon('chevronRight') : null);
    });
    if (back) rows.unshift(h('button', { type: 'button', tabIndex: -1, aria: { role: 'menuitem' }, onclick: back }, icon('chevronLeft'), h('span', { class: 'label' }, 'Back')), h('hr'));
    element.replaceChildren(...rows.filter((r): r is Node => r instanceof Node));
    element.scrollTop = 0;
    element.onkeydown = event => {
      const buttons = [...element.querySelectorAll<HTMLElement>('button:not(:disabled)')];
      const focused = document.activeElement as HTMLElement;
      if (event.key === 'ArrowDown') moveFocus(buttons, focused, 1);
      else if (event.key === 'ArrowUp') moveFocus(buttons, focused, -1);
      else if (event.key === 'Home') buttons[0]?.focus();
      else if (event.key === 'End') buttons.at(-1)?.focus();
      else if (event.key === 'ArrowRight' && focused.getAttribute('aria-haspopup')) focused.click();
      else if (event.key === 'ArrowLeft' && back) back();
      else if (event.key.length === 1 && event.key !== ' ' && !event.ctrlKey && !event.altKey) {
        const after = buttons.indexOf(focused) + 1;
        [...buttons.slice(after), ...buttons.slice(0, after)]
          .find(b => b.querySelector('.label')?.textContent?.toLowerCase().startsWith(event.key.toLowerCase()))?.focus();
      } else return;
      event.preventDefault();
    };
    if (element.isConnected) element.querySelector<HTMLElement>('button:not(:disabled)')?.focus();
  }
  fill(items);
  return { element, focus: true, ...(anchor && { anchor, align: anchor.x > innerWidth / 2 ? 'right' : 'left' }), ...(point && { point }) };
}

// ---- Address suggestions. The focus stays in the address bar, which also handles the keys.

function suggest({ items, icons, selected, anchor }: Overlays['suggest'], done: (value: unknown) => void): Surface {
  const glyph: Record<string, IconName> = { url: 'globe', search: 'search', history: 'history', bookmark: 'bookmark' };
  const element = h('div', { class: 'panel suggest', aria: { role: 'listbox', label: 'Suggestions' } },
    ...items.map((item, index) => {
      const title = item.kind === 'url' ? item.title || item.url : item.title || item.url;
      const detail = item.kind === 'search' ? `Search ${item.engine}` : item.title ? item.url.replace(/^https:\/\//, '').replace(/\/$/, '') : 'Open address';
      return h('div', {
        class: 'suggestion', aria: { role: 'option', selected: String(index === selected) },
        onpointerdown: event => {
          event.preventDefault();
          if (event.button === 0) done(index);
        },
      }, icons[item.url] ? siteIcon(icons[item.url]) : icon(glyph[item.kind]!), h('span', { class: 'ellipsis title' }, title), h('span', { class: 'muted ellipsis' }, detail));
    }));
  return { element, anchor, focus: false };
}

// ---- Dialogs

function form({ title, fields, accept, remove, anchor }: Overlays['form'], done: (value: unknown) => void): Surface {
  const controls = fields.map((field: FormField) => {
    const control = field.options
      ? h('select', { name: field.name }, ...field.options.map(o => h('option', { value: o.value }, o.label)))
      : h('input', { class: 'field', type: 'text', name: field.name, spellcheck: false, autocomplete: 'off' });
    control.value = field.value;
    return { name: field.name, control, element: h('label', {}, h('span', { class: 'muted' }, field.label), control) };
  });
  controls[0]?.control.setAttribute('autofocus', '');
  const element = h('form', {
    class: 'panel dialog', aria: { role: 'dialog', label: title },
    onsubmit: (event: SubmitEvent) => {
      event.preventDefault();
      done(Object.fromEntries(controls.map(c => [c.name, c.control.value])));
    },
  }, h('div', { class: 'title' }, h('h1', {}, title)), ...controls.map(c => c.element),
    h('div', { class: 'actions' },
      remove ? h('button', { type: 'button', class: 'button start', onclick: () => done('remove') }, remove) : null,
      h('button', { type: 'button', class: 'button', onclick: () => done(null) }, 'Cancel'),
      h('button', { type: 'submit', class: 'button primary' }, accept)));
  return { element, focus: true, place: 'center', ...(anchor && { anchor, align: 'right' as const }) };
}

function confirm({ title, text, accept, cancel }: Overlays['confirm'], done: (value: unknown) => void): Surface {
  const element = h('div', { class: 'panel dialog', aria: { role: 'alertdialog', label: title } },
    h('div', { class: 'title' }, h('div', {}, h('h1', {}, title), h('p', { class: 'muted' }, text))),
    h('div', { class: 'actions' },
      h('button', { type: 'button', class: 'button', onclick: () => done(false) }, cancel),
      h('button', { type: 'button', class: 'button primary', onclick: () => done(true) }, accept)));
  element.addEventListener('keydown', event => {
    if (event.key === 'Escape') done(false);
  });
  return { element, focus: true, place: 'center' };
}

function toast({ text }: Overlays['toast'], done: (value: unknown) => void): Surface {
  setTimeout(() => done(null), Math.max(2500, text.length * 60)); // time to read it
  return { element: h('div', { class: 'panel toast', aria: { role: 'status' } }, text), focus: false, place: 'bottom' };
}


send({ type: 'ready' });
