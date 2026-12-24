import type { Incoming, Outgoing, Overlays, Requests } from './protocol.js';

declare global {
  interface Window {
    chrome: {
      webview: {
        postMessage(message: Outgoing): void;
        addEventListener(type: 'message', listener: (event: MessageEvent<Incoming>) => void): void;
      };
    };
  }
}

const host = window.chrome.webview;
export const send = (message: Outgoing): void => host.postMessage(message);

type Listener<T extends Incoming['type']> = (message: Extract<Incoming, { type: T }>) => void;
const listeners = new Map<string, ((message: never) => void)[]>();

export function on<T extends Incoming['type']>(type: T, listener: Listener<T>): void {
  const list = listeners.get(type) ?? [];
  list.push(listener as (message: never) => void);
  listeners.set(type, list);
}

const pending = new Map<number, { resolve: (value: unknown) => void; reject: (error: Error) => void }>();
let nextRequest = 1;

export function request<M extends keyof Requests>(method: M, params: Requests[M][0]): Promise<Requests[M][1]> {
  const id = nextRequest++;
  send({ type: 'request', id, method, params });
  return new Promise((resolve, reject) => pending.set(id, { resolve: resolve as (value: unknown) => void, reject }));
}

// Opens something in the overlay above the page. Resolves to null when it is dismissed.
const overlays = new Map<number, (value: unknown) => void>();
let nextTag = 1;

export function openOverlay<K extends keyof Overlays>(kind: K, data: Overlays[K]): Promise<unknown> {
  const tag = nextTag++;
  send({ type: 'overlay', tag, kind, data });
  return new Promise(resolve => overlays.set(tag, resolve));
}

on('overlayResult', ({ tag, value }) => {
  overlays.get(tag)?.(value);
  overlays.delete(tag);
});
on('response', ({ id, result, error }) => {
  const waiting = pending.get(id);
  pending.delete(id);
  if (error !== undefined) waiting?.reject(new Error(error));
  else waiting?.resolve(result);
});

host.addEventListener('message', event => {
  for (const listener of listeners.get(event.data.type) ?? []) listener(event.data as never);
});
