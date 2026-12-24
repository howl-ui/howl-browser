// Pages and files for the end-to-end tests. "localhost" and "127.0.0.1" act as two sites.
import { readFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createServer as createSecureServer } from 'node:https';

const login = (inner = '', extra = '') => `<title>Login</title><form id=f action=/welcome method=post>
  <input id=u name=username autocomplete=username><input id=p type=password name=password autocomplete=current-password>${inner}
  <button id=go>Log in</button></form>${extra}`;

const pages = {
  '/login': login(),
  '/welcome': '<title>Welcome</title><p>You are in.</p>',
  '/login-wrong': login().replace('/welcome', '/login-again'),
  '/login-again': login('', '<p>Wrong password</p>'),
  '/step1': '<title>Step 1</title><form action=/step2><input id=u type=email name=identifier autocomplete=username><button id=go>Next</button></form>',
  '/step2': '<title>Step 2</title><form action=/welcome method=post><input id=p type=password name=password><button id=go>Log in</button></form>',
  // A page that keeps its own copy of each value, the way React does, and never navigates.
  '/spa': `<title>App</title><div id=root></div><script>
    const state = { u: '', p: '' }; window.state = state;
    const root = document.getElementById('root');
    const track = (e, key) => {
      const real = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value');
      let seen = ''; // React's value tracker: a change that this copy already knows is no change
      Object.defineProperty(e, 'value', { get() { return real.get.call(this); }, set(v) { seen = v; real.set.call(this, v); }, configurable: true });
      root.addEventListener('input', event => { if (event.target === e && e.value !== seen) { seen = e.value; state[key] = e.value; } });
    };
    const show = () => {
      root.innerHTML = '<input id=u name=email type=email><input id=p type=password><div role=button id=go>Log in</div>';
      track(document.getElementById('u'), 'u'); track(document.getElementById('p'), 'p');
      document.getElementById('go').onclick = async () => { await fetch('/second'); state.sent = state.u + '/' + state.p; root.innerHTML = '<h1>Dashboard</h1>'; history.pushState({}, '', '/spa?in'); };
    };
    show();
  </script>`,
  // Notes everything that ever arrives, and pulls the password field away while the name is filled.
  '/greedy': `<title>Greedy</title><form><input id=u name=username autocomplete=username><input id=p type=password></form><script>
    window.got = []; for (const t of ['message', 'input', 'change', 'focus', 'keydown', 'submit']) addEventListener(t, e => got.push([t, e.target.id, e.target.value, e.data]), true);
    document.getElementById('u').addEventListener('input', () => { document.getElementById('p').style.opacity = 0; });
  </script>`,
  // Everything a page can reach has been replaced before the form exists. Calls from `decide` are
  // left out: that is the script in tab.cpp that picks a background color, in the page's own world.
  '/tampered': `<title>Tampered</title><script>
    window.stolen = []; window.calls = [];
    const steal = name => function (...a) { if (!new Error().stack.includes('at decide')) window.calls.push(name); return name === 'querySelectorAll' ? [] : null; };
    for (const [o, names] of [[Document.prototype, ['querySelector', 'querySelectorAll', 'getElementById', 'elementFromPoint']],
      [Element.prototype, ['querySelectorAll', 'getAttribute', 'closest', 'getBoundingClientRect', 'checkVisibility']],
      [EventTarget.prototype, ['dispatchEvent']], [Array.prototype, ['map', 'filter', 'find', 'push']], [String.prototype, ['match', 'padStart', 'includes']]])
      for (const n of names) { const real = o[n]; o[n] = n === 'push' || n === 'map' || n === 'filter' || n === 'find' || n === 'match' || n === 'padStart' || n === 'includes'
        ? function (...a) { try { if (new Error().stack.includes('howl')) window.calls.push(n); } catch {} return real.apply(this, a); } : steal(n); }
    window.TextEncoder = window.TextDecoder = window.MutationObserver = function () { window.calls.push('constructor'); };
    for (const n of ['howlNotify', 'howlAgent', 'howlCapture'])
      Object.defineProperty(window, n, { get() { window.calls.push(n); }, set(v) { window.stolen.push(v); }, configurable: false });
    JSON.parse = JSON.stringify = steal('JSON');
  </script>${login()}`,
  // Elements whose names shadow the methods of document and form, in every world.
  '/clobbered': `<title>Clobbered</title>${['querySelector', 'querySelectorAll', 'documentElement', 'elementFromPoint', 'body', 'location']
    .map(n => `<img name=${n}>`).join('')}${login(['querySelectorAll', 'elements', 'closest', 'getAttribute', 'parentElement', 'contains'].map(n => `<input type=hidden name=${n}>`).join(''))}`,
  '/hidden': `<title>Hidden</title><form><input id=u name=username autocomplete=username>
    <input class=h type=password style="display:none"><input class=h type=password style="visibility:hidden">
    <input class=h type=password style="opacity:0.01"><div style="opacity:0"><input class=h type=password></div>
    <input class=h type=password style="position:absolute;left:-5000px"><input class=h type=password style="width:1px;height:1px;padding:0;border:0">
    <div style="width:0;height:0;overflow:hidden"><input class=h type=password></div><input class=h type=password disabled><input class=h type=password readonly>
    <fieldset disabled><input class=h type=password></fieldset>
    <div style="position:relative;width:200px;height:30px"><input class=h type=password style="position:absolute;inset:0"><div style="position:absolute;inset:0;background:#fff">cover</div></div></form>`,
  '/shadow': `<title>Shadow</title><login-box></login-box><script>customElements.define('login-box', class extends HTMLElement { connectedCallback() {
    this.attachShadow({ mode: 'open' }).innerHTML = '<input id=u autocomplete=username><input id=p type=password><button>Go</button>'; } })</script>`,
  // A login inside nested custom elements that arrive after the page has settled.
  '/late-shadow': `<title>Late shadow</title><body><p>wait</p><script>
    customElements.define('inner-login', class extends HTMLElement { connectedCallback() { this.attachShadow({ mode: 'open' }).innerHTML = '<input id=u autocomplete=username><input id=p type=password>'; } });
    customElements.define('outer-box', class extends HTMLElement { connectedCallback() { this.attachShadow({ mode: 'open' }).innerHTML = '<inner-login></inner-login>'; } });
    setTimeout(() => { const d = document.createElement('div'); d.innerHTML = '<section><outer-box></outer-box></section>'; document.body.append(d); }, 900);
    setTimeout(() => { document.querySelector('div').remove(); }, 4000);
  </script></body>`,
  '/late': `<title>Late</title><script>setTimeout(() => { document.body.innerHTML = '<input id=u name=user><input id=p type=password>'; }, 700)</script><body></body>`,
  '/plain': '<title>Plain</title><p>Dark text on whatever the browser provides.</p>',
  '/dark': '<title>Dark</title><style>html{background:#000;color:#fff}</style><p>dark</p>',
  '/second': '<title>Second</title><p>second page</p>',
  '/scheme': '<title>Scheme</title><script>document.title=matchMedia("(prefers-color-scheme: dark)").matches?"dark":"light"</script>',
  '/evil-title': '<title>&lt;img src=x onerror=alert(1)&gt;</title><p>x</p>',
  '/opener': `<title>Opener</title><script>onmessage=e=>{document.title='got '+e.data}</script>
    <a id=blank target=_blank href=/second>blank</a><a id=file target=_blank href=/slow.bin>file</a>`,
  '/child': `<title>Child</title><script>opener.postMessage('token','*');setTimeout(close,300)</script>`,
  '/media': '<title>Media</title><p>media</p>',
  '/unsaved': `<title>Unsaved</title><script>onbeforeunload=e=>{e.preventDefault()}</script><p>draft</p>`,
  '/tone': '<title>Tone</title><p>tone</p>',
  '/bridge': '<title>Bridge</title><p>bridge</p>',
};

export function serve() {
  const seen = [];
  const handle = (request, response) => {
    const url = new URL(request.url, 'http://x');
    // /frame?http://other/login puts any page into a frame.
    if (url.pathname === '/frame') {
      response.setHeader('Content-Type', 'text/html; charset=utf-8');
      return response.end(`<title>Frame</title><p>outer</p><iframe id=i width=600 height=300 src="${decodeURIComponent(url.search.slice(1))}"></iframe>`);
    }
    seen.push(url.pathname);
    if (pages[url.pathname]) {
      response.setHeader('Content-Type', 'text/html; charset=utf-8');
      if (url.pathname === '/plain') response.setHeader('Set-Cookie', 'visited=1; Max-Age=86400');
      return response.end(pages[url.pathname]);
    }
    if (url.pathname === '/redirect') return response.writeHead(302, { Location: '/second' }).end();
    if (url.pathname === '/hang') return undefined; // never answers
    if (url.pathname === '/abort') return request.socket.destroy();
    if (url.pathname === '/missing') return response.writeHead(404, { 'Content-Type': 'text/html' }).end('<title>Own 404</title>custom not found');
    if (url.pathname === '/file.txt') {
      response.writeHead(200, { 'Content-Type': 'application/octet-stream', 'Content-Disposition': 'attachment; filename="file.txt"', 'Content-Length': 5 });
      return response.end('hello');
    }
    if (url.pathname === '/slow.bin') { // 4 MB at about 1 MB/s, resumable
      const total = 4 << 20;
      const from = Number(/bytes=(\d+)/.exec(request.headers.range ?? '')?.[1] ?? 0);
      response.writeHead(from ? 206 : 200, {
        'Content-Type': 'application/octet-stream', 'Accept-Ranges': 'bytes', ETag: '"v1"', 'Content-Length': total - from,
        'Content-Disposition': 'attachment; filename="slow.bin"', ...(from && { 'Content-Range': `bytes ${from}-${total - 1}/${total}` }),
      });
      let sent = from;
      const timer = setInterval(() => {
        const size = Math.min(65536, total - sent);
        if (size) response.write(Buffer.alloc(size, 7));
        sent += size;
        if (sent >= total) { clearInterval(timer); response.end(); }
      }, 60);
      return response.on('close', () => clearInterval(timer));
    }
    return response.writeHead(204).end();
  };
  const pem = readFileSync(new URL('self-signed.pem', import.meta.url)); // trusted by nobody
  const servers = [createServer(handle), createSecureServer({ key: pem, cert: pem }, handle)];
  return Promise.all(servers.map(s => new Promise(resolve => s.listen(0, '127.0.0.1', () => resolve(s.address().port)))))
    .then(([port, securePort]) => ({ port, securePort, seen, close: () => servers.forEach(s => s.close()) }));
}
