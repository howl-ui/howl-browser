// Starts Howl with a throwaway profile and drives it over the DevTools protocol.
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

export const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

export async function until(what, check, timeout = 15000) {
  const end = Date.now() + timeout;
  for (;;) {
    const value = await check();
    if (value) return value;
    if (Date.now() > end) throw new Error(`timed out waiting until ${what}`);
    await sleep(60);
  }
}

class Target {
  #socket; #next = 1; #waiting = new Map();
  events = [];
  static async open(info) {
    const t = new Target();
    t.info = info;
    t.#socket = new WebSocket(info.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => { t.#socket.onopen = resolve; t.#socket.onerror = reject; });
    t.#socket.onmessage = ({ data }) => {
      const message = JSON.parse(data);
      if (message.id) { t.#waiting.get(message.id)?.(message); t.#waiting.delete(message.id); }
      else t.events.push(message);
    };
    t.#socket.onclose = () => { for (const done of t.#waiting.values()) done({ error: { message: 'closed' } }); };
    return t;
  }
  call(method, params = {}) {
    if (this.#socket.readyState !== 1) return Promise.resolve({ error: { message: 'closed' } });
    const id = this.#next++;
    return new Promise(resolve => {
      this.#waiting.set(id, resolve);
      this.#socket.send(JSON.stringify({ id, method, params }));
    });
  }
  async eval(expression, userGesture = false) {
    const { result, error } = await this.call('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture });
    if (error) throw new Error(error.message);
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text);
    return result.result.value;
  }
  close() { this.#socket.close(); }
}

export class Browser {
  constructor(exe, { profile, port = 9400 + Math.floor(Math.random() * 500) } = {}) {
    this.exe = exe;
    this.port = port;
    this.profile = profile ?? mkdtempSync(join(tmpdir(), 'howl-e2e-'));
  }
  async start(...args) {
    this.process = spawn(this.exe, [`--data-dir=${this.profile}`, ...args], {
      env: { ...process.env, HOWL_TEST_ARGUMENTS: `--remote-debugging-port=${this.port} --host-resolver-rules="MAP *.prospect-test.com 127.0.0.1"` }, stdio: 'ignore',
    });
    this.exited = new Promise(resolve => this.process.on('exit', code => resolve(code)));
    this.ui = await this.target('howl.invalid/index.html');
    this.overlay = await this.target('howl.invalid/overlay.html');
    await until('the first state arrives', () => this.state().catch(() => null));
  }
  async list() {
    try { return await (await fetch(`http://127.0.0.1:${this.port}/json`)).json(); } catch { return []; }
  }
  // `skip` leaves out targets that were there before.
  async target(part, skip = []) {
    const info = await until(`a target for ${part} exists`, async () => (await this.list()).find(t => t.url.includes(part) && !skip.includes(t.id)));
    return Target.open(info);
  }
  send(message) { return this.ui.eval(`window.chrome.webview.postMessage(${JSON.stringify(message)})`); }
  command(name) { return this.send({ type: 'command', name }); }
  state() { return this.ui.eval(`import('/ui.js').then(m => m.model.state)`); }
  async tab() { const s = await this.state(); return s.tabs.find(t => t.id === s.active); }
  request(method, params = {}) {
    return this.ui.eval(`import('/bridge.js').then(m => m.request(${JSON.stringify(method)}, ${JSON.stringify(params)}))`);
  }
  async go(text) {
    await this.send({ type: 'submit', text });
    return until(`${text} is loaded`, async () => {
      const t = await this.tab();
      return !t.loading && t.url.includes(text.replace(/^\w+:\/\//, '').replace(/\/$/, '')) ? t : null;
    }, 30000);
  }
  async openTab(text) { await this.command('new-tab'); await sleep(150); return this.go(text); }
  panel() { return this.overlay.eval('document.querySelector(".panel")?.innerText ?? ""'); }
  // Input the page cannot tell from a keyboard and a mouse (isTrusted is true).
  async type(page, selector, text) {
    await page.eval(`document.querySelector(${JSON.stringify(selector)}).focus()`);
    await page.call('Input.insertText', { text });
  }
  async click(page, selector) {
    const [x, y] = await page.eval(`(() => { const r = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]; })()`);
    for (const type of ['mousePressed', 'mouseReleased']) await page.call('Input.dispatchMouseEvent', { type, x, y, button: 'left', clickCount: 1 });
  }
  clickPanel(label) {
    return this.overlay.eval(`(() => { const b = [...document.querySelectorAll('.panel button')].find(b => b.innerText.includes(${JSON.stringify(label)}) || b.title.includes(${JSON.stringify(label)}));
      if (!b) throw new Error('no button ${label}'); b.click(); return true; })()`, true);
  }
  async quit() {
    await this.command('quit').catch(() => {});
    return Promise.race([this.exited, sleep(10000).then(() => { throw new Error('did not exit'); })]);
  }
  kill() { this.process.kill(); }
  clean() { rmSync(this.profile, { recursive: true, force: true, maxRetries: 20, retryDelay: 250 }); }
}
