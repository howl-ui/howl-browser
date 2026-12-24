import { request } from './bridge.js';
import { h } from './dom.js';
import { icon, iconButton } from './icons.js';
import type { GeneratorOptions, Secret } from './protocol.js';

// Strings in JavaScript cannot be wiped. What this module can do is to keep only one secret at a
// time, only while it is on the screen, and never put one anywhere else.

export const REVEAL_MS = 30000;

export function toHex(text: string): string {
  return Array.from(new TextEncoder().encode(text), b => b.toString(16).padStart(2, '0')).join('');
}
export function fromHex({ secretHex }: Secret): string {
  return new TextDecoder().decode(Uint8Array.from(secretHex.match(/../g) ?? [], b => parseInt(b, 16)));
}

// At most one secret is visible in the whole document.
let hideCurrent: (() => void) | null = null;
let timer = 0;

export function hideSecret(): void {
  clearTimeout(timer);
  const hide = hideCurrent;
  hideCurrent = null;
  if (!hide) return;
  hide();
  void request('vaultHide', {});
}
// Registers what is now on the screen; `hide` has to remove it.
export function showSecret(hide: () => void): void {
  if (hideCurrent) {
    clearTimeout(timer);
    hideCurrent();
  }
  hideCurrent = hide;
  timer = setTimeout(hideSecret, REVEAL_MS);
}

// ---- Generator, used by the manager on its own and inside the editor

export function generator(use?: (password: string) => void): { element: HTMLElement; clear(): void } {
  const options: GeneratorOptions = { words: 0, length: 20, lower: true, upper: true, digits: true, symbols: true };
  let words = 6;
  let value = '';
  const output = h('output', { class: 'secret generated', aria: { label: 'Generated password' } });
  const problem = h('p', { class: 'bad', hidden: true, aria: { role: 'alert' } });
  const size = h('input', { type: 'range', min: '8', max: '128', value: '20', aria: { label: 'Length' } });
  const sizeText = h('span', { class: 'size' });
  const kind = h('select', { aria: { label: 'Kind of password' } }, h('option', { value: 'characters' }, 'Characters'), h('option', { value: 'words' }, 'Words'));
  const boxes = ([['lower', 'a-z'], ['upper', 'A-Z'], ['digits', '0-9'], ['symbols', '!?&%']] as const).map(([name, label]) => {
    const box = h('input', { type: 'checkbox', checked: true });
    box.onchange = () => {
      options[name] = box.checked;
      void make();
    };
    return h('label', { class: 'check' }, box, label);
  });
  const classes = h('div', { class: 'classes' }, ...boxes);

  const clear = () => {
    value = '';
    output.textContent = '\u2022'.repeat(20);
  };
  async function make(): Promise<void> {
    sizeText.textContent = options.words ? `${words} words` : `${options.length} characters`;
    classes.hidden = options.words > 0;
    problem.hidden = true;
    try {
      const made = fromHex(await request('vaultGenerate', { ...options }));
      showSecret(clear);
      output.textContent = value = made;
    } catch (error) {
      clear();
      problem.textContent = (error as Error).message.replace(/^./, c => c.toUpperCase());
      problem.hidden = false;
    }
  }
  kind.onchange = () => {
    const passphrase = kind.value === 'words';
    options.words = passphrase ? words : 0;
    size.min = passphrase ? '4' : '8';
    size.max = passphrase ? '12' : '128';
    size.value = String(passphrase ? words : options.length);
    void make();
  };
  size.oninput = () => {
    if (options.words) options.words = words = Number(size.value);
    else options.length = Number(size.value);
    void make();
  };
  const copy = h('button', { type: 'button', class: 'button', onclick: async () => {
    if (!value) await make();
    await request('vaultCopyText', { passwordHex: toHex(value) });
    copy.lastChild!.textContent = 'Copied for 30 s';
    setTimeout(() => { copy.lastChild!.textContent = 'Copy'; }, 2000);
  } }, icon('copy'), 'Copy');
  const element = h('div', { class: 'generator' },
    h('div', { class: 'line' }, output, iconButton('reload', 'Another one', () => void make())), problem,
    h('div', { class: 'line' }, kind, size, sizeText), classes,
    h('div', { class: 'actions' }, use ? h('button', { type: 'button', class: 'button primary', onclick: async () => {
      if (!value) await make();
      use(value);
    } }, 'Use this password') : null, copy));
  void make();
  return { element, clear };
}
