// Every message that crosses between native code (window_messages.cpp) and our two documents.

export type PageName = 'web' | 'newtab' | 'settings' | 'history' | 'bookmarks' | 'passwords' | 'error' | 'certificate' | 'crash';
export type Security = 'secure' | 'insecure' | 'local' | 'file' | 'certificate' | 'internal';

export interface Certificate {
  host: string;
  subject: string;
  issuer: string;
  validFrom: number; // Unix seconds
  validTo: number;
  status: number;
}

export interface Tab {
  id: number;
  title: string;
  url: string;
  icon: string; // key of an `icon` message, or ''
  page: PageName;
  loading: boolean;
  audible: boolean;
  muted: boolean;
  pinned: boolean;
  asleep: boolean;
  canGoBack: boolean;
  canGoForward: boolean;
  security: Security;
  blocked: number;
  blockedPopups: number;
  shield: boolean;
  login: 'none' | 'form' | 'frame'; // frame: only in a frame of another site, which is never filled
  zoom: number;
  error?: { status: number; host: string };
  certificate?: Certificate;
}

export interface WindowState {
  type: 'state';
  tabs: Tab[]; // a tab that has not changed is the same object as before
  active: number;
  private: boolean;
  maximized: boolean;
  fullscreen: boolean;
}

export interface Bookmark {
  id: number;
  parent: number;
  folder: boolean;
  title: string;
  url: string;
}
export interface BookmarkImport {
  added: number;
  known: number; // were bookmarked already
  unusable: number;
  error: string; // or ''
}
export const BOOKMARKS_BAR = 1;
export const OTHER_BOOKMARKS = 2;

export type Policy = 'ask' | 'block';
export interface Settings {
  searchEngine: string;
  customSearchUrl: string;
  startup: 'restore' | 'newtab';
  bookmarksBar: boolean;
  snow: boolean;
  downloadFolder: string;
  askDownload: boolean;
  blocking: boolean;
  updateFilters: boolean;
  checkUpdates: boolean;
  suspendMinutes: number;
  smartscreen: boolean;
  offerPasswords: boolean;
  vaultLockMinutes: number;
  breachCheck: boolean;
  camera: Policy;
  microphone: Policy;
  location: Policy;
  notifications: Policy;
  pinnedSites: { title: string; url: string }[];
}

export interface Download {
  id: number;
  name: string;
  host: string;
  total: number;
  received: number;
  state: 'active' | 'paused' | 'complete' | 'cancelled' | 'failed';
  started: number;
  problem: string;
  speed: number;
  canResume: boolean;
  missing: boolean;
}
export interface DownloadSummary {
  active: number;
  progress: number; // 0..1, or -1 when unknown
}

export interface Suggestion {
  kind: 'url' | 'search' | 'history' | 'bookmark';
  url: string;
  title: string;
  engine?: string;
}

export interface HistoryEntry {
  id: number;
  url: string;
  title: string;
  time: number;
}

export interface FilterInfo {
  rules: number;
  updated: number;
  updating: boolean;
}

// A newer version of Howl. "ready" is installed and waits for a restart.
export interface UpdateInfo {
  state: 'none' | 'available' | 'installing' | 'ready';
  version: string;
}

export interface SiteInfo {
  origin: string;
  host: string;
  security: Security;
  permissions: Record<string, boolean>;
  shield: boolean;
  blocking: boolean;
  blockedHosts: { host: string; count: number }[];
  popups: string[];
  certificate: {
    subject: string;
    issuer: string;
    validFrom: number;
    validTo: number;
    protocol: string;
    cipher: string;
  } | null;
}

// What the manager may know about a login without asking for a secret.
export interface Login {
  id: string;
  title: string;
  url: string;
  origin: string;
  username: string;
  siblings: boolean;
  weak: boolean;
  reused: boolean;
  breached: number; // times seen in known breaches, if that was checked
  notes: boolean;
  created: number;
  modified: number;
  used: number;
}
export interface VaultState {
  exists: boolean;
  unlocked: boolean;
  damaged: number;
  helloAvailable: boolean;
  hello: boolean; // only known while unlocked
}
export interface ImportPreview {
  file: string;
  path: string;
  plain: boolean;
  rows: { title: string; url: string; username: string; kind: 'new' | 'duplicate' | 'conflict' | 'invalid' }[]; // the first 500
  new: number;
  duplicate: number;
  conflict: number;
  invalid: number;
}
// One secret, in hexadecimal, so that native code can cut it out of a message without parsing it.
export interface Secret {
  secretHex: string;
}
export interface GeneratorOptions {
  words: number; // 0: characters instead of words
  length: number;
  lower: boolean;
  upper: boolean;
  digits: boolean;
  symbols: boolean;
}

// ---- Requests: method -> [parameters, result]

export interface Requests {
  suggest: [{ text: string }, Suggestion[]];
  icons: [{ hosts: string[] }, Record<string, string>];
  history: [{ search: string; before?: number }, HistoryEntry[]];
  deleteHistory: [{ ids: number[] }, boolean];
  addBookmark: [{ parent: number; folder: boolean; title: string; url: string; index?: number }, number];
  editBookmark: [{ id: number; title: string; url: string; parent?: number }, boolean];
  moveBookmark: [{ id: number; parent: number; index: number }, boolean];
  deleteBookmark: [{ id: number }, boolean];
  bookmarkSources: [Record<string, never>, { id: string; name: string }[]]; // other browsers on this computer
  importBookmarks: [{ source: string }, BookmarkImport | null]; // '' asks for a file; null if none was chosen
  bookmarkAllTabs: [{ title: string }, number];
  setSettings: [Partial<Settings>, Settings];
  engines: [Record<string, never>, { id: string; name: string }[]];
  about: [Record<string, never>, { version: string; engine: string; downloadFolder: string; filters: FilterInfo }];
  sites: [
    Record<string, never>,
    { permissions: { origin: string; kind: string; allowed: boolean }[]; unblocked: string[] },
  ];
  setPermission: [{ origin: string; kind: string; allowed: boolean | null }, boolean];
  setBlocking: [{ host: string; enabled: boolean; reload?: boolean }, boolean];
  download: [{ id: number; action: 'pause' | 'resume' | 'cancel' | 'open' | 'show' | 'remove' }, boolean];
  clearDownloads: [Record<string, never>, boolean];
  openDownloadFolder: [Record<string, never>, boolean];
  defaultBrowser: [Record<string, never>, boolean];
  clearData: [{ kinds: Record<string, boolean>; minutes: number }, boolean];
  updateFilters: [Record<string, never>, { ok: boolean; filters: FilterInfo }];
  checkUpdate: [Record<string, never>, boolean]; // whether GitHub answered; an `update` message has the news
  updateAnswered: [Record<string, never>, null]; // the user saw the offer, so Howl does not ask by itself any more
  installUpdate: [Record<string, never>, string]; // what went wrong, or ''
  chooseHomePicture: [Record<string, never>, string]; // what was wrong with the file, or ''
  removeHomePicture: [Record<string, never>, boolean];
  chooseFolder: [Record<string, never>, string | null];
  siteInfo: [Record<string, never>, SiteInfo | null];
  vaultState: [Record<string, never>, VaultState];
  vaultUnlock: [Record<string, never>, boolean]; // native dialog; creates the vault the first time
  vaultLock: [Record<string, never>, boolean];
  vaultList: [Record<string, never>, Login[]];
  vaultSave: [
    {
      id?: string; title: string; url: string; username: string; siblings: boolean;
      hasPassword: boolean; passwordHex?: string; hasNotes: boolean; notesHex?: string;
    },
    string,
  ];
  vaultDelete: [{ id: string }, boolean];
  vaultReveal: [{ id: string; notes: boolean }, Secret];
  vaultShown: [Record<string, never>, boolean]; // keeps the window out of screenshots
  vaultHide: [Record<string, never>, boolean];
  vaultCopy: [{ id: string; username: boolean }, boolean];
  vaultCopyText: [{ passwordHex: string }, boolean];
  vaultGenerate: [GeneratorOptions, Secret];
  vaultChangeMaster: [Record<string, never>, boolean];
  vaultRotate: [Record<string, never>, boolean];
  vaultHello: [{ on: boolean }, boolean];
  vaultImport: [Record<string, never>, ImportPreview | null];
  vaultImportCommit: [{ conflicts: 'skip' | 'replace' | 'both' }, number];
  vaultImportCancel: [Record<string, never>, boolean];
  vaultExport: [{ plain: boolean }, boolean];
  vaultBreaches: [Record<string, never>, number];
}

// ---- Overlay contents

export interface Rect {
  x: number;
  y: number;
  width: number;
  height: number;
}
export interface MenuItem {
  id?: string;
  label?: string;
  icon?: string; // glyph name
  image?: string; // data URL, or the name of a built-in picture
  shortcut?: string;
  enabled?: boolean;
  checked?: boolean;
  separator?: boolean;
  heading?: boolean; // a label that cannot be chosen
  children?: MenuItem[];
}
export interface FormField {
  name: string;
  label: string;
  value: string;
  options?: { value: string; label: string }[];
}
export interface Overlays {
  menu: { items: MenuItem[]; anchor?: Rect; point?: [number, number]; width?: number }; // `point` is in physical pixels
  suggest: { items: Suggestion[]; icons: Record<string, string>; selected: number; anchor: Rect };
  form: { title: string; fields: FormField[]; accept: string; remove?: string; anchor?: Rect };
  confirm: { title: string; text: string; accept: string; cancel: string };
  site: { anchor: Rect };
  shield: { anchor: Rect };
  downloads: { anchor: Rect };
  toast: { text: string };
  logins: { origin: string; items: { id: string; title: string; username: string; origin: string }[]; anchor: Rect };
}
export interface SaveLoginPrompt {
  origin: string;
  username: string;
  update: boolean;
}
export interface PermissionPrompt {
  origin: string;
  kind: string;
  private: boolean;
}

// ---- Native -> documents

export type Incoming =
  | (Omit<WindowState, 'tabs'> & { tabs: (Tab | number)[] }) // an id stands for a tab that has not changed
  | { type: 'icon'; key: string; url: string }
  | { type: 'settings'; settings: Settings }
  | { type: 'bookmarks'; items: Bookmark[] }
  | { type: 'homePicture'; url: string } // a data URL, or ''
  | { type: 'inUse'; on: boolean } // whether this is the window the user works in
  | ({ type: 'vault' } & VaultState)
  | ({ type: 'update' } & UpdateInfo)
  | { type: 'downloads'; items: Download[]; summary: DownloadSummary }
  | { type: 'downloadStarted'; private: boolean }
  | { type: 'response'; id: number; result?: unknown; error?: string }
  | { type: 'command'; name: string; tab?: number }
  | { type: 'pageFocused' }
  | { type: 'find'; index: number; count: number }
  | { type: 'overlayResult'; tag: number; value: unknown }
  | { type: 'open'; token: number; kind: keyof Overlays; data: unknown }
  | { type: 'close'; token: number }
  | { type: 'prompt'; id: number; kind: string; data: unknown };

// ---- Documents -> native

export type PixelRect = [number, number, number, number]; // x, y, width, height in physical pixels

export type Outgoing =
  | { type: 'ready' }
  | { type: 'request'; id: number; method: keyof Requests; params: unknown }
  | { type: 'command'; name: string }
  // from the browser UI
  | { type: 'layout'; top: number; caption: number; interactive: PixelRect[]; maximize: PixelRect }
  | { type: 'submit'; text: string; newTab?: boolean }
  | { type: 'open'; url: string; newTab?: boolean; background?: boolean }
  | { type: 'activateTab' | 'closeTab'; id: number }
  | { type: 'moveTab'; id: number; index: number }
  | { type: 'tabAction'; id: number; action: string }
  | { type: 'minimize' | 'maximize' | 'close' }
  | { type: 'find'; text: string; backwards?: boolean }
  | { type: 'fillLogin'; anchor: Rect; direct: boolean }
  | { type: 'findClose' | 'focusPage' | 'closeOverlay' | 'proceed' }
  | { type: 'overlay'; tag: number; kind: keyof Overlays; data: unknown }
  // from the overlay
  | { type: 'panel'; rect: PixelRect | null; focus: boolean; token: number; prompt: number; moved?: boolean }
  | { type: 'result'; token: number; value: unknown }
  | { type: 'promptResult'; id: number; value: unknown };
