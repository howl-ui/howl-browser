import { h } from './dom.js';

// Segoe Fluent Icons, which ships with Windows 11.
const glyphs = {
  add: 0xe710, back: 0xe72b, bookmark: 0xe734, bookmarked: 0xe735, camera: 0xe722, check: 0xe73e, chevronDown: 0xe70d,
  chevronLeft: 0xe76b, chevronRight: 0xe76c, clipboard: 0xe77f, close: 0xe711, delete: 0xe74d, document: 0xe8a5,
  download: 0xe896, edit: 0xe70f, folder: 0xe8b7, folderOpen: 0xe838, font: 0xe8d2, forward: 0xe72a, globe: 0xe774,
  history: 0xe81c, info: 0xe946, location: 0xe81d, lock: 0xe72e, maximize: 0xe922, menu: 0xe712, microphone: 0xe720,
  minimize: 0xe921, more: 0xe712, mute: 0xe74f, notifications: 0xea8f, pause: 0xe769, pin: 0xe718, play: 0xe768,
  popup: 0xe8a7, private: 0xe727, reload: 0xe72c,
  contact: 0xe77b, copy: 0xe8c8, dice: 0xe8b1, export: 0xede1, hide: 0xed1a, import: 0xe8b5, key: 0xe8d7, show: 0xe7b3, unlock: 0xe785,
  restore: 0xe923, search: 0xe721, settings: 0xe713, shield: 0xea18,
  sleep: 0xe708, sound: 0xe767, up: 0xe70e, update: 0xe895, warning: 0xe7ba, windowClose: 0xe8bb, windows: 0xe7c4, music: 0xe8d6,
} as const;
export type IconName = keyof typeof glyphs;

export function icon(name: IconName): HTMLSpanElement {
  return h('span', { class: 'icon', aria: { hidden: 'true' } }, String.fromCharCode(glyphs[name]));
}

export function iconButton(name: IconName, label: string, onclick: (event: MouseEvent) => void, className = ''): HTMLButtonElement {
  return h('button', { class: `icon-button ${className}`, type: 'button', title: label, aria: { label }, onclick }, icon(name));
}

// A site's icon, or a globe until (or unless) there is one.
export function siteIcon(url: string | undefined): HTMLElement {
  return url ? h('img', { class: 'site-icon', src: url, alt: '', draggable: false }) : icon('globe');
}
