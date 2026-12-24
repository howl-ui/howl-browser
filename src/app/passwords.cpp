#include "app/app.h"  // brings in passwords.h

#include <wtsapi32.h>

#include <algorithm>

#include "app/password_dialog.h"
#include "app/resources.h"
#include "core/passwords.h"

namespace howl {

static App& app() { return App::Get(); }

static constexpr UINT kRevealMs = 30000, kClipboardMs = 30000;
static constexpr int kDeriveMs = 1000;
static constexpr size_t kMinMaster = 12;  // characters

void Passwords::Start(const std::filesystem::path& data, HWND messages) {
  vault_ = std::make_unique<Vault>(data / L"vault.db");
  WTSRegisterSessionNotification(messages, NOTIFY_FOR_THIS_SESSION);
  RegisterSuspendResumeNotification(messages, DEVICE_NOTIFY_WINDOW_HANDLE);
  // Each profile has a key of its own.
  std::string folder = Lower(Narrow(data.wstring()));
  hello_name_ = L"HowlBrowser vault " + Widen(HashHex(folder.data(), folder.size()));
  hello::Available([this](bool yes) {
    hello_available_ = yes;
    if (yes) Changed();
  });
}

json Passwords::State() {
  return {{"type", "vault"}, {"exists", vault_->exists()}, {"unlocked", unlocked()}, {"damaged", vault_->damaged()},
          {"helloAvailable", hello_available_}, {"hello", unlocked() && vault_->Hello().has_value()}};
}
void Passwords::Changed() {
  app().Broadcast(State());
  if (!unlocked() || ticking_) return;
  ticking_ = true;
  app().After(2000, [this] { Tick(); });
}

// ---- Locking

void Passwords::Lock() {
  PasswordDialog::CancelOpen();
  if (clipboard_) ClearClipboard(clipboard_);
  if (!unlocked()) return;
  vault_->Lock();
  import_.clear();
  breached_.clear();
  breach_run_++;
  shown_++;
  for (auto& w : app().windows()) w->HideFromCapture(false);
  Changed();
}

// Idle means no input to Howl: typing in another program does not keep the vault open.
void Passwords::Tick() {
  ticking_ = false;
  if (!unlocked()) return;
  DWORD process = 0;
  HWND front = GetForegroundWindow();
  GetWindowThreadProcessId(front, &process);
  LASTINPUTINFO input{sizeof input};
  // A minimised window can stay "in front" when nothing else takes over.
  if (process == GetCurrentProcessId() && !IsIconic(front) && GetLastInputInfo(&input))
    last_activity_ = (std::max)(last_activity_, NowMs() - (int64_t)(GetTickCount() - input.dwTime));
  if (NowMs() - last_activity_ >= app().settings().vault_lock_minutes * 60000ll) return Lock();
  ticking_ = true;
  app().After(2000, [this] { Tick(); });
}

// ---- Dialogs

// Slows down someone guessing at this keyboard. It does nothing against a copied file, where only
// the key derivation and the password itself count.
void Passwords::Failed() {
  failures_++;
  if (failures_ >= 3) not_before_ = NowMs() + (std::min)(60, 1 << (std::min)(failures_ - 2, 6)) * 1000ll;
}
int Passwords::WaitMs() const { return (int)(std::max<int64_t>)(0, not_before_ - NowMs()); }

static size_t Characters(const SecureBytes& s) {
  return (size_t)std::count_if(s.view().begin(), s.view().end(), [](char c) { return ((unsigned char)c & 0xC0) != 0x80; });
}
static std::wstring CheckNew(const SecureBytes& password, const SecureBytes& again) {
  if (Characters(password) < kMinMaster) return L"Use at least 12 characters. Four or five unrelated words work well.";
  if (IsWeakPassword(password.view())) return L"This password is easy to guess. Try four or five unrelated words.";
  if (!password.Equals(again)) return L"The two passwords are not the same.";
  return L"";
}

bool Passwords::AskCreate(HWND owner) {
  KdfParams params;
  std::optional<SecretKey> key;
  PasswordDialog d;
  d.title = L"Create your password vault";
  d.text = L"Choose a master password. It encrypts every login you save, and only you know it.";
  d.warning =
      L"There is no way to recover it. If you forget the master password, everything in the vault is lost. Write it down and "
      L"keep it somewhere safe.";
  d.fields = {L"Master password", L"Master password again"};
  d.accept = L"Create vault";
  d.busy = L"Measuring this computer and creating the vault";
  d.check = [](auto& p) { return CheckNew(p[0], p[1]); };
  d.work = [&](auto& p) {
    params = KdfParams::Calibrate(kDeriveMs);
    key = DeriveKey(p[0], params);
  };
  d.finish = [&] { vault_->Create(params, *key); };
  return d.Run(owner) == PasswordDialog::Result::Done;
}

PasswordDialog::Result Passwords::AskUnlock(HWND owner, bool offer_hello) {
  KdfParams params = vault_->Params();  // refuses unsafe headers before anything is typed
  std::optional<SecretKey> key;
  PasswordDialog d;
  d.title = L"Unlock passwords";
  d.fields = {L"Master password"};
  d.accept = L"Unlock";
  if (offer_hello) d.alternative = L"Use Windows Hello";
  d.busy = L"Unlocking";
  d.check = [](auto& p) { return p[0].empty() ? std::wstring(L"Enter the master password.") : std::wstring(); };
  d.work = [&](auto& p) { key = DeriveKey(p[0], params); };
  d.finish = [&] {
    try {
      vault_->Unlock(*key);
      failures_ = 0;
    } catch (const VaultError& e) {
      if (e.problem == VaultProblem::WrongPassword) Failed();
      throw;
    }
  };
  d.wait_ms = [this] { return WaitMs(); };
  return d.Run(owner);
}

void Passwords::Unlock(HWND owner, bool password_only, std::function<void(bool)> then) {
  if (!IsWindow(owner)) return then(false);
  try {
    if (unlocked()) return then(true);
    if (!vault_->exists()) return then(AskCreate(owner));
    std::optional<Vault::HelloWrap> hello;
    if (hello_available_) hello = vault_->Hello();
    if (!hello || password_only) {
      auto result = AskUnlock(owner, hello.has_value());
      if (result != PasswordDialog::Result::Alternative) return then(result == PasswordDialog::Result::Done);
    }
    // Reached with Hello set up. Whatever goes wrong with it, the master password remains.
    hello::Sign(owner, hello_name_, hello->challenge, [this, owner, then](std::optional<SecretKey> secret, std::string problem) {
      try {
        if (secret && !unlocked()) vault_->UnlockWithHello(*secret);
      } catch (const VaultError& e) {
        problem = e.what();
      }
      if (unlocked()) return then(true);
      if (!problem.empty()) MessageBoxW(owner, Widen(problem).c_str(), L"Howl", MB_ICONINFORMATION);
      Unlock(owner, true, then);
    });
  } catch (const VaultError& e) {
    MessageBoxW(owner, Widen(e.what()).c_str(), L"Howl", MB_ICONERROR);
    then(false);
  }
}

void Passwords::WhenUnlocked(HWND owner, std::function<void(bool)> then) {
  if (unlocked()) return then(true);
  // Posted, because the dialog runs a message loop of its own.
  app().Post([this, owner, then] {
    Unlock(owner, false, [this, then](bool ok) {
      if (ok) {
        last_activity_ = NowMs();
        Changed();
      }
      then(ok);
    });
  });
}

void Passwords::SwitchHello(HWND owner, bool on, Reply reply) {
  if (!on) {
    vault_->DisableHello();
    hello::Delete(hello_name_);
    Changed();
    return reply.value(true);
  }
  app().Post([this, owner, reply] {
    try {
      auto key = AskMaster(owner, L"Turn on Windows Hello",
                           L"Afterwards your face, fingerprint or PIN opens the vault on this computer. The master password "
                           L"keeps working, and you still need it elsewhere.",
                           L"", L"Continue");
      if (!key) return reply.value(false);
    } catch (const std::exception& e) {
      return reply.fail(e.what());
    }
    Vault::HelloWrap wrap;
    RandomBytes(wrap.challenge.data(), wrap.challenge.size());
    hello::Create(owner, hello_name_, wrap.challenge, [this, wrap, reply](std::optional<SecretKey> secret, std::string problem) {
      if (!secret) return problem.empty() ? reply.value(false) : reply.fail(problem);
      try {
        vault_->EnableHello(wrap, *secret);
      } catch (const std::exception& e) {
        return reply.fail(e.what());
      }
      Changed();
      reply.value(true);
    });
  });
}

std::optional<SecretKey> Passwords::AskMaster(HWND owner, const std::wstring& title, const std::wstring& text,
                                              const std::wstring& warning, const std::wstring& accept) {
  KdfParams params = vault_->Params();
  std::optional<SecretKey> key;
  PasswordDialog d;
  d.title = title;
  d.text = text;
  d.warning = warning;
  d.fields = {L"Master password"};
  d.accept = accept;
  d.busy = L"Checking";
  d.check = [](auto& p) { return p[0].empty() ? std::wstring(L"Enter the master password.") : std::wstring(); };
  d.work = [&](auto& p) { key = DeriveKey(p[0], params); };
  d.finish = [&] {
    try {
      vault_->Verify(*key);
      failures_ = 0;
    } catch (const VaultError& e) {
      if (e.problem == VaultProblem::WrongPassword) Failed();
      throw;
    }
  };
  d.wait_ms = [this] { return WaitMs(); };
  if (d.Run(owner) != PasswordDialog::Result::Done) return std::nullopt;
  return key;
}

bool Passwords::ChangeMaster(HWND owner) {
  KdfParams old_params = vault_->Params(), params;
  std::optional<SecretKey> old_key, key;
  PasswordDialog d;
  d.title = L"Change the master password";
  d.text = L"Copies of the vault made before the change can still be opened with the old password.";
  d.warning = L"There is no way to recover a forgotten master password.";
  d.fields = {L"Current master password", L"New master password", L"New master password again"};
  d.accept = L"Change";
  d.busy = L"Changing the master password";
  d.check = [](auto& p) { return p[0].empty() ? std::wstring(L"Enter the current master password.") : CheckNew(p[1], p[2]); };
  d.work = [&](auto& p) {
    old_key = DeriveKey(p[0], old_params);
    params = KdfParams::Calibrate(kDeriveMs);
    key = DeriveKey(p[1], params);
  };
  d.finish = [&] {
    try {
      vault_->ChangePassword(*old_key, params, *key);
      failures_ = 0;
    } catch (const VaultError& e) {
      if (e.problem == VaultProblem::WrongPassword) Failed();
      throw;
    }
  };
  d.wait_ms = [this] { return WaitMs(); };
  return d.Run(owner) == PasswordDialog::Result::Done;
}

// ---- Filling

static BrowserWindow* WindowOf(HWND hwnd) {
  for (auto& w : app().windows())
    if (w->hwnd() == hwnd) return w.get();
  return nullptr;
}

void Passwords::StartFill(BrowserWindow* window, const json& anchor, bool direct) {
  Tab* tab = window->active();
  if (!tab || !tab->agent()) return window->Toast("There is no login form here");
  if (tab->SecurityState() == "certificate")
    return window->Toast("Howl does not fill logins on pages with certificate errors");
  if (tab->agent()->forms() == PageAgent::Forms::OtherSite)
    return window->Toast("The login form belongs to another site, so Howl does not fill it");
  if (tab->agent()->forms() != PageAgent::Forms::Usable || tab->LoginPageOrigin().empty())
    return window->Toast("There is no login form here");
  if (!vault_->exists()) return window->Command("passwords");
  HWND hwnd = window->hwnd();
  WhenUnlocked(hwnd, [this, hwnd, id = tab->id(), anchor, direct](bool ok) {
    // Unlocking takes a while, so the page is looked at again from the start.
    BrowserWindow* w = WindowOf(hwnd);
    Tab* t = w ? w->active() : nullptr;
    if (!ok || !t || t->id() != id || !t->agent()) return;
    t->agent()->Targets([this, hwnd, id, anchor, direct](std::vector<PageAgent::Target> targets) {
      BrowserWindow* here = WindowOf(hwnd);
      if (!here) return;
      if (targets.empty()) return here->Toast("There is no login form here");
      Choose(hwnd, id, targets.front(), anchor, direct);
    });
  });
}

void Passwords::Choose(HWND hwnd, int tab_id, const PageAgent::Target& target, const json& anchor, bool direct) {
  BrowserWindow* window = WindowOf(hwnd);
  if (!window || !unlocked()) return;
  std::vector<const Login*> matches;
  for (auto& l : vault_->logins())
    if (LoginMatches(l.origin, l.siblings, target.origin, app().suffixes())) matches.push_back(&l);
  std::sort(matches.begin(), matches.end(), [&](const Login* a, const Login* b) {
    return std::pair(a->origin == target.origin, a->used) > std::pair(b->origin == target.origin, b->used);
  });
  if (direct && matches.size() == 1) return Fill(hwnd, tab_id, target, matches[0]->id);
  json items = json::array();
  for (auto* l : matches) items.push_back({{"id", l->id}, {"title", l->title}, {"username", l->username}, {"origin", l->origin}});
  window->ChooseLogin({{"origin", target.origin}, {"items", items}, {"anchor", anchor}},
                      [this, hwnd, tab_id, target](const json& choice) {
                        BrowserWindow* w = WindowOf(hwnd);
                        if (!w || !choice.is_string()) return;
                        if (choice == "manage") w->Command("passwords");
                        else Fill(hwnd, tab_id, target, choice);
                      });
}

// Everything is checked again here, right before the secret leaves: the tab, the page's origin as
// the browser process reports it, the match, and in the page once more by the agent. `target`
// names one document, so if that is gone the call fails and nothing else receives it.
void Passwords::Fill(HWND hwnd, int tab_id, const PageAgent::Target& target, const std::string& id) {
  BrowserWindow* window = WindowOf(hwnd);
  Tab* tab = window ? window->active() : nullptr;
  if (!tab || tab->id() != tab_id || !tab->agent() || !unlocked()) return;
  const Login* login = vault_->Find(id);
  if (!login) return;
  if (tab->LoginPageOrigin() != target.origin ||
      !LoginMatches(login->origin, login->siblings, target.origin, app().suffixes()))
    return window->Toast("The page changed, so nothing was filled");
  last_activity_ = NowMs();
  // A step that asks for the name only gets the name only.
  SecureBytes username = target.username ? SecureBytes::Copy(login->username) : SecureBytes();
  SecureBytes password = target.password ? vault_->Password(id) : SecureBytes();
  tab->agent()->Fill(target, username, password, [this, hwnd, id](bool name, bool secret) {
    BrowserWindow* w = WindowOf(hwnd);
    if (!name && !secret) {
      if (w) w->Toast("The page changed, so nothing was filled");
      return;
    }
    if (unlocked()) vault_->Used(id, NowMs());
  });
}

// ---- Offering to save

static constexpr int64_t kLoginMemoryMs = 5 * 60000;

const Login* Passwords::Known(const std::string& origin, std::string_view username) const {
  for (auto& l : vault_->logins())
    if (l.origin == origin && l.username == username) return &l;
  return nullptr;
}

void Passwords::NameTyped(Tab* tab, const std::string& origin, SecureBytes username) {
  if (tab->window()->is_private()) return;
  tab->typed_name = SentLogin{origin, std::move(username), {}, NowMs()};
}

void Passwords::LoginSent(Tab* tab, const std::string& origin, SecureBytes username, SecureBytes password) {
  // The agent does not report anything from private windows; this is the second lock on that door.
  if (tab->window()->is_private() || !app().settings().offer_passwords) return;
  if (app().storage().Permission(origin, "passwords") == false) return;
  // A click on the button and the submit it causes both report the same login.
  if (username.empty() && tab->sent_login && tab->sent_login->origin == origin && tab->sent_login->password.Equals(password))
    username = std::move(tab->sent_login->username);
  if (username.empty() && tab->typed_name && tab->typed_name->origin == origin && NowMs() - tab->typed_name->time < kLoginMemoryMs)
    username = std::move(tab->typed_name->username);  // from the step before
  tab->typed_name.reset();
  tab->sent_login = SentLogin{origin, std::move(username), std::move(password), NowMs(), tab->document()};
  PageSettled(tab);
}

// Asks a little later, when the page has had time to show whether the login worked: a page that
// still wants a password was not satisfied with this one.
void Passwords::PageSettled(Tab* tab) {
  if (!tab->sent_login) return;
  std::weak_ptr<Tab> weak = tab->weak_from_this();
  app().After(900, [this, weak, time = tab->sent_login->time] {
    auto t = weak.lock();
    if (!t || !t->sent_login || t->sent_login->time != time || t->loading() || !t->agent()) return;
    if (NowMs() - time > kLoginMemoryMs) return t->sent_login.reset();
    if (t->agent()->password_visible()) {
      if (t->document() != t->sent_login->document) t->sent_login.reset();
      return;
    }
    Offer(t.get());
  });
}

void Passwords::Offer(Tab* tab) {
  auto login = std::make_shared<SentLogin>(std::move(*tab->sent_login));
  tab->sent_login.reset();
  bool update = false;
  if (unlocked()) {
    const Login* known = Known(login->origin, login->username.view());
    if (known && vault_->Password(known->id).Equals(login->password)) return;
    update = known != nullptr;
    if (login->username.empty())
      for (auto& l : vault_->logins())
        if (l.origin == login->origin && vault_->Password(l.id).Equals(login->password)) return;
  }
  HWND hwnd = tab->window()->hwnd();
  tab->window()->AskSaveLogin(
      tab, {{"origin", login->origin}, {"username", std::string(login->username.view())}, {"update", update}},
      [this, hwnd, login](const json& answer) {
        if (!answer.is_object()) return;
        if (answer.value("never", false)) return app().storage().SetPermission(login->origin, "passwords", false);
        std::string username = answer.at("username");
        WhenUnlocked(hwnd, [this, hwnd, login, username](bool ok) {
          if (ok) Store(hwnd, login, username);
          else if (BrowserWindow* w = WindowOf(hwnd)) w->Toast("The password was not saved");
        });
      });
}

void Passwords::Store(HWND hwnd, std::shared_ptr<SentLogin> login, const std::string& username) {
  const Login* known = Known(login->origin, username);
  LoginChange change;
  if (known) {
    change.id = known->id;
    change.fields = *known;
  } else {
    change.fields = {login->origin, HostOf(login->origin), username};
  }
  change.password = std::move(login->password);
  std::vector<LoginChange> changes;
  changes.push_back(std::move(change));
  std::string result = known ? "Password updated" : "Password saved";
  try {
    vault_->Apply(std::move(changes));
  } catch (const std::exception& e) {
    result = e.what();
  }
  Changed();
  if (BrowserWindow* w = WindowOf(hwnd)) w->Toast(result);
}

// ---- Requests from the manager page

json Passwords::Describe(const Login& l) {
  return {{"id", l.id},           {"title", l.title},       {"url", l.url},   {"origin", l.origin},
          {"username", l.username}, {"siblings", l.siblings}, {"weak", l.weak}, {"reused", l.reused},
          {"breached", breached_.contains(l.id) ? breached_[l.id] : 0}, {"notes", l.has_notes},  {"created", l.created},   {"modified", l.modified}, {"used", l.used}};
}

json Passwords::List() {
  std::vector<const Login*> sorted;
  for (auto& l : vault_->logins()) sorted.push_back(&l);
  std::sort(sorted.begin(), sorted.end(), [](const Login* a, const Login* b) {
    int order = _wcsicmp(Widen(a->title).c_str(), Widen(b->title).c_str());
    return order ? order < 0 : a->username < b->username;
  });
  json out = json::array();
  for (auto* l : sorted) out.push_back(Describe(*l));
  return out;
}

std::string Passwords::Save(const json& p, SecureBytes password, SecureBytes notes, bool has_password, bool has_notes) {
  LoginChange change;
  change.id = p.value("id", "");
  change.fields.url = Trim(p.at("url").get_ref<const std::string&>());
  change.fields.title = Trim(p.at("title").get_ref<const std::string&>());
  change.fields.username = p.at("username");
  change.fields.siblings = p.at("siblings");
  std::string origin = LoginOrigin(change.fields.url, app().suffixes());
  if (origin.empty()) throw std::invalid_argument("Enter the address of the site, such as https://example.com.");
  if (HostOf(change.fields.url) != HostOf(origin)) change.fields.url = origin;
  if (change.fields.title.empty()) change.fields.title = HostOf(origin);
  if (change.id.empty() && password.empty()) throw std::invalid_argument("Enter a password.");
  if (has_password) {
    if (password.empty()) throw std::invalid_argument("Enter a password.");
    change.password = std::move(password);
  }
  if (has_notes) change.notes = std::move(notes);
  std::vector<LoginChange> changes;
  changes.push_back(std::move(change));
  std::string id = vault_->Apply(std::move(changes)).at(0);
  if (has_password) breached_.erase(id);  // what was found belonged to the old password
  return id;
}

// While a password is on screen, screenshots and recordings show the window as black or not at all.
void Passwords::Shown(BrowserWindow* window) {
  window->HideFromCapture(true);
  uint64_t mine = ++shown_;
  HWND hwnd = window->hwnd();
  app().After(kRevealMs + 1000, [this, mine, hwnd] {
    if (mine != shown_) return;
    for (auto& w : app().windows())
      if (w->hwnd() == hwnd) w->HideFromCapture(false);
  });
}

void Passwords::Handle(BrowserWindow* window, UiView& from, int id, const std::string& method, const json& p) {
  std::weak_ptr<UiView> view = from.weak_from_this();
  Reply reply;
  reply.value = [view, id](json result) {
    if (auto v = view.lock()) v->Post({{"type", "response"}, {"id", id}, {"result", std::move(result)}});
  };
  reply.secret = [view, id](const SecureBytes& secret) {
    if (auto v = view.lock()) v->PostSecret({{"type", "response"}, {"id", id}, {"result", {{"secretHex", ""}}}}, secret);
  };
  reply.fail = [view, id](const std::string& why) {
    if (auto v = view.lock()) v->Post({{"type", "response"}, {"id", id}, {"error", why}});
  };
  SecureBytes password = from.TakePassword(), notes = from.TakeNotes();
  HWND hwnd = window->hwnd();
  last_activity_ = (std::max)(last_activity_, NowMs());

  // Dialogs open outside the web view's event handler.
  auto ask = [this, hwnd, reply](std::function<bool()> f) {
    app().Post([this, hwnd, reply, f] {
      bool ok = false;
      try {
        ok = IsWindow(hwnd) && f();
      } catch (const std::exception& e) {
        return reply.fail(e.what());
      }
      Changed();
      reply.value(ok);
    });
  };

  // Exceptions here carry fixed texts only, so they can be shown.
  try {
    if (method == "vaultState") return reply.value(State());
    if (method == "vaultUnlock") return WhenUnlocked(hwnd, [reply](bool ok) { reply.value(ok); });
    if (method == "vaultLock") {
      Lock();
      return reply.value(true);
    }
    if (method == "vaultHide") {
      shown_++;
      window->HideFromCapture(false);
      return reply.value(true);
    }
    if (method == "vaultShown") {
      Shown(window);
      return reply.value(true);
    }
    if (method == "vaultGenerate") {
      SecureBytes made;
      if (p.at("words").get<int>() > 0) {
        made = GeneratePassphrase(p.at("words"), EmbeddedFile("eff_large_wordlist.txt"));
      } else {
        GeneratorOptions o;
        o.length = p.at("length");
        o.lower = p.at("lower");
        o.upper = p.at("upper");
        o.digits = p.at("digits");
        o.symbols = p.at("symbols");
        made = GeneratePassword(o);
      }
      Shown(window);
      return reply.secret(made);
    }
    if (method == "vaultCopyText") {  // a generated password that is not stored yet
      Copy(hwnd, password, true);
      return reply.value(true);
    }

    if (!unlocked()) throw VaultError(VaultProblem::Locked, "The vault is locked.");
    if (method == "vaultList") return reply.value(List());
    if (method == "vaultSave") {
      std::string saved = Save(p, std::move(password), std::move(notes), p.at("hasPassword"), p.at("hasNotes"));
      Changed();
      return reply.value(saved);
    }
    if (method == "vaultDelete") {
      vault_->Remove(p.at("id"));
      Changed();
      return reply.value(true);
    }
    if (method == "vaultReveal") {
      SecureBytes secret = p.at("notes") ? vault_->Notes(p.at("id")) : vault_->Password(p.at("id"));
      Shown(window);  // before it is sent
      return reply.secret(secret);
    }
    if (method == "vaultCopy") {
      const Login* login = vault_->Find(p.at("id"));
      if (!login) throw std::invalid_argument("There is no such entry.");
      if (p.at("username")) Copy(hwnd, SecureBytes::Copy(login->username), false);
      else Copy(hwnd, vault_->Password(login->id), true);
      return reply.value(true);
    }
    if (method == "vaultHello") return SwitchHello(hwnd, p.at("on"), reply);
    if (method == "vaultImport") return app().Post([this, hwnd, reply] { Import(hwnd, reply); });
    if (method == "vaultImportCommit") return reply.value(CommitImport(p.at("conflicts")));
    if (method == "vaultImportCancel") {
      import_.clear();
      return reply.value(true);
    }
    if (method == "vaultExport") return ask([this, hwnd, plain = p.at("plain").get<bool>()] { return Export(hwnd, plain); });
    if (method == "vaultBreaches") return CheckBreaches(reply);
    if (method == "vaultChangeMaster") return ask([this, hwnd] { return ChangeMaster(hwnd); });
    if (method == "vaultRotate")
      return ask([this, hwnd] {
        auto key = AskMaster(hwnd, L"Replace the vault key",
                             L"Every login is encrypted again with a new key. Do this if someone may have had access to this "
                             L"computer while the vault was open. Windows Hello has to be turned on again afterwards.",
                             L"", L"Replace key");
        if (key) vault_->Rotate(*key);
        if (key) hello::Delete(hello_name_);
        return key.has_value();
      });
    throw std::invalid_argument("Unknown request.");
  } catch (const json::exception&) {
    reply.fail("The request was malformed.");
  } catch (const std::exception& e) {
    reply.fail(e.what());
  }
}

// ---- Clipboard

// The three formats Windows defines to keep a value out of the clipboard history (Win+V), out of
// the cloud clipboard, and away from programs that watch the clipboard and honour them.
void Passwords::Copy(HWND owner, const SecureBytes& secret, bool sensitive) {
  int length = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(secret.data()), (int)secret.size(), nullptr, 0);
  HGLOBAL text = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, ((size_t)length + 1) * sizeof(wchar_t));
  if (!text) throw std::bad_alloc();
  MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(secret.data()), (int)secret.size(),
                      static_cast<wchar_t*>(GlobalLock(text)), length);
  GlobalUnlock(text);
  if (!OpenClipboard(owner)) {
    SecureZeroMemory(GlobalLock(text), GlobalSize(text));
    GlobalUnlock(text);
    GlobalFree(text);
    throw std::runtime_error("Another program is using the clipboard. Try again.");
  }
  EmptyClipboard();
  if (sensitive) {
    for (const wchar_t* name :
         {L"ExcludeClipboardContentFromMonitorProcessing", L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard"}) {
      HGLOBAL no = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
      if (no && !SetClipboardData(RegisterClipboardFormatW(name), no)) GlobalFree(no);
    }
  }
  SetClipboardData(CF_UNICODETEXT, text);  // Windows owns it now
  CloseClipboard();
  clipboard_ = 0;
  if (!sensitive) return;
  DWORD sequence = clipboard_ = GetClipboardSequenceNumber();
  app().After(kClipboardMs, [this, sequence] { ClearClipboard(sequence); });
}

void Passwords::ClearClipboard(DWORD sequence) {
  if (sequence != clipboard_) return;  // a later copy of ours has its own timer
  clipboard_ = 0;
  // Another number means that something else has been copied since; that is not ours to clear.
  if (GetClipboardSequenceNumber() != sequence || !OpenClipboard(app().message_window())) return;
  if (HANDLE text = GetClipboardData(CF_UNICODETEXT)) {
    if (void* p = GlobalLock(text)) {
      SecureZeroMemory(p, GlobalSize(text));
      GlobalUnlock(text);
    }
  }
  EmptyClipboard();
  CloseClipboard();
}

}  // namespace howl
