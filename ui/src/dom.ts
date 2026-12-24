// Elements are only ever built from nodes and text. There is no innerHTML anywhere, and the
// Trusted Types policy in the Content-Security-Policy keeps it that way.

type Props<K extends keyof HTMLElementTagNameMap> = Partial<Omit<HTMLElementTagNameMap[K], 'style' | 'children'>> & {
  class?: string;
  aria?: Record<string, string>;
  data?: Record<string, string>;
};
export type Child = Node | string | null | undefined | false;

export function h<K extends keyof HTMLElementTagNameMap>(tag: K, props: Props<K> = {}, ...children: Child[]): HTMLElementTagNameMap[K] {
  const element = document.createElement(tag);
  const { class: className, aria, data, ...rest } = props;
  if (className) element.className = className;
  for (const [key, value] of Object.entries(aria ?? {})) element.setAttribute(key === 'role' ? key : `aria-${key}`, value);
  for (const [key, value] of Object.entries(data ?? {})) element.dataset[key] = value;
  Object.assign(element, rest);
  element.append(...children.filter((c): c is Node | string => c !== null && c !== undefined && c !== false));
  return element;
}

// "howl_small" is for places under 64 pixels.
export function logo(name: 'howl' | 'howl_small', className = ''): HTMLImageElement {
  return h('img', { class: `logo ${className}`, src: `${name}.png`, alt: '', draggable: false });
}

export function byId<T extends HTMLElement = HTMLElement>(id: string): T {
  return document.getElementById(id) as T;
}

export function hostOf(url: string): string {
  return URL.parse(url)?.host ?? '';
}

export function formatBytes(bytes: number): string {
  const units = ['B', 'KB', 'MB', 'GB', 'TB'];
  let i = 0;
  while (bytes >= 1000 && i < units.length - 1) {
    bytes /= 1024;
    i++;
  }
  return `${i === 0 || bytes >= 100 ? Math.round(bytes) : bytes.toFixed(1)} ${units[i]}`;
}

// Arrow keys move between the items of a toolbar, list or menu.
export function moveFocus(items: HTMLElement[], current: Element | null, step: number): void {
  if (!items.length) return;
  const index = items.indexOf(current as HTMLElement);
  const next = index < 0 ? (step > 0 ? 0 : items.length - 1) : (index + step + items.length) % items.length;
  items[next]!.focus();
}
