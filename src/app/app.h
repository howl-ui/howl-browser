#pragma once
#include <filesystem>
#include <functional>
#include <map>
#include <thread>

#include "app/downloads.h"
#include "app/passwords.h"
#include "app/window.h"
#include "core/filter.h"
#include "core/settings.h"
#include "core/storage.h"

namespace howl {

inline constexpr wchar_t kAppId[] = L"HowlBrowser";

class App {
 public:
  static App& Get();
  int Run(int show);

  // Runs `f` on the UI thread, outside the current event handler. Callable from any thread.
  void Post(std::function<void()> f);
  void After(UINT ms, std::function<void()> f);

  HWND message_window() const { return messages_; }
  ICoreWebView2Environment10* env() const { return env_.Get(); }
  Storage& storage() { return *storage_; }
  Settings& settings() { return settings_; }
  Downloads& downloads() { return downloads_; }
  Passwords& passwords() { return passwords_; }
  const PublicSuffixes& suffixes() const { return *suffixes_; }
  const FilterEngine* filters() const { return filters_.get(); }  // null while loading
  void WhenFiltersReady(std::function<void()> f);

  void SaveSettings();  // also tells every window
  void ApplySettingsToTabs();
  BrowserWindow* NewWindow(bool is_private, const SessionWindow* saved = nullptr);
  BrowserWindow* LastWindow(bool is_private);
  const std::vector<std::unique_ptr<BrowserWindow>>& windows() const { return windows_; }
  void WindowActivated(BrowserWindow* window);
  bool IsLastWindow(BrowserWindow* window) const;
  void WindowClosed(BrowserWindow* window);
  void Quit(BrowserWindow* from, bool confirmed);
  void SessionChanged();  // saved soon
  void SaveSession();
  void EngineCrashed();
  void PanelsReady();  // time for the question about the default browser
  void Broadcast(const json& message, bool include_private = true);
  void BookmarksChanged();
  // From another browser, by the id FindBookmarkSources gave it, or from a file if it is "".
  // Reports what came of it, or null if the user chose no file.
  void ImportBookmarks(HWND owner, const std::string& source, std::function<void(json)> done);

  // Tab icons are shared by content hash.
  std::string AddIcon(std::string_view png);  // returns the key
  std::string IconUrl(const std::string& key) const;
  std::string SiteIcon(const std::string& host);  // from the profile, as a data URL

  // The user's picture for the start page, as a data URL, or "".
  const std::string& HomePicture();
  std::string ChooseHomePicture(HWND owner);  // what was wrong with the file, or ""
  void RemoveHomePicture();

  bool BlockingEnabledFor(const std::string& host, BrowserWindow* window);
  void SetBlockingFor(const std::string& host, bool enabled, BrowserWindow* window);

  json FilterInfo();
  void UpdateFilters(std::function<void(bool)> done);
  void ClearData(const json& kinds, int64_t from, std::function<void(bool)> done);

  // New versions of Howl come from its page on GitHub.
  json UpdateInfo() const;
  void CheckForUpdate(std::function<void(bool)> done);  // whether there was an answer
  void UpdateAnswered();  // the user has decided about this version, so do not ask about it again
  void InstallUpdate(std::function<void(std::string)> done);  // what went wrong, or ""; then restarts
  void Restart();  // with the same tabs
  std::filesystem::path download_folder() const;

  std::vector<std::vector<std::pair<int, SessionTab>>> closed_tabs;  // each entry was closed together
  std::string browser_version;

 private:
  static LRESULT CALLBACK MessageProc(HWND, UINT, WPARAM, LPARAM);
  void OpenArguments(const std::vector<std::wstring>& args, bool first_run);
  void CreateEnvironment();
  void OpenProfile();
  void LoadFilters();
  void Tick();
  void SetUpdate(const char* state, const std::string& version);
  void AskToUpdate();
  void WithProfile(std::function<void(ICoreWebView2Profile*, ICoreWebView2*)> f);

  std::filesystem::path data_;
  HWND messages_ = nullptr;
  ComPtr<ICoreWebView2Environment10> env_;
  std::unique_ptr<Storage> storage_;
  Settings settings_;
  Downloads downloads_;
  Passwords passwords_;
  std::shared_ptr<const PublicSuffixes> suffixes_;
  std::shared_ptr<const FilterEngine> filters_;
  std::vector<std::function<void()>> filter_waiters_;
  bool filters_updating_ = false;
  std::string update_state_ = "none";  // then "available", "installing" and "ready" for a restart
  std::string update_version_;
  bool update_checking_ = false;
  bool importing_ = false;
  std::optional<std::string> home_picture_;  // read when first asked for
  std::vector<std::unique_ptr<BrowserWindow>> windows_;
  std::vector<BrowserWindow*> activation_order_;  // most recent last
  std::map<UINT_PTR, std::function<void()>> timers_;
  UINT_PTR next_timer_ = 1;
  Session saved_session_;
  bool ask_default_ = true;
  bool updated_ = false;  // this start follows an update
  bool restart_ = false;
  bool session_pending_ = false, quitting_ = false, engine_restarting_ = false;
  int engine_crashes_ = 0;
  std::unordered_map<std::string, std::string> icons_;  // key -> data URL
  std::set<std::string> private_unblocked_;
};

}  // namespace howl
