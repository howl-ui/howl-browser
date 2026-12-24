import { on, send } from './bridge.js';
import { byId, h } from './dom.js';
import { iconButton } from './icons.js';
import { activeTab, render } from './ui.js';

const bar = byId('find-bar');
const input = h('input', { class: 'field', type: 'text', placeholder: 'Find in page', spellcheck: false, aria: { label: 'Find in page' } });
const count = h('span', { class: 'count muted', aria: { live: 'polite' } });
bar.append(
  input,
  count,
  iconButton('up', 'Previous (Shift+Enter)', () => find(true)),
  iconButton('chevronDown', 'Next (Enter)', () => find(false)),
  iconButton('close', 'Close (Esc)', () => closeFindBar(true)),
);

function find(backwards: boolean): void {
  send({ type: 'find', text: input.value, backwards });
  if (!input.value) show(-1, 0);
}

function show(index: number, total: number): void {
  count.textContent = !input.value ? '' : total ? `${Math.max(index, 1)} of ${total}` : 'No matches';
  count.classList.toggle('none', !!input.value && !total);
}

export function openFindBar(): void {
  if (activeTab()?.page !== 'web') return;
  const opening = bar.hidden;
  bar.hidden = false;
  if (opening) render();
  input.focus();
  input.select();
  if (opening && input.value) find(false);
}

export function closeFindBar(focusPage: boolean): void {
  if (bar.hidden) return;
  bar.hidden = true;
  if (focusPage) send({ type: 'findClose' });
  render();
}

let typing = 0;
input.addEventListener('input', () => {
  clearTimeout(typing);
  typing = setTimeout(() => find(false), 80);
});
bar.addEventListener('keydown', event => {
  if (event.key === 'Escape') closeFindBar(true);
  else if (event.key === 'Enter' && event.target === input) {
    clearTimeout(typing);
    find(event.shiftKey);
  } else return;
  event.preventDefault();
});
on('find', ({ index, count: total }) => show(index, total));
