import { send } from './bridge.js';
import { h, hostOf } from './dom.js';
import { icon } from './icons.js';
import type { Page } from './pages.js';
import type { Tab } from './protocol.js';

// COREWEBVIEW2_WEB_ERROR_STATUS
const errors: Record<number, [string, string]> = {
  6: ['cannot be reached', 'The server did not answer.'],
  7: ['took too long to answer', 'The server may be busy or down.'],
  8: ['sent an answer that makes no sense', 'The server broke the rules of HTTP.'],
  9: ['closed the connection', 'The connection ended before the page arrived.'],
  10: ['closed the connection', 'The connection ended before the page arrived.'],
  11: ['cannot be reached', 'This computer looks offline. Check the network connection.'],
  12: ['refused to connect', 'Nothing is answering at this address.'],
  13: ['was not found', 'There is no such address. Check the spelling.'],
  15: ['redirects in circles', 'Clearing the cookies for this site may help.'],
};
const certificateErrors: Record<number, string> = {
  1: 'The certificate belongs to a different site.',
  2: 'The certificate has expired, or is not valid yet. Check that the clock on this computer is right.',
  3: 'The certificate contains errors.',
  4: 'The certificate was revoked by its issuer.',
  5: 'The certificate was not issued by an authority this computer trusts.',
};
const REVOKED = 4;

const date = (seconds: number) => new Date(seconds * 1000).toLocaleDateString(undefined, { dateStyle: 'long' });
const action = (label: string, className: string, onclick: () => void) =>
  h('button', { type: 'button', class: `button ${className}`, onclick }, label);

function errorContent(tab: Tab): Node[] {
  const host = tab.error?.host || hostOf(tab.url) || tab.url;
  const [what, why] = errors[tab.error?.status ?? 0] ?? ['could not be loaded', 'Something went wrong on the way.'];
  return [
    h('h1', {}, h('b', {}, host), ` ${what}`),
    h('p', { class: 'muted' }, why),
    h('div', { class: 'actions' }, action('Try again', 'primary', () => send({ type: 'command', name: 'reload' }))),
  ];
}

function crashContent(): Node[] {
  return [
    h('h1', {}, 'This page crashed'),
    h('p', { class: 'muted' }, 'Your other tabs are still open.'),
    h('div', { class: 'actions' }, action('Reload page', 'primary', () => send({ type: 'command', name: 'reload' }))),
  ];
}

function certificateContent(tab: Tab): Node[] {
  const c = tab.certificate!;
  const details = h('dl', {},
    h('dt', {}, 'Site'), h('dd', {}, c.host),
    ...(c.subject ? [h('dt', {}, 'Issued to'), h('dd', {}, c.subject), h('dt', {}, 'Issued by'), h('dd', {}, c.issuer),
      h('dt', {}, 'Valid'), h('dd', {}, `${date(c.validFrom)} to ${date(c.validTo)}`)] : []));
  return [
    h('h1', {}, 'This connection is not safe'),
    h('p', {}, 'Howl cannot confirm that this is really ', h('b', {}, c.host),
      '. Someone may be impersonating it to read or change what you send, such as passwords, messages or card numbers.'),
    h('p', { class: 'muted' }, certificateErrors[c.status] ?? certificateErrors[5]!),
    h('div', { class: 'actions' },
      action('Leave this page', 'primary', () => send({ type: 'command', name: tab.canGoBack ? 'back' : 'close-tab' }))),
    h('details', {}, h('summary', {}, 'Details'), details,
      c.status === REVOKED
        ? h('p', { class: 'muted' }, 'A revoked certificate cannot be accepted.')
        : h('div', {}, h('p', { class: 'muted' }, 'Continue only if you know exactly why this warning appears. The choice lasts until Howl closes.'),
            action('Continue to the unsafe site', 'danger', () => send({ type: 'proceed' })))),
  ];
}

export function problemPage(): Page {
  const element = h('div', { class: 'problem' });
  let drawn = '';
  return {
    element,
    update(tab) {
      const signature = JSON.stringify([tab.page, tab.url, tab.error, tab.certificate, tab.canGoBack]);
      if (signature === drawn) return;
      drawn = signature;
      const certificate = tab.page === 'certificate' && tab.certificate;
      element.classList.toggle('dangerous', !!certificate);
      element.replaceChildren(h('div', { aria: { role: 'alert' } },
        certificate && icon('warning'),
        ...(certificate ? certificateContent(tab) : tab.page === 'crash' ? crashContent() : errorContent(tab))));
      element.querySelector<HTMLElement>('.primary')?.focus();
    },
  };
}
