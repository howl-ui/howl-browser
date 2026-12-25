#include "app/app.h"

#include <WebView2EnvironmentOptions.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <fstream>

#include "app/bookmark_import.h"
#include "app/file_dialog.h"
#include "app/net.h"
#include "app/resources.h"
#include "core/update.h"
#include "setup/install.h"

namespace howl {

namespace fs = std::filesystem;

static constexpr wchar_t kMessageClass[] = L"HowlBrowserMessages";
static constexpr UINT kRunPosted = WM_APP + 1;
static constexpr int64_t kFilterAge = 4 * 86400000ll;  // EasyList asks for a check every four days
static constexpr int64_t kUpdateAge = 86400000ll;
static constexpr wchar_t kImportFolder[] = L"import";
static constexpr wchar_t kHomePicture[] = L"home-picture";
static constexpr uintmax_t kMaxPicture = 10 << 20;

void Log(const std::string& text) { OutputDebugStringW(Widen("[HowlBrowser] " + text + "\n").c_str()); }

App& App::Get() {
  static App app;
  return app;
}

static fs::path KnownFolder(REFKNOWNFOLDERID id) {
  PWSTR path = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) out = path;
  CoTaskMemFree(path);
  return out;
}

static bool ReadFile(const fs::path& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), {});
  return true;
}

// ---- Start

int App::Run(int show) {
  (void)show;
  SetCurrentProcessExplicitAppUserModelID(kAppId);
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::vector<std::wstring> args(argv + 1, argv + argc);
  LocalFree(argv);

  data_ = KnownFolder(FOLDERID_LocalAppData) / L"HowlBrowser";
  std::wstring data_argument;
  std::wstring instance = L"Local\\HowlBrowser";
  std::erase_if(args, [&](const std::wstring& a) {
    if (!a.starts_with(L"--data-dir=")) return false;
    data_ = fs::absolute(a.substr(11));
    data_argument = L" \"--data-dir=" + data_.wstring() + L"\"";
    ask_default_ = false;  // links would open in the main profile, not in this one
    std::string path = Lower(Narrow(data_.wstring()));
    instance += Widen("-" + HashHex(path.data(), path.size()));
    return true;
  });
  for (auto& a : args) {
    if (a == L"--just-asked") ask_default_ = false;  // the installer did, a moment ago
    if (a == L"--updated") {
      updated_ = true;
      ask_default_ = false;
    }
    if (a == L"--ask-default") ask_default_ = true;  // for tests, which have their own data folder
  }
  for (auto& a : args) {  // relative file names must survive the hand-over to another process
    std::error_code ec;
    if (!a.starts_with(L"-") && a.find(L"://") == a.npos && fs::is_regular_file(a, ec)) a = fs::absolute(a).wstring();
  }

  HANDLE mutex = CreateMutexW(nullptr, TRUE, instance.c_str());
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    std::wstring joined;
    for (auto& a : args) joined += a + L"\n";
    for (int i = 0; i < 50; i++) {
      if (HWND other = FindWindowW(kMessageClass, instance.c_str())) {
        DWORD process = 0;
        GetWindowThreadProcessId(other, &process);
        AllowSetForegroundWindow(process);
        COPYDATASTRUCT data{1, (DWORD)(joined.size() * sizeof(wchar_t)), joined.data()};
        SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&data, SMTO_ABORTIFHUNG, 5000, nullptr);
        return 0;
      }
      if (WaitForSingleObject(mutex, 100) != WAIT_TIMEOUT) break;  // it was on its way out; take over
    }
  }

  LPWSTR version = nullptr;
  if (FAILED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) || !version) {
    MessageBoxW(nullptr,
                L"Howl needs the Microsoft Edge WebView2 Runtime, which is missing on this PC.\n\n"
                L"Install the Evergreen Runtime from https://developer.microsoft.com/microsoft-edge/webview2/ and start "
                L"Howl again.",
                L"Howl", MB_ICONERROR);
    return 1;
  }
  browser_version = Narrow(version);
  CoTaskMemFree(version);

  WNDCLASSW wc{};
  wc.lpfnWndProc = MessageProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = kMessageClass;
  RegisterClassW(&wc);
  messages_ = CreateWindowExW(WS_EX_TOOLWINDOW, kMessageClass, instance.c_str(), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                              wc.hInstance, nullptr);

  std::error_code ec;
  fs::create_directories(data_, ec);  // a failure shows when the profile opens
  settings_ = Settings::Load(data_ / L"settings.json");
  CreateEnvironment();
  auto suffixes = std::make_shared<PublicSuffixes>();
  suffixes->Load(EmbeddedFile("public_suffix_list.dat"));
  suffixes_ = suffixes;
  BrowserWindow::RegisterClasses();

  try {
    OpenProfile();
    if (std::string found = storage_->Meta("updateVersion"); settings_.check_updates && IsNewer(found, HOWL_VERSION)) {
      update_state_ = "available";
      update_version_ = found;
    }
    // The engine starts with the first view and needs a third of a second for it. So the window
    // comes as early as possible, and the rest gets ready meanwhile.
    OpenArguments(args, true);
    InitCrypto();
    passwords_.Start(data_, messages_);
  } catch (const std::exception& e) {
    MessageBoxW(nullptr, (L"The profile folder cannot be used:\n" + data_.wstring() + L"\n\n" + Widen(e.what())).c_str(),
                L"Howl", MB_ICONERROR);
    return 1;
  }
  LoadFilters();
  std::function<void()> tick = [this, &tick] {
    Guard([&] { Tick(); });
    After(30000, tick);
  };
  After(30000, tick);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  passwords_.Lock();
  Guard([&] { storage_->SetMeta("clean", "1"); });
  storage_.reset();
  env_ = nullptr;
  ReleaseMutex(mutex);
  if (restart_) {
    wchar_t self[MAX_PATH * 4];
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    std::wstring command = L"\"" + std::wstring(self) + L"\" --updated" + data_argument;
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION process{};
    if (CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &process)) {
      AllowSetForegroundWindow(process.dwProcessId);
      CloseHandle(process.hThread);
      CloseHandle(process.hProcess);
    }
  }
  return (int)msg.wParam;
}

void App::OpenProfile() {
  fs::create_directories(data_);
  fs::path file = data_ / L"profile.db";
  std::string path = Narrow(file.wstring());
  try {
    storage_ = std::make_unique<Storage>(path);
    storage_->LoadSession();  // touches enough pages to notice real damage
  } catch (const DatabaseError& e) {
    std::string what = e.what();
    if (what.find("malformed") == what.npos && what.find("not a database") == what.npos) throw;
    storage_.reset();
    std::error_code ec;
    fs::path bad = file;
    bad += L".bad";
    fs::rename(file, bad, ec);
    fs::remove(data_ / L"profile.db-wal", ec);
    fs::remove(data_ / L"profile.db-shm", ec);
    storage_ = std::make_unique<Storage>(path);
  }
}

void App::OpenArguments(const std::vector<std::wstring>& args, bool first_run) {
  bool is_private = false, new_window = false;
  std::vector<std::string> urls;
  for (auto& a : args) {
    if (a == L"--private") is_private = true;
    else if (a == L"--new-window") new_window = true;
    else if (!a.empty() && !a.starts_with(L"-")) {
      Address address = ParseAddress(Narrow(a), *suffixes_);
      if (address.kind == AddressKind::Url && !address.text.starts_with("data:")) urls.push_back(address.text);
    }
  }
  if (first_run) {
    Session session = storage_->LoadSession();
    bool clean = storage_->Meta("clean") != "0";
    storage_->SetMeta("clean", "0");
    if ((settings_.startup == "restore" || !clean || updated_) && !is_private)
      for (auto& w : session) NewWindow(false, &w);
  }
  BrowserWindow* window = new_window ? nullptr : LastWindow(is_private);
  bool created = !window;
  if (!window) window = NewWindow(is_private);
  if (created && !urls.empty()) {
    window->tabs().front()->Navigate(urls.front());
    urls.erase(urls.begin());
  }
  for (auto& url : urls) window->OpenUrl(url);
  if (IsIconic(window->hwnd())) ShowWindow(window->hwnd(), SW_RESTORE);
  SetForegroundWindow(window->hwnd());
}

void App::CreateEnvironment() {
  auto options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
  options->put_AllowSingleSignOnUsingOSPrimaryAccount(FALSE);
  // Without these the engine contacts Microsoft's configuration and SmartScreen servers by itself,
  // even while IsReputationCheckingRequired is off. Checked with --log-net-log on runtime 150.
  std::wstring arguments = L"--disable-background-networking --disable-domain-reliability";
  if (!settings_.smartscreen) arguments += L" --disable-features=msSmartScreenProtection";
#ifdef HOWL_TESTING
  wchar_t extra[1024];
  DWORD length = GetEnvironmentVariableW(L"HOWL_TEST_ARGUMENTS", extra, 1024);
  if (length && length < 1024) arguments += L" " + std::wstring(extra, length);
#endif
  options->put_AdditionalBrowserArguments(arguments.c_str());
  ComPtr<ICoreWebView2EnvironmentOptions3> o3;
  if (SUCCEEDED(options.As(&o3))) o3->put_IsCustomCrashReportingEnabled(TRUE);  // crash dumps are not sent to Microsoft
  ComPtr<ICoreWebView2EnvironmentOptions5> o5;
  if (SUCCEEDED(options.As(&o5))) o5->put_EnableTrackingPrevention(FALSE);  // our own lists do this job
  ComPtr<ICoreWebView2EnvironmentOptions8> o8;
  if (SUCCEEDED(options.As(&o8))) o8->put_ScrollBarStyle(COREWEBVIEW2_SCROLLBAR_STYLE_FLUENT_OVERLAY);
  HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
      nullptr, (data_ / L"WebView").c_str(), options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [this](HRESULT result, ICoreWebView2Environment* created) -> HRESULT {
            auto env = As<ICoreWebView2Environment10>(created);
            if (FAILED(result) || !env) {
              wchar_t text[200];
              swprintf_s(text, L"The browser engine could not start (0x%08X). Updating the WebView2 Runtime may help.", (unsigned)result);
              MessageBoxW(nullptr, text, L"Howl", MB_ICONERROR);
              PostQuitMessage(1);
              return S_OK;
            }
            env_ = env;
            engine_restarting_ = false;
            Guard([&] {
              for (auto& w : windows_) w->StartViews();
            });
            return S_OK;
          })
          .Get());
  if (FAILED(hr)) {
    MessageBoxW(nullptr, L"The browser engine could not start.", L"Howl", MB_ICONERROR);
    PostQuitMessage(1);
  }
}

void App::EngineCrashed() {
  if (engine_restarting_) return;  // every view reports the same crash
  engine_restarting_ = true;
  engine_crashes_++;
  env_ = nullptr;
  downloads_.EngineLost();
  for (auto& w : windows_) w->EngineLost();
  if (engine_crashes_ > 3) {
    if (MessageBoxW(nullptr, L"The browser engine keeps stopping. Try to start it again?", L"Howl",
                    MB_ICONERROR | MB_RETRYCANCEL) != IDRETRY) {
      SaveSession();
      PostQuitMessage(1);
      return;
    }
    engine_crashes_ = 0;
  }
  CreateEnvironment();
}

void App::PanelsReady() {
  if (std::exchange(updated_, false) && !activation_order_.empty())
    activation_order_.back()->Toast(std::string("Howl was updated to ") + HOWL_VERSION);
  AskToUpdate();
  if (!std::exchange(ask_default_, false) || IsDefaultBrowser() || activation_order_.empty()) return;
  activation_order_.back()->AskDefaultBrowser();
}

// ---- Message window

void App::Post(std::function<void()> f) {
  PostMessageW(messages_, kRunPosted, 0, (LPARAM) new std::function<void()>(std::move(f)));
}

void App::After(UINT ms, std::function<void()> f) {
  UINT_PTR id = next_timer_++;
  timers_[id] = std::move(f);
  SetTimer(messages_, id, ms, nullptr);
}

LRESULT CALLBACK App::MessageProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  App& app = Get();
  switch (message) {
    case kRunPosted: {
      std::unique_ptr<std::function<void()>> f(reinterpret_cast<std::function<void()>*>(lparam));
      Guard(*f);
      return 0;
    }
    case WM_TIMER: {
      KillTimer(hwnd, wparam);
      auto it = app.timers_.find(wparam);
      if (it == app.timers_.end()) return 0;
      auto f = std::move(it->second);
      app.timers_.erase(it);
      Guard(f);
      return 0;
    }
    case WM_COPYDATA: {
      auto* data = reinterpret_cast<COPYDATASTRUCT*>(lparam);
      if (data->dwData == 2) {  // the uninstaller asks for a clean exit
        app.Post([] { Get().Quit(nullptr, true); });
        return TRUE;
      }
      if (data->dwData != 1 || app.quitting_) return FALSE;
      std::wstring joined(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
      std::vector<std::wstring> args;
      for (size_t start = 0, end; (end = joined.find(L'\n', start)) != joined.npos; start = end + 1)
        args.push_back(joined.substr(start, end - start));
      app.Post([args] { Get().OpenArguments(args, false); });
      return TRUE;
    }
    case WM_WTSSESSION_CHANGE:
      if (wparam == WTS_SESSION_LOCK || wparam == WTS_CONSOLE_DISCONNECT || wparam == WTS_REMOTE_DISCONNECT)
        app.passwords_.Lock();
      return 0;
    case WM_POWERBROADCAST:
      if (wparam == PBT_APMSUSPEND) app.passwords_.Lock();
      return TRUE;
    case WM_ENDSESSION:
      if (wparam) {
        app.passwords_.Lock();
        app.SaveSession();
        Guard([&] {
          app.downloads_.Shutdown();
          app.storage_->SetMeta("clean", "1");
        });
      }
      return 0;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void App::Tick() {
  if (settings_.suspend_minutes > 0)
    for (auto& w : windows_)
      for (auto& tab : w->tabs()) tab->MaybeSuspend(settings_.suspend_minutes * 60000ll);
  if (settings_.update_filters && !filters_updating_) {
    std::string checked = storage_->Meta("filtersChecked");
    if (NowMs() - (checked.empty() ? 0 : std::stoll(checked)) > kFilterAge) UpdateFilters(nullptr);
  }
  if (!restart_) RemoveReplaced();
  if (!importing_) {  // what an import that was cut short left behind
    std::error_code e;
    fs::remove_all(data_ / kImportFolder, e);
  }
  AskToUpdate();  // if it could not be asked before
  if (settings_.check_updates && update_state_ == "none") {
    std::string checked = storage_->Meta("updateChecked");
    if (NowMs() - (checked.empty() ? 0 : std::stoll(checked)) > kUpdateAge) CheckForUpdate(nullptr);
  }
}

// ---- Windows and session

BrowserWindow* App::NewWindow(bool is_private, const SessionWindow* saved) {
  windows_.push_back(std::make_unique<BrowserWindow>(is_private, saved));
  BrowserWindow* window = windows_.back().get();
  activation_order_.push_back(window);
  if (env_) window->StartViews();
  SessionChanged();
  return window;
}

BrowserWindow* App::LastWindow(bool is_private) {
  for (auto it = activation_order_.rbegin(); it != activation_order_.rend(); ++it)
    if ((*it)->is_private() == is_private) return *it;
  return nullptr;
}

void App::WindowActivated(BrowserWindow* window) {
  std::erase(activation_order_, window);
  activation_order_.push_back(window);
}

bool App::IsLastWindow(BrowserWindow* window) const { return windows_.size() == 1 && windows_[0].get() == window; }

void App::WindowClosed(BrowserWindow* window) {
  bool last_normal = !window->is_private() && std::count_if(windows_.begin(), windows_.end(), [](auto& w) {
                                                return !w->is_private();
                                              }) == 1;
  if (!quitting_) {
    if (last_normal) {
      SaveSession();  // what comes back next time
    } else if (!window->is_private()) {
      std::vector<std::pair<int, SessionTab>> group;
      SessionWindow s = window->ToSession();
      for (size_t i = 0; i < s.tabs.size(); i++) group.push_back({(int)i, s.tabs[i]});
      closed_tabs.push_back(std::move(group));
    }
  }
  std::erase(activation_order_, window);
  bool was_private = window->is_private();
  std::unique_ptr<BrowserWindow> dying;
  auto it = std::find_if(windows_.begin(), windows_.end(), [&](auto& w) { return w.get() == window; });
  dying = std::move(*it);
  windows_.erase(it);
  // The window's own procedure is on the stack, so the object goes a little later.
  Post([w = std::make_shared<std::unique_ptr<BrowserWindow>>(std::move(dying))] { w->reset(); });
  if (was_private && !LastWindow(true)) {
    downloads_.CancelPrivate();
    private_unblocked_.clear();
  }
  if (windows_.empty()) {
    quitting_ = true;
    downloads_.Shutdown();
    Post([] { PostQuitMessage(0); });
  } else if (!was_private && !last_normal) {
    SessionChanged();
  }
}

void App::Quit(BrowserWindow* from, bool confirmed) {
  if (!confirmed && downloads_.ActiveCount() > 0 && from) {
    from->ConfirmClose(downloads_.ActiveCount(), true);
    return;
  }
  SaveSession();
  quitting_ = true;
  std::vector<BrowserWindow*> all;
  for (auto& w : windows_) all.push_back(w.get());
  for (auto* w : all) w->Close(true);
}

void App::SessionChanged() {
  if (session_pending_ || quitting_) return;
  session_pending_ = true;
  After(1000, [this] {
    session_pending_ = false;
    if (!quitting_) SaveSession();
  });
}

void App::SaveSession() {
  Session session;
  for (auto& w : windows_)
    if (!w->is_private()) session.push_back(w->ToSession());
  if (session.empty() || session == saved_session_) return;
  Guard([&] {
    storage_->SaveSession(session);
    saved_session_ = std::move(session);
  });
}

void App::Broadcast(const json& message, bool include_private) {
  for (auto& w : windows_)
    if (include_private || !w->is_private()) w->Broadcast(message);
}

// "" unless it is a kind of picture the engine can show. An SVG is a document, so it is not one.
static std::string PictureType(std::string_view d) {
  if (d.starts_with("\x89PNG\r\n\x1a\n")) return "image/png";
  if (d.starts_with("\xFF\xD8\xFF")) return "image/jpeg";
  if (d.starts_with("GIF87a") || d.starts_with("GIF89a")) return "image/gif";
  if (d.starts_with("RIFF") && d.size() > 12 && d.substr(8, 4) == "WEBP") return "image/webp";
  return {};
}
const std::string& App::HomePicture() {
  if (!home_picture_) {
    std::string file, type;
    std::error_code e;
    if (uintmax_t size = fs::file_size(data_ / kHomePicture, e); !e && size <= kMaxPicture && ReadFile(data_ / kHomePicture, file))
      type = PictureType(file);
    home_picture_ = type.empty() ? std::string() : "data:" + type + ";base64," + Base64(file.data(), file.size());
  }
  return *home_picture_;
}
std::string App::ChooseHomePicture(HWND owner) {
  std::wstring path = AskFile(owner, false, L"Choose a picture for the start page", L"", {{L"Pictures", L"*.png;*.jpg;*.jpeg;*.webp;*.gif"}});
  if (path.empty()) return {};
  std::string file;
  std::error_code e;
  uintmax_t size = fs::file_size(path, e);
  if (!e && size > kMaxPicture) return "That picture is too large. The limit is 10 MB.";
  if (e || !ReadFile(path, file)) return "That file could not be opened.";
  if (PictureType(file).empty()) return "That is not a PNG, JPEG, WebP or GIF picture.";
  // Written next to the old one first, so a full disk does not cost it.
  fs::path temp = data_ / (std::wstring(kHomePicture) + L".tmp");
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << file;
    out.flush();
    if (!out) return "The picture could not be saved.";
  }
  if (!MoveFileExW(temp.c_str(), (data_ / kHomePicture).c_str(), MOVEFILE_REPLACE_EXISTING)) return "The picture could not be saved.";
  home_picture_.reset();
  Broadcast({{"type", "homePicture"}, {"url", HomePicture()}});
  return {};
}
void App::RemoveHomePicture() {
  std::error_code e;
  fs::remove(data_ / kHomePicture, e);
  home_picture_.reset();
  Broadcast({{"type", "homePicture"}, {"url", HomePicture()}});
}

void App::ImportBookmarks(HWND owner, const std::string& id, std::function<void(json)> done) {
  auto finish = [done](const Storage::Imported& count, int unusable, const std::string& error) {
    done({{"added", count.added}, {"known", count.known}, {"unusable", unusable}, {"error", error}});
  };
  if (importing_) return finish({}, 0, "Another import is still running.");
  std::function<ImportedBookmarks()> read;
  if (id.empty()) {
    std::wstring file = AskFile(owner, false, L"Import bookmarks", L"", {{L"Bookmarks files", L"*.html;*.htm"}, {L"All files", L"*.*"}});
    if (file.empty()) return done(nullptr);
    if (importing_) return finish({}, 0, "Another import is still running.");  // the dialog lets other windows go on
    read = [file] { return ReadBookmarkHtml(file); };
  } else {
    // The interface names a browser, never a path to read.
    auto sources = FindBookmarkSources();
    auto it = std::find_if(sources.begin(), sources.end(), [&](auto& s) { return s.id == id; });
    if (it == sources.end()) return finish({}, 0, "The bookmarks are no longer there.");
    read = [source = *it, scratch = data_ / kImportFolder] {
      std::error_code e;
      fs::remove_all(scratch, e);
      try {
        return ReadBookmarkSource(source, scratch);
      } catch (const DatabaseError&) {
        throw std::runtime_error("The bookmarks could not be read. Close " + source.name + " and try again.");
      }
    };
  }
  importing_ = true;
  std::thread([this, read = std::move(read), finish] {
    ImportedBookmarks found;
    std::string error;
    try {
      found = read();
    } catch (const std::exception& e) {
      error = e.what();
    }
    Post([this, found = std::move(found), error, finish] {
      importing_ = false;
      Storage::Imported count;
      std::string problem = error;
      try {
        if (problem.empty()) count = storage_->ImportBookmarks(found);
      } catch (const std::exception& e) {
        Log(e.what());
        problem = "The bookmarks could not be saved, so nothing was changed.";
      }
      if (count.added) BookmarksChanged();
      finish(count, found.unusable, problem);
    });
  }).detach();
}
void App::BookmarksChanged() {
  for (auto& w : windows_) w->BookmarksChanged();
}

void App::SaveSettings() {
  if (!settings_.Save(data_ / L"settings.json")) Log("settings.json could not be written");
  Broadcast({{"type", "settings"}, {"settings", settings_.ToJson()}});
}

void App::ApplySettingsToTabs() {
  for (auto& w : windows_) {
    for (auto& tab : w->tabs()) tab->ApplySettings();
    w->Invalidate();
  }
}

fs::path App::download_folder() const {
  return settings_.download_folder.empty() ? KnownFolder(FOLDERID_Downloads) : fs::path(Widen(settings_.download_folder));
}

// ---- Icons

std::string App::AddIcon(std::string_view png) {
  std::string key = HashHex(png.data(), png.size());
  icons_.try_emplace(key, "data:image/png;base64," + Base64(png.data(), png.size()));
  return key;
}
std::string App::IconUrl(const std::string& key) const {
  auto it = icons_.find(key);
  return it == icons_.end() ? std::string() : it->second;
}
std::string App::SiteIcon(const std::string& host) {
  std::string png = storage_->Icon(host);
  return png.empty() ? std::string() : "data:image/png;base64," + Base64(png.data(), png.size());
}

// ---- Blocking

bool App::BlockingEnabledFor(const std::string& host, BrowserWindow* window) {
  std::string domain(suffixes_->RegistrableDomain(host));
  if (window->is_private() && private_unblocked_.contains(domain)) return false;
  return !storage_->BlockingDisabled(domain);
}

void App::SetBlockingFor(const std::string& host, bool enabled, BrowserWindow* window) {
  std::string domain(suffixes_->RegistrableDomain(host));
  if (!window->is_private()) storage_->SetBlockingDisabled(domain, !enabled);
  else if (enabled) private_unblocked_.erase(domain);
  else private_unblocked_.insert(domain);
}

void App::WhenFiltersReady(std::function<void()> f) {
  if (filters_) f();
  else filter_waiters_.push_back(std::move(f));
}

void App::LoadFilters() {
  // Downloaded lists win over the bundled ones.
  std::thread([this, folder = data_ / L"lists", suffixes = suffixes_] {
    std::string files[2];
    std::string_view lists[2];
    int i = 0;
    for (const char* name : {"easylist.txt", "easyprivacy.txt"}) {
      lists[i] = ReadFile(folder / name, files[i]) ? std::string_view(files[i]) : EmbeddedFile(name);
      i++;
    }
    auto engine = std::make_shared<FilterEngine>(suffixes, std::initializer_list<std::string_view>{lists[0], lists[1]});
    Post([this, engine] {
      filters_ = engine;
      auto waiters = std::move(filter_waiters_);
      filter_waiters_.clear();
      for (auto& f : waiters) f();
    });
  }).detach();
}

json App::FilterInfo() {
  std::string updated = storage_->Meta("filtersUpdated");
  return {{"rules", filters_ ? filters_->rule_count() : 0},
          {"updated", updated.empty() ? 0 : std::stoll(updated)},
          {"updating", filters_updating_}};
}

void App::UpdateFilters(std::function<void(bool)> done) {
  if (filters_updating_) {
    if (done) done(false);
    return;
  }
  filters_updating_ = true;
  std::thread([this, done, folder = data_ / L"lists"] {
    std::error_code ec;
    fs::create_directories(folder, ec);
    bool ok = true;
    for (const wchar_t* name : {L"easylist.txt", L"easyprivacy.txt"}) {
      std::string text;
      // Never replace a good list with an error page or a truncated file.
      if (!Download(L"easylist.to", std::wstring(L"/easylist/") + name, nullptr, text) || !text.starts_with("[Adblock") ||
          text.size() < 200000) {
        ok = false;
        continue;
      }
      fs::path temp = folder / (std::wstring(name) + L".tmp");
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      out << text;
      out.close();
      ok &= out && MoveFileExW(temp.c_str(), (folder / name).c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    Post([this, ok, done] {
      filters_updating_ = false;
      // After a failure, wait an hour instead of trying on every tick.
      storage_->SetMeta("filtersChecked", std::to_string(ok ? NowMs() : NowMs() - kFilterAge + 3600000));
      if (ok) {
        storage_->SetMeta("filtersUpdated", std::to_string(NowMs()));
        LoadFilters();
      }
      if (done) done(ok);
    });
  }).detach();
}

// ---- New versions

static constexpr wchar_t kLatest[] = L"/repos/howl-ui/howl-browser/releases/latest";

static std::optional<Release> LatestRelease() {
  std::string text;
  if (!Download(L"api.github.com", kLatest, L"Accept: application/vnd.github+json", text)) return {};
  return ParseRelease(text);
}

json App::UpdateInfo() const { return {{"type", "update"}, {"state", update_state_}, {"version", update_version_}}; }

void App::SetUpdate(const char* state, const std::string& version) {
  update_state_ = state;
  update_version_ = version;
  for (auto& w : windows_) w->DropUpdateQuestion();  // it may be about another version
  Broadcast(UpdateInfo());
}

void App::AskToUpdate() {
  if (!settings_.check_updates || update_state_ != "available" || activation_order_.empty() || storage_->Meta("updateAnswered") == update_version_) return;
  for (auto& w : windows_)
    if (w->AsksUpdate()) return;
  activation_order_.back()->AskUpdate(update_version_);
}
void App::UpdateAnswered() {
  storage_->SetMeta("updateAnswered", update_version_);
  for (auto& w : windows_) w->DropUpdateQuestion();
}

void App::CheckForUpdate(std::function<void(bool)> done) {
  if (update_checking_ || update_state_ == "installing" || update_state_ == "ready") {
    if (done) done(true);
    return;
  }
  update_checking_ = true;
  std::thread([this, done] {
    auto release = LatestRelease();
    Post([this, release, done] {
      update_checking_ = false;
      // After a failure, wait an hour instead of trying on every tick.
      storage_->SetMeta("updateChecked", std::to_string(release ? NowMs() : NowMs() - kUpdateAge + 3600000));
      if (release && update_state_ != "installing" && update_state_ != "ready") {
        bool newer = IsNewer(release->version, HOWL_VERSION);
        // Kept, so that the button is there at the next start too, without asking again.
        storage_->SetMeta("updateVersion", newer ? release->version : "");
        SetUpdate(newer ? "available" : "none", newer ? release->version : "");
      }
      if (done) done(release.has_value());
      else AskToUpdate();
    });
  }).detach();
}

void App::InstallUpdate(std::function<void(std::string)> done) {
  if (update_state_ == "ready") {
    done("");
    return Restart();
  }
  if (update_state_ != "available") return done("There is no new version to install.");
  SetUpdate("installing", update_version_);
  std::thread([this, done] {
    // Asked again, because the offer may be days old.
    std::string program, error;
    auto release = LatestRelease();
    if (!release) error = "GitHub could not be reached. Check the connection and try again.";
    else if (!IsNewer(release->version, HOWL_VERSION)) error = "The new version is no longer available.";
    else if (!Download(L"github.com", Widen("/howl-ui/howl-browser/releases/download/v" + release->version + "/" + kProgramAsset), nullptr, program))
      error = "The download did not finish. Check the connection and try again.";
    else if (!Matches(program, *release)) error = "The download is damaged, so nothing was changed. Try again later.";
    Post([this, error, program = std::move(program), version = release ? release->version : std::string(), done]() mutable {
      // Here and not in the thread, so that closing Howl cannot come between its two steps.
      if (error.empty()) error = Narrow(ReplaceSelf(program, version));
      if (version.empty()) version = update_version_;
      SetUpdate(error.empty() ? "ready" : IsNewer(version, HOWL_VERSION) ? "available" : "none", version);
      if (error.empty()) storage_->SetMeta("updateVersion", "");
      done(error);
      // Downloads are not cut off without asking. The button offers the restart from now on.
      if (error.empty() && !downloads_.ActiveCount()) Restart();
    });
  }).detach();
}

void App::Restart() {
  if (quitting_) return;
  restart_ = true;
  Post([this] { Quit(nullptr, true); });
}

// ---- Clearing data

void App::WithProfile(std::function<void(ICoreWebView2Profile*, ICoreWebView2*)> f) {
  auto use = [f](ICoreWebView2* web) {
    ComPtr<ICoreWebView2Profile> profile;
    auto w13 = As<ICoreWebView2_13>(web);
    if (w13) w13->get_Profile(&profile);
    f(profile.Get(), web);
  };
  for (auto& w : windows_)
    for (auto& tab : w->tabs())
      if (!w->is_private() && tab->web()) return use(tab->web());
  if (!env_) return f(nullptr, nullptr);
  ComPtr<ICoreWebView2ControllerOptions> options;
  env_->CreateCoreWebView2ControllerOptions(&options);
  options->put_ProfileName(L"main");
  env_->CreateCoreWebView2ControllerWithOptions(
      messages_, options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
          [this, f, use](HRESULT hr, ICoreWebView2Controller* controller) -> HRESULT {
            if (FAILED(hr) || !controller) {
              f(nullptr, nullptr);
              return S_OK;
            }
            ComPtr<ICoreWebView2> web;
            controller->get_CoreWebView2(&web);
            use(web.Get());
            ComPtr<ICoreWebView2Controller> held = controller;
            After(60000, [held] { held->Close(); });
            return S_OK;
          })
          .Get());
}

void App::ClearData(const json& kinds, int64_t from, std::function<void(bool)> done) {
  auto wants = [&](const char* name) { return kinds.value(name, false); };
  int64_t to = NowMs() + 1000;
  int engine = 0;
  if (wants("history")) {
    storage_->DeleteHistoryRange(from, INT64_MAX);
    closed_tabs.clear();
    engine |= COREWEBVIEW2_BROWSING_DATA_KINDS_BROWSING_HISTORY;
  }
  if (wants("downloads")) {
    downloads_.ForgetRange(from, INT64_MAX);
    engine |= COREWEBVIEW2_BROWSING_DATA_KINDS_DOWNLOAD_HISTORY;
  }
  if (wants("cookies")) engine |= COREWEBVIEW2_BROWSING_DATA_KINDS_ALL_SITE;
  if (wants("cache")) engine |= COREWEBVIEW2_BROWSING_DATA_KINDS_DISK_CACHE;
  if (wants("passwords")) engine |= COREWEBVIEW2_BROWSING_DATA_KINDS_PASSWORD_AUTOSAVE;
  if (wants("autofill")) engine |= COREWEBVIEW2_BROWSING_DATA_KINDS_GENERAL_AUTOFILL;
  if (wants("sites")) {
    storage_->ClearSiteSettings();
    for (auto& w : windows_)
      if (!w->is_private()) w->allowed_certificate_hosts.clear();
  }
  storage_->Checkpoint();
  bool certificates = wants("sites");
  if (!engine && !certificates) return done(true);
  WithProfile([=](ICoreWebView2Profile* profile, ICoreWebView2* web) {
    auto p2 = As<ICoreWebView2Profile2>(profile);
    if (!p2) return done(false);
    if (certificates)
      if (auto w14 = As<ICoreWebView2_14>(web)) 
        w14->ClearServerCertificateErrorActions(
            Callback<ICoreWebView2ClearServerCertificateErrorActionsCompletedHandler>([](HRESULT) { return S_OK; }).Get());
    if (!engine) return done(true);
    auto handler = Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>([done](HRESULT hr) {
      Guard([&] { done(SUCCEEDED(hr)); });
      return S_OK;
    });
    auto flags = static_cast<COREWEBVIEW2_BROWSING_DATA_KINDS>(engine);
    HRESULT hr = from <= 0 ? p2->ClearBrowsingData(flags, handler.Get())
                           : p2->ClearBrowsingDataInTimeRange(flags, from / 1000.0, to / 1000.0, handler.Get());
    if (FAILED(hr)) done(false);
  });
}

}  // namespace howl
