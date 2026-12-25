import type { Overlays } from './protocol.js';

// The same question whether Howl asks by itself or after a click.
export const updateQuestion = (version: string): Overlays['confirm'] => ({
  title: `Update to Howl ${version}?`,
  text: 'Howl downloads it from GitHub, closes and opens again with your tabs. Private windows do not come back, and text you typed into a page is lost.',
  accept: 'Update and restart',
  cancel: 'Not now',
});
