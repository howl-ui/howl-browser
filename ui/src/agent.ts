// Runs inside every page, but in an isolated world: it shares the page's DOM and nothing else.
// The page cannot see this code, its globals or its messages, and cannot replace the functions it
// uses. What the page can do is lie through the DOM, so whatever is reported from here is a hint.
//
// One trap remains in isolated worlds: documents and forms expose elements by name, so
// <img name="querySelector"> shadows document.querySelector here too. Everything on those two is
// therefore called through the prototypes.

interface World {
  howlNotify?: (message: string) => void;
  howlCapture?: boolean; // false in private windows: nothing typed is reported then
  howlAgent?: object;
}

(() => {
  const world = globalThis as World;
  if (world.howlAgent) return;
  const notify = (message: string) => world.howlNotify?.(message);

  const getter = <T>(prototype: object, name: string) => {
    const get = Object.getOwnPropertyDescriptor(prototype, name)!.get!;
    return (target: unknown) => get.call(target) as T;
  };
  const rootOf = getter<Element | null>(Document.prototype, 'documentElement');
  const nameOf = getter<string>(Element.prototype, 'localName');
  const setValue = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value')!.set!;
  const all = (root: ParentNode, selector: string): Element[] => {
    const prototype = root instanceof Document ? Document.prototype : root instanceof Element ? Element.prototype : DocumentFragment.prototype;
    return [...prototype.querySelectorAll.call(root, selector)];
  };
  const attribute = (e: Element, name: string) => (Element.prototype.getAttribute.call(e, name) ?? '').toLowerCase();
  const contains = (a: Node, b: Node | null) => Node.prototype.contains.call(a, b);
  const parentOf = (e: Element): Element | null => {
    const parent = Node.prototype.getRootNode.call(e);
    return getter<Element | null>(Node.prototype, 'parentElement')(e) ?? (parent instanceof ShadowRoot ? parent.host : null);
  };

  // Every input, including those inside the open shadow roots of custom elements.
  function walk(root: ParentNode): HTMLInputElement[] {
    const found: HTMLInputElement[] = [];
    for (const e of all(root, '*')) {
      if (e instanceof HTMLInputElement) found.push(e);
      else if (nameOf(e).includes('-') && e.shadowRoot) found.push(...walk(e.shadowRoot));
    }
    return found;
  }

  // Looking at every element is slow on large pages that never stop changing. So the custom
  // elements are remembered, new parts of the page are searched for more of them once, and the
  // whole page is walked only when one of them really holds an input.
  let custom: Set<Element> | null = null;
  let observer: MutationObserver | null = null;
  let added: Element[] = [];
  function note(records: MutationRecord[]): void {
    for (const r of records) for (const n of r.addedNodes) if (n instanceof Element) added.push(n);
  }
  function inputs(): HTMLInputElement[] {
    if (!observer) return walk(document);
    note(observer.takeRecords());
    const fresh = custom ? added : [rootOf(document)];
    custom ??= new Set();
    added = [];
    for (const part of fresh) {
      if (!part?.isConnected) continue;
      for (const e of [part, ...all(part, '*')]) if (nameOf(e).includes('-')) custom.add(e);
    }
    for (const e of custom) {
      if (!e.isConnected) custom.delete(e);
      else if (e.shadowRoot && walk(e.shadowRoot).length) return walk(document);
    }
    return all(document, 'input').filter(e => e instanceof HTMLInputElement);
  }

  function visible(e: HTMLElement): boolean {
    if (!e.isConnected || !e.checkVisibility({ visibilityProperty: true, contentVisibilityAuto: true } as CheckVisibilityOptions)) return false;
    let { left, top, right, bottom } = e.getBoundingClientRect();
    if (right - left < 16 || bottom - top < 8) return false;
    if (right + scrollX <= 0 || bottom + scrollY <= 0) return false; // parked outside the document
    let opacity = 1;
    for (let p: Element | null = e; p; p = parentOf(p)) {
      const style = getComputedStyle(p);
      opacity *= Number(style.opacity);
      if (p === e || p === rootOf(document) || style.overflow === 'visible') continue;
      const box = Element.prototype.getBoundingClientRect.call(p); // cut off by a container
      left = Math.max(left, box.left);
      top = Math.max(top, box.top);
      right = Math.min(right, box.right);
      bottom = Math.min(bottom, box.bottom);
      if (right - left < 8 || bottom - top < 6) return style.overflow.includes('auto') || style.overflow.includes('scroll');
    }
    if (opacity < 0.3) return false;
    // Under something else? A floating label or icon next to the field may lie over it, as long
    // as the field shows through.
    const x = (left + right) / 2;
    const y = (top + bottom) / 2;
    if (x < 0 || y < 0 || x >= innerWidth || y >= innerHeight) return true; // scrolled out of view
    const hit = Document.prototype.elementFromPoint.call(document, x, y);
    if (!hit || hit === e || contains(hit, e)) return true;
    for (let p: Element | null = e; p; p = parentOf(p)) if (p === hit) return true; // the host of a shadow root
    let wrapper: Element | null = parentOf(e);
    for (let i = 0; i < 2 && wrapper && !contains(wrapper, hit); i++) wrapper = parentOf(wrapper);
    if (!wrapper || !contains(wrapper, hit) || /^(img|video|canvas|iframe|embed|object|input)$/.test(hit.localName)) return false;
    for (let p: Element | null = hit; p && p !== wrapper; p = parentOf(p)) {
      const style = getComputedStyle(p);
      const alpha = /^rgba\(.*, ([\d.]+)\)$/.exec(style.backgroundColor)?.[1];
      if (style.backgroundImage !== 'none' || Number(alpha ?? 1) > 0.3) return false;
    }
    return true;
  }
  const usable = (e: HTMLInputElement) => !e.disabled && !e.readOnly && !e.matches(':disabled') && visible(e);

  // ---- Which field is which

  const isPassword = (e: HTMLInputElement) => e.type === 'password' || attribute(e, 'autocomplete').includes('current-password');
  const isNew = (e: HTMLInputElement) => attribute(e, 'autocomplete').includes('new-password');
  const isText = (e: HTMLInputElement) => ['text', 'email', 'tel', 'url'].includes(e.type) && !isPassword(e);
  function namesUser(e: HTMLInputElement): boolean {
    if (!isText(e)) return false;
    const autocomplete = attribute(e, 'autocomplete');
    if (/\b(username|email|webauthn)\b/.test(autocomplete)) return true;
    if (/search|one-time-code|cc-|name\b|address/.test(autocomplete) || attribute(e, 'role').includes('search')) return false;
    return e.type === 'email' || /user|login|e-?mail|account|identifier|phone/.test(['name', 'id', 'placeholder', 'aria-label'].map(a => attribute(e, a)).join(' '));
  }

  interface Fields { username: HTMLInputElement | null; password: HTMLInputElement | null }
  function find(): Fields {
    const fields = inputs().filter(e => (isPassword(e) || isText(e)) && usable(e));
    const passwords = fields.filter(e => isPassword(e) && !isNew(e));
    const password = passwords.find(e => attribute(e, 'autocomplete').includes('current-password')) ?? passwords[0] ?? null;
    let username: HTMLInputElement | null = null;
    if (password) {
      const before = fields.slice(0, fields.indexOf(password)).filter(e => isText(e) && e.form === password.form);
      username = before.findLast(namesUser) ?? before.at(-1) ?? null;
    } else {
      username = fields.find(namesUser) ?? null;
    }
    return { username, password };
  }

  // ---- Reporting

  let last = '';
  let scheduled = false;
  function report(): void {
    scheduled = false;
    const { username, password } = find();
    const state = `fields:${username ? 1 : 0}${password ? 1 : 0}`;
    if (state === last) return; // the first one always goes out: native code has looked already
    last = state;
    notify(state);
  }
  let pause = 200;
  const schedule = () => {
    if (scheduled) return;
    scheduled = true;
    setTimeout(() => {
      const start = performance.now();
      report();
      pause = Math.min(2000, Math.max(200, (performance.now() - start) * 50)); // at most 2% of the page's time
    }, pause);
  };
  // Native code calls this once it listens.
  let started = false;
  function start(): void {
    last = '';
    schedule();
    if (started) return;
    started = true;
    observer = new MutationObserver(records => {
      note(records);
      schedule();
    });
    observer.observe(document, {
      childList: true, subtree: true, attributes: true, attributeFilter: ['type', 'class', 'style', 'hidden', 'disabled', 'open', 'autocomplete'],
    });
    for (const event of ['focusin', 'load', 'transitionend']) addEventListener(event, schedule, true);
  }

  const toHex = (text: string) => Array.from(new TextEncoder().encode(text), b => b.toString(16).padStart(2, '0')).join('');
  const fromHex = (hex: string) => new TextDecoder().decode(Uint8Array.from(hex.match(/../g) ?? [], b => parseInt(b, 16)));

  // What was typed, reported at the moment the user sends it off. Only real input counts, not
  // events a script made up.
  function sent(form: HTMLFormElement | null): void {
    let fields = inputs();
    if (form && fields.some(e => e.form === form && (isPassword(e) || namesUser(e)))) fields = fields.filter(e => e.form === form);
    const filled = fields.filter(e => isPassword(e) && e.value && visible(e));
    const names = fields.filter(e => isText(e) && e.value);
    if (!filled.length) {
      const name = names.find(e => namesUser(e) && visible(e));
      if (name) notify(`user:u=${toHex(name.value)}`);
      return;
    }
    // Old, new, new again: the one that will be valid from now on is the new one.
    const fresh = filled.find(isNew) ?? filled.find((e, i) => filled.some((o, j) => j < i && o.value === e.value));
    const password = fresh ?? filled[0]!;
    const before = fields.slice(0, fields.indexOf(filled[0]!)).filter(e => isText(e) && e.value);
    const name = names.find(e => attribute(e, 'autocomplete').includes('username')) ?? before.findLast(namesUser) ?? before.at(-1);
    notify(`login:u=${name ? toHex(name.value) : ''},p=${toHex(password.value)}`);
  }
  if (world.howlCapture) {
    const formOf = (e: unknown) => (e instanceof Element ? (Element.prototype.closest.call(e, 'form') as HTMLFormElement | null) : null);
    addEventListener('submit', event => {
      if (event.isTrusted) sent(event.composedPath()[0] as HTMLFormElement);
    }, true);
    addEventListener('keydown', event => {
      const target = event.composedPath()[0];
      if (event.isTrusted && event.key === 'Enter' && target instanceof HTMLInputElement) sent(target.form);
    }, true);
    addEventListener('click', event => {
      const target = event.composedPath()[0];
      if (!event.isTrusted || !(target instanceof Element)) return;
      if (Element.prototype.closest.call(target, 'button, input[type=submit], input[type=image], input[type=button], [role=button], a')) sent(formOf(target));
    }, true);
  }

  // ---- Called by native code, for this one document

  function put(field: HTMLInputElement, value: string): void {
    HTMLElement.prototype.focus.call(field);
    // The prototype's setter, so frameworks that watch their own copy of the value notice the
    // difference when the input event arrives.
    setValue.call(field, value);
    field.dispatchEvent(new InputEvent('input', { bubbles: true, composed: true, inputType: 'insertReplacementText' }));
    field.dispatchEvent(new Event('change', { bubbles: true }));
  }
  const at = (origin: string) => self.origin === origin && location.origin === origin;

  world.howlAgent = {
    start,
    describe() {
      const { username, password } = find();
      return { origin: self.origin === location.origin ? self.origin : '', top: self === top, username: !!username, password: !!password };
    },
    // Returns what was filled. Never submits.
    fill(origin: string, usernameHex: string, passwordHex: string) {
      const done = { username: false, password: false };
      if (!at(origin)) return done;
      const { username } = find();
      if (username && usernameHex) {
        put(username, fromHex(usernameHex));
        done.username = true;
      }
      // The page's own handlers have just run, so nothing found before counts any more.
      const { password } = find();
      if (password && passwordHex && at(origin)) {
        put(password, fromHex(passwordHex));
        done.password = true;
      }
      return done;
    },
  };
})();
