import { on, openOverlay, request } from './bridge.js';
import { h } from './dom.js';
import { icon } from './icons.js';
import { updateQuestion } from './offer.js';
import { model } from './ui.js';

// Only there while there is something newer.
export const updateButton = h('button', { type: 'button', id: 'update-button', hidden: true, onclick: () => void offerUpdate() });

// What the button and the menu call it.
export function updateLabel(): string {
  const { state, version } = model.update;
  return state === 'available' ? `Update to Howl ${version}` : state === 'installing' ? 'Updating Howl' : 'Restart to finish the update';
}

export function renderUpdate(): void {
  const { state } = model.update;
  updateButton.hidden = state === 'none';
  if (updateButton.hidden) return;
  updateButton.disabled = state === 'installing';
  updateButton.title = updateLabel();
  updateButton.setAttribute('aria-label', updateLabel());
  updateButton.replaceChildren(icon('update'), h('span', {}, state === 'installing' ? 'Updating' : state === 'ready' ? 'Restart' : 'Update'));
}

export async function offerUpdate(): Promise<void> {
  const { state, version } = model.update;
  if (state === 'none' || state === 'installing') return;
  void request('updateAnswered', {});
  const sure = await openOverlay('confirm', state === 'available' ? updateQuestion(version) : {
    title: 'Restart Howl now?', text: 'Howl closes and opens again with your tabs. Private windows do not come back, and running downloads are cancelled.',
    accept: 'Restart', cancel: 'Not now',
  });
  if (sure === true) await installUpdate();
}

async function installUpdate(): Promise<void> {
  const problem = await request('installUpdate', {});
  if (!problem) return;
  const again = await openOverlay('confirm', { title: 'Howl was not updated', text: problem, accept: 'Try again', cancel: 'Close' });
  if (again === true) await installUpdate();
}

// The answer to the question Howl asked by itself was yes.
on('command', ({ name }) => { if (name === 'install-update') void installUpdate(); });
