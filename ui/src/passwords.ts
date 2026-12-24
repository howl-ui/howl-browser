import { siteIcons } from './bookmarksbar.js';
import { openOverlay, request, send } from './bridge.js';
import { h, hostOf } from './dom.js';
import { icon, iconButton, siteIcon } from './icons.js';
import { rectOf } from './menus.js';
import type { Page } from './pages.js';
import type { ImportPreview, Login } from './protocol.js';
import { fromHex, generator, hideSecret, showSecret, toHex } from './secrets.js';
import { model } from './ui.js';

const DOTS = '\u2022'.repeat(10);
const date = (time: number) => new Date(time).toLocaleDateString(undefined, { dateStyle: 'medium' });

export function passwordsPage(): Page {
  const element = h('div', { class: 'content passwords' });
  let shown = '';
  let refresh: (() => void) | null = null;

  const card = (title: string, text: (string | Node)[], action: string) => {
    const problem = h('p', { class: 'bad', hidden: true, aria: { role: 'alert' } });
    const button = h('button', { type: 'button', class: 'button primary', onclick: async () => {
      button.disabled = true;
      problem.hidden = true;
      try {
        await request('vaultUnlock', {});
      } catch (error) {
        problem.textContent = (error as Error).message;
        problem.hidden = false;
      }
      button.disabled = false;
    } }, action);
    return h('div', { class: 'vault-card' }, h('h1', {}, title), ...text.map(t => h('p', { class: 'muted' }, t)), button, problem);
  };

  function update(): void {
    const { exists, unlocked } = model.vault;
    const view = unlocked ? 'manager' : exists ? 'locked' : 'none';
    if (view === shown) return refresh?.();
    shown = view;
    refresh = null;
    hideSecret();
    if (view === 'manager') {
      const manager = drawManager();
      refresh = manager.refresh;
      element.replaceChildren(manager.element);
      manager.refresh();
    } else if (view === 'locked') {
      element.replaceChildren(card('Passwords are locked', ['Enter the master password in the window that opens.'], 'Unlock'));
    } else {
      element.replaceChildren(card('Keep your logins here', [
        'Howl stores logins in a vault on this computer, encrypted with a master password that only you know.',
        'Nobody can reset it. If you forget the master password, everything in the vault is lost.',
      ], 'Create a vault'));
    }
  }
  return { element, update, leave: hideSecret };
}

function drawManager(): { element: HTMLElement; refresh(): void } {
  let logins: Login[] = [];
  let version = -1;
  let editing = false;
  const search = h('input', { class: 'field', type: 'search', placeholder: 'Search passwords', spellcheck: false, aria: { label: 'Search passwords' } });
  const more = iconButton('more', 'More', () => void showMore());
  const notice = h('p', { class: 'notice', hidden: true, aria: { role: 'status' } });
  const summary = h('p', { class: 'muted summary' });
  const list = h('div', { class: 'list' });
  const body = h('div', {}, notice, summary, list);
  const element = h('div', {},
    h('header', {}, h('h1', {}, 'Passwords'), search,
      h('button', { type: 'button', class: 'button', onclick: () => edit(null) }, 'Add'),
      h('button', { type: 'button', class: 'button', onclick: () => void request('vaultLock', {}) }, icon('lock'), 'Lock'), more),
    body);

  const say = (text: string) => {
    notice.textContent = text;
    notice.hidden = !text;
  };
  const failed = (error: unknown) => say((error as Error).message);

  async function showMore(): Promise<void> {
    const choice = await openOverlay('menu', {
      anchor: rectOf(more),
      items: [
        { id: 'generator', label: 'Password generator', icon: 'dice' },
        ...(model.settings?.breachCheck ? [{ id: 'breaches', label: 'Check for known breaches', icon: 'shield' }] : []),
        { separator: true },
        { id: 'import', label: 'Import', icon: 'import' },
        { id: 'export', label: 'Export encrypted', icon: 'export' },
        { id: 'export-plain', label: 'Export without encryption', icon: 'warning' },
        { separator: true },
        { id: 'settings', label: 'Password settings', icon: 'settings' },
      ],
    });
    if (choice === 'generator') showGenerator();
    else if (choice === 'settings') send({ type: 'command', name: 'settings' });
    else if (choice === 'import') {
      say('');
      await request('vaultImport', {}).then(preview => preview && showImport(preview), failed);
    } else if (choice === 'export' || choice === 'export-plain') {
      const plain = choice === 'export-plain';
      await request('vaultExport', { plain }).then(done => {
        if (done) say(plain ? 'Exported. The file is not protected: delete it as soon as it has done its job.' : 'Exported. The file opens only with the password you chose.');
      }, failed);
    } else if (choice === 'breaches') {
      say('Checking. Only the first five characters of each password\u2019s SHA-1 hash are sent.');
      await request('vaultBreaches', {}).then(found => say(found ? `${found} of your passwords ${found === 1 ? 'is' : 'are'} known from breaches. Change them.` : 'None of your passwords is known from a breach.'), failed);
    }
  }

  function showImport(preview: ImportPreview): void {
    editing = true;
    const kinds = { new: 'New', duplicate: 'Already saved', conflict: 'Other password', invalid: 'Not usable' };
    const conflicts = h('select', {}, h('option', { value: 'skip' }, 'Keep the saved ones'), h('option', { value: 'replace' }, 'Replace them'), h('option', { value: 'both' }, 'Keep both'));
    const cancel = async () => {
      await request('vaultImportCancel', {}).catch(() => {});
      back();
    };
    const commit = async () => {
      try {
        const count = await request('vaultImportCommit', { conflicts: conflicts.value as 'skip' });
        back();
        say(`${count} ${count === 1 ? 'login' : 'logins'} imported.` + (preview.plain ? ` ${preview.path} still holds these passwords for anyone to read. Delete it now and empty the recycle bin.` : ''));
      } catch (error) {
        back();
        failed(error);
      }
    };
    body.replaceChildren(h('section', { class: 'import' }, h('h2', {}, `Import from ${preview.file}`),
      h('p', {}, `${preview.new} new, ${preview.duplicate} already saved, ${preview.conflict} with another password, ${preview.invalid} not usable.`),
      preview.conflict ? h('label', { class: 'check' }, 'Logins that are saved with another password', conflicts) : null,
      preview.plain ? h('p', { class: 'bad' }, 'This file is not encrypted. Delete it after the import, and empty the recycle bin.') : null,
      h('div', { class: 'actions' }, h('button', { type: 'button', class: 'button primary', onclick: () => void commit() }, 'Import'), h('button', { type: 'button', class: 'button', onclick: () => void cancel() }, 'Cancel')),
      h('div', { class: 'list' }, ...preview.rows.map(r => h('div', { class: 'row' }, h('span', { class: 'ellipsis' }, r.title || r.url || 'No name'), h('span', { class: 'muted ellipsis' }, r.username),
        h('span', { class: r.kind === 'invalid' || r.kind === 'conflict' ? 'flag' : 'muted kind' }, kinds[r.kind]))))));
  }

  function back(): void {
    hideSecret();
    editing = false;
    body.replaceChildren(notice, summary, list);
    refresh();
    search.focus();
  }

  function showGenerator(): void {
    say('');
    hideSecret();
    editing = true;
    body.replaceChildren(h('section', { class: 'editor' }, h('h2', {}, 'Password generator'), generator().element,
      h('div', { class: 'actions' }, h('button', { type: 'button', class: 'button', onclick: back }, 'Back'))));
  }

  // ---- List

  function draw(): void {
    const terms = search.value.toLowerCase().split(/\s+/).filter(Boolean);
    const found = logins.filter(l => terms.every(t => `${l.title} ${l.username} ${l.url}`.toLowerCase().includes(t)));
    const weak = logins.filter(l => l.weak).length;
    const reused = logins.filter(l => l.reused).length;
    summary.textContent = !logins.length ? '' : `${logins.length} ${logins.length === 1 ? 'login' : 'logins'}` +
      (weak ? `, ${weak} weak` : '') + (reused ? `, ${reused} reused` : '');
    const iconOf = siteIcons(found.map(l => l.url), draw);
    list.replaceChildren(...found.map(l => row(l, iconOf(l.url))));
    if (!found.length) {
      list.append(h('p', { class: 'muted empty' }, terms.length ? 'No logins match.' : 'Logins you save appear here.'));
    }
  }

  function row(login: Login, image: string | undefined): HTMLElement {
    const secret = h('span', { class: 'secret muted' }, DOTS);
    const toggle = iconButton('show', `Show the password for ${login.title}`, async () => {
      if (secret.dataset.open) return hideSecret();
      try {
        const text = fromHex(await request('vaultReveal', { id: login.id, notes: false }));
        showSecret(() => {
          secret.textContent = DOTS;
          delete secret.dataset.open;
          toggle.replaceChildren(icon('show'));
        });
        secret.textContent = text;
        secret.dataset.open = 'yes';
        toggle.replaceChildren(icon('hide'));
      } catch (error) {
        failed(error);
      }
    }, 'small');
    const copy = (username: boolean) => () =>
      void request('vaultCopy', { id: login.id, username }).then(() => say(username ? 'User name copied.' : 'Password copied. It leaves the clipboard in 30 seconds.'), failed);
    return h('div', { class: 'row login' },
      h('button', { type: 'button', class: 'link', title: login.url, onclick: () => edit(login) },
        siteIcon(image), h('span', { class: 'names' }, h('span', { class: 'ellipsis' }, login.title), h('span', { class: 'muted ellipsis' }, login.username || 'No user name'))),
      login.breached > 0 && h('span', { class: 'flag', title: `Seen ${login.breached.toLocaleString()} times in known breaches` }, 'Breached'),
      login.weak && h('span', { class: 'flag', title: 'Short, common or repetitive' }, 'Weak'),
      login.reused && h('span', { class: 'flag', title: 'Another login has the same password' }, 'Reused'),
      secret, toggle,
      iconButton('copy', `Copy the password for ${login.title}`, copy(false), 'small'),
      iconButton('contact', `Copy the user name for ${login.title}`, copy(true), 'small'));
  }

  // ---- Editor

  function edit(login: Login | null): void {
    say('');
    hideSecret();
    editing = true;
    const title = h('input', { class: 'field', type: 'text', value: login?.title ?? '', autocomplete: 'off', spellcheck: false });
    const url = h('input', { class: 'field', type: 'text', value: login?.url ?? '', autocomplete: 'off', spellcheck: false, placeholder: 'https://example.com' });
    const username = h('input', { class: 'field', type: 'text', value: login?.username ?? '', autocomplete: 'off', spellcheck: false });
    const password = h('input', { class: 'field secret', type: 'password', autocomplete: 'off', spellcheck: false, placeholder: login ? 'Unchanged' : '' });
    const notes = h('textarea', { class: 'field', rows: 3, spellcheck: false, hidden: !!login?.notes });
    const siblings = h('button', { type: 'button', class: 'switch', aria: { role: 'switch', checked: String(login?.siblings ?? false), label: 'Also offer on other subdomains' } });
    siblings.onclick = () => siblings.setAttribute('aria-checked', String(siblings.getAttribute('aria-checked') !== 'true'));
    let changedPassword = !login;
    let changedNotes = !login;
    password.oninput = () => { changedPassword = true; };
    notes.oninput = () => { changedNotes = true; };

    // What is stored is fetched only on request, and leaves the page with everything else.
    const mask = () => {
      password.type = 'password';
      if (!changedPassword) password.value = '';
      show.replaceChildren(icon('show'));
    };
    const show = iconButton('show', 'Show or hide the password', async () => {
      if (password.type === 'text') return hideSecret();
      if (login && !changedPassword) {
        try {
          const text = fromHex(await request('vaultReveal', { id: login.id, notes: false }));
          showSecret(mask);
          password.value = text;
        } catch (error) {
          return failed(error);
        }
      } else {
        await request('vaultShown', {});
        showSecret(mask);
      }
      password.type = 'text';
      show.replaceChildren(icon('hide'));
    });
    const showNotes = h('button', { type: 'button', class: 'button', hidden: !login?.notes, onclick: async () => {
      const text = fromHex(await request('vaultReveal', { id: login!.id, notes: true }));
      showSecret(() => {
        if (changedNotes) return;
        notes.value = '';
        notes.hidden = true;
        showNotes.hidden = false;
      });
      notes.value = text;
      notes.hidden = false;
      showNotes.hidden = true;
    } }, 'Show notes');

    const slot = h('div');
    const generate = iconButton('dice', 'Generate a password', () => {
      if (slot.firstChild) {
        hideSecret();
        return slot.replaceChildren();
      }
      slot.replaceChildren(generator(made => {
        hideSecret();
        slot.replaceChildren();
        password.value = made;
        changedPassword = true;
      }).element);
    });
    const problem = h('p', { class: 'bad', hidden: true, aria: { role: 'alert' } });
    const save = async (event: SubmitEvent) => {
      event.preventDefault();
      try {
        await request('vaultSave', {
          ...(login && { id: login.id }), title: title.value, url: url.value, username: username.value,
          siblings: siblings.getAttribute('aria-checked') === 'true',
          hasPassword: changedPassword, ...(changedPassword && { passwordHex: toHex(password.value) }),
          hasNotes: changedNotes, ...(changedNotes && { notesHex: toHex(notes.value) }),
        });
        password.value = notes.value = '';
        back();
      } catch (error) {
        problem.textContent = (error as Error).message;
        problem.hidden = false;
      }
    };
    const remove = async () => {
      const sure = await openOverlay('confirm', { title: 'Delete this login?', text: `${login!.title}, ${login!.username || 'no user name'}. This cannot be undone.`, accept: 'Delete', cancel: 'Cancel' });
      if (sure !== true) return;
      await request('vaultDelete', { id: login!.id }).then(back, failed);
    };
    const field = (label: string, ...controls: HTMLElement[]) => h('label', {}, h('span', { class: 'muted' }, label), h('div', { class: 'line' }, ...controls));
    body.replaceChildren(notice, h('form', { class: 'editor', onsubmit: save as unknown as () => void },
      h('h2', {}, login ? login.title : 'Add a login'),
      field('Site', url), field('Name', title), field('User name', username), field('Password', password, show, generate), slot,
      h('div', { class: 'setting' }, h('div', { class: 'text' }, h('span', {}, 'Also offer on other subdomains'),
        h('p', { class: 'muted' }, 'Off: only on exactly this address. On: also on login.example.com when saved for www.example.com.')), siblings),
      h('div', { class: 'notes' }, h('span', { class: 'muted' }, 'Notes'), showNotes, notes),
      login && h('p', { class: 'muted' }, `Added ${date(login.created)}. Password changed ${date(login.modified)}.` + (login.used ? ` Last used ${date(login.used)}.` : '')),
      problem,
      h('div', { class: 'actions' }, h('button', { type: 'submit', class: 'button primary' }, 'Save'), h('button', { type: 'button', class: 'button', onclick: back }, 'Cancel'),
        login && h('button', { type: 'button', class: 'button danger', onclick: () => void remove() }, 'Delete'),
        login && h('button', { type: 'button', class: 'button', onclick: () => send({ type: 'open', url: login.url, newTab: true }) }, `Open ${hostOf(login.url)}`))));
    (login ? username : url).focus();
  }

  function refresh(): void {
    if (editing || version === model.vaultVersion) return;
    version = model.vaultVersion;
    if (model.vault.damaged) {
      say(`${model.vault.damaged} ${model.vault.damaged === 1 ? 'entry is' : 'entries are'} damaged or missing. The vault can be read and exported, but not changed. Restore it from a backup if you have one.`);
    }
    request('vaultList', {}).then(found => {
      logins = found;
      draw();
    }, failed);
  }
  search.addEventListener('input', draw);
  queueMicrotask(() => search.focus());
  return { element, refresh };
}
