#pragma once
#include <filesystem>
#include <functional>
#include <map>

#include "app/common.h"
#include "app/hello.h"
#include "app/page_agent.h"
#include "app/password_dialog.h"
#include "core/login_file.h"
#include "core/vault.h"

namespace howl {

class BrowserWindow;
class Tab;
class UiView;

// A login the user has just sent off, until it is clear whether to offer saving it.
struct SentLogin {
  std::string origin;
  SecureBytes username, password;
  int64_t time = 0;
  uint64_t document = 0;  // of the tab, when it was sent
};

// The password vault as the rest of the browser sees it: unlocking and locking, the manager's
// requests, and everything that takes a secret out of the vault.
class Passwords {
 public:
  void Start(const std::filesystem::path& data, HWND messages);
  json State();
  bool unlocked() const { return vault_ && vault_->unlocked(); }
  void Lock();
  // The user asked for a login to be filled into the active tab. `anchor` is where the list of
  // choices goes. With `direct`, a single match is filled without showing the list.
  void StartFill(BrowserWindow* window, const json& anchor, bool direct);
  // From the tabs. The page took part in all of this, so it only ever leads to a question.
  void NameTyped(Tab* tab, const std::string& origin, SecureBytes username);
  void LoginSent(Tab* tab, const std::string& origin, SecureBytes username, SecureBytes password);
  void PageSettled(Tab* tab);  // it finished loading, or its forms changed

  void Handle(BrowserWindow* window, UiView& from, int id, const std::string& method, const json& params);

 private:
  struct Reply {
    std::function<void(json)> value;
    std::function<void(const SecureBytes&)> secret;
    std::function<void(const std::string&)> fail;
  };
  // Calls `then` once the vault is open, asking for the master password if necessary.
  void WhenUnlocked(HWND owner, std::function<void(bool)> then);
  // Windows Hello first if it is on, then the master password; `password_only` skips Hello.
  void Unlock(HWND owner, bool password_only, std::function<void(bool)> then);
  PasswordDialog::Result AskUnlock(HWND owner, bool offer_hello);
  void SwitchHello(HWND owner, bool on, Reply reply);
  bool AskCreate(HWND owner);
  // The master password again, for things worth a second look. Gives the derived key.
  std::optional<SecretKey> AskMaster(HWND owner, const std::wstring& title, const std::wstring& text,
                                     const std::wstring& warning, const std::wstring& accept);
  bool ChangeMaster(HWND owner);
  // password_files.cpp
  void Import(HWND owner, Reply reply);
  json Preview();
  json CommitImport(const std::string& conflicts);
  bool Export(HWND owner, bool plain);
  void CheckBreaches(Reply reply);

  void Failed();
  int WaitMs() const;

  void Choose(HWND hwnd, int tab_id, const PageAgent::Target& target, const json& anchor, bool direct);
  void Fill(HWND hwnd, int tab_id, const PageAgent::Target& target, const std::string& id);
  void Offer(Tab* tab);
  void Store(HWND hwnd, std::shared_ptr<SentLogin> login, const std::string& username);
  const Login* Known(const std::string& origin, std::string_view username) const;

  json List();
  json Describe(const Login& login);
  std::string Save(const json& params, SecureBytes password, SecureBytes notes, bool has_password, bool has_notes);
  void Shown(BrowserWindow* window);
  void Copy(HWND owner, const SecureBytes& secret, bool sensitive);
  void ClearClipboard(DWORD sequence);
  void Changed();
  void Tick();  // runs only while the vault is open

  std::unique_ptr<Vault> vault_;
  int64_t last_activity_ = 0;
  bool ticking_ = false;
  int failures_ = 0;
  int64_t not_before_ = 0;
  uint64_t shown_ = 0;       // counts reveals, so that an old timer does not end a new one
  bool hello_available_ = false;
  std::wstring hello_name_;
  std::vector<ImportRow> import_;  // read but not yet accepted
  std::wstring import_file_;
  std::map<std::string, int> breached_;  // times seen, by entry id; forgotten on lock
  uint64_t breach_run_ = 0;
  DWORD clipboard_ = 0;      // clipboard sequence number after our copy
};

}  // namespace howl
