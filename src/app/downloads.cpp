#include "app/downloads.h"

#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <filesystem>

#include "app/app.h"

namespace howl {

namespace fs = std::filesystem;
static App& app() { return App::Get(); }

// "report.pdf" -> "report (1).pdf" when the name is taken on disk or by a running download.
static fs::path FreePath(const fs::path& wanted, const std::function<bool(const fs::path&)>& reserved) {
  std::error_code ec;
  fs::path path = wanted;
  for (int i = 1; fs::exists(path, ec) || reserved(path); i++)
    path = wanted.parent_path() / (wanted.stem().wstring() + L" (" + std::to_wstring(i) + L")" + wanted.extension().wstring());
  return path;
}

static fs::path AskPath(HWND window, const fs::path& suggested) {
  ComPtr<IFileSaveDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return suggested;
  dialog->SetFileName(suggested.filename().c_str());
  ComPtr<IShellItem> folder;
  if (SUCCEEDED(SHCreateItemFromParsingName(suggested.parent_path().c_str(), nullptr, IID_PPV_ARGS(&folder))))
    dialog->SetFolder(folder.Get());
  std::wstring extension = suggested.extension().wstring();
  std::wstring pattern = L"*" + extension;
  COMDLG_FILTERSPEC types[] = {{extension.empty() ? L"File" : extension.c_str() + 1, pattern.c_str()}, {L"All files", L"*.*"}};
  if (!extension.empty()) {
    dialog->SetFileTypes(2, types);
    dialog->SetDefaultExtension(extension.c_str() + 1);
  }
  if (dialog->Show(window) != S_OK) return {};
  ComPtr<IShellItem> item;
  if (FAILED(dialog->GetResult(&item))) return {};
  PWSTR path = nullptr;
  fs::path out;
  if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) out = path;
  CoTaskMemFree(path);
  return out;
}

void Downloads::Start(Tab* tab, bool is_private, HWND window, ICoreWebView2DownloadStartingEventArgs* args) {
  args->put_Handled(TRUE);  // no engine UI
  auto item = std::make_shared<Item>();
  args->get_DownloadOperation(&item->operation);
  if (!item->operation) return;
  item->is_private = is_private;
  item->web = tab->web();
  auto& r = item->record;
  r.url = GetText(item->operation.Get(), &ICoreWebView2DownloadOperation::get_Uri);
  item->operation->get_TotalBytesToReceive(&r.total);
  r.started = NowMs();
  r.state = "active";

  // The engine has already made the suggested name safe for Windows; only its folder changes.
  fs::path name = fs::path(Widen(GetText(args, &ICoreWebView2DownloadStartingEventArgs::get_ResultFilePath))).filename();
  if (name.empty()) name = L"download";
  auto reserved = [this](const fs::path& p) {
    return std::any_of(items_.begin(), items_.end(), [&](auto& i) {
      return i->record.state == "active" && _wcsicmp(Widen(i->record.path).c_str(), p.c_str()) == 0;
    });
  };
  // The engine reserved its own choice on disk; "file (1).txt" from it means "file.txt" existed.
  fs::path folder = app().download_folder();
  std::error_code ec;
  fs::create_directories(folder, ec);
  fs::path target = FreePath(folder / name, reserved);

  auto begin = [this, item](ICoreWebView2DownloadStartingEventArgs* a, const fs::path& path) {
    if (path.empty()) {
      a->put_Cancel(TRUE);
      return;
    }
    a->put_ResultFilePath(path.c_str());
    item->record.path = Narrow(path.wstring());
    item->record.id = item->is_private ? next_private_id_-- : app().storage().AddDownload(item->record);
    items_.insert(items_.begin(), item);
    Watch(item);
    Changed();
    app().Broadcast({{"type", "downloadStarted"}, {"private", item->is_private}});
  };
  if (!app().settings().ask_download) {
    begin(args, target);
    return;
  }
  ComPtr<ICoreWebView2Deferral> deferral;
  args->GetDeferral(&deferral);
  ComPtr<ICoreWebView2DownloadStartingEventArgs> held = args;
  app().Post([held, deferral, begin, target, window] {
    begin(held.Get(), AskPath(window, target));
    deferral->Complete();
  });
}

void Downloads::Watch(const std::shared_ptr<Item>& item) {
  EventRegistrationToken token;
  std::weak_ptr<Item> weak = item;
  item->operation->add_BytesReceivedChanged(
      Callback<ICoreWebView2BytesReceivedChangedEventHandler>([this, weak](ICoreWebView2DownloadOperation* op, IUnknown*) {
        auto i = weak.lock();
        if (!i) return S_OK;
        op->get_BytesReceived(&i->record.received);
        op->get_TotalBytesToReceive(&i->record.total);
        int64_t now = NowMs();
        if (now - i->sample_time >= 1000) {
          if (i->sample_time) {
            double speed = (i->record.received - i->sample_bytes) * 1000.0 / (now - i->sample_time);
            i->speed = i->speed ? i->speed * 0.6 + speed * 0.4 : speed;
          }
          i->sample_time = now;
          i->sample_bytes = i->record.received;
        }
        Changed();
        return S_OK;
      }).Get(),
      &token);
  item->operation->add_StateChanged(
      Callback<ICoreWebView2StateChangedEventHandler>([this, weak](ICoreWebView2DownloadOperation*, IUnknown*) {
        if (auto i = weak.lock()) Guard([&] { StateChanged(i); });
        return S_OK;
      }).Get(),
      &token);
}

static std::string Problem(COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason) {
  switch (reason) {
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_ACCESS_DENIED: return "No permission to write there";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_NO_SPACE: return "The disk is full";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_NAME_TOO_LONG: return "The file name is too long";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_MALICIOUS: return "Blocked as malicious";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_BLOCKED_BY_POLICY: return "Blocked by policy";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_FILE_SECURITY_CHECK_FAILED: return "The security check failed";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_NETWORK_FAILED:
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_NETWORK_TIMEOUT:
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_NETWORK_DISCONNECTED:
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_NETWORK_SERVER_DOWN: return "The connection was lost";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_SERVER_UNAUTHORIZED:
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_SERVER_FORBIDDEN: return "The server refused access";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_SERVER_CERTIFICATE_PROBLEM: return "The server's certificate is not valid";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_SERVER_BAD_CONTENT: return "The file is not on the server";
    case COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_USER_SHUTDOWN: return "Howl was closed";
    default: return "The download failed";
  }
}

void Downloads::StateChanged(const std::shared_ptr<Item>& item) {
  if (!item->operation) return;
  COREWEBVIEW2_DOWNLOAD_STATE state{};
  COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason{};
  item->operation->get_State(&state);
  item->operation->get_InterruptReason(&reason);
  item->operation->get_BytesReceived(&item->record.received);
  item->operation->get_TotalBytesToReceive(&item->record.total);
  BOOL can_resume = FALSE;
  item->operation->get_CanResume(&can_resume);
  item->can_resume = can_resume;
  item->problem.clear();
  item->speed = 0;
  item->sample_time = 0;
  if (state == COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS) {
    item->record.state = "active";
    item->paused = false;
  } else if (state == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED) {
    item->record.state = "complete";
  } else if (item->record.state != "cancelled") {
    // A pause and a cancel are both reported as interruptions; `paused` tells them apart.
    if (item->paused) {
      item->record.state = "active";
    } else if (reason == COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_USER_CANCELED) {
      item->record.state = "cancelled";
    } else {
      item->record.state = "failed";
      item->problem = Problem(reason);
    }
  }
  if (!item->is_private) app().storage().UpdateDownload(item->record);
  bool finished = item->record.state != "active" && !(item->record.state == "failed" && item->can_resume);
  if (finished) {
    ComPtr<ICoreWebView2> web = item->web;
    item->web = nullptr;
    // Views kept alive only for this download can go now, but not from inside their own event.
    app().Post([this] { DropIdleOrphans(); });
  }
  Changed();
}

bool Downloads::OwnsActive(ICoreWebView2* web) const {
  return web && std::any_of(items_.begin(), items_.end(), [&](auto& i) {
           return i->web.Get() == web && (i->record.state == "active" || (i->record.state == "failed" && i->can_resume));
         });
}

void Downloads::DropIdleOrphans() {
  std::erase_if(orphans_, [this](Orphan& o) {
    if (OwnsActive(o.web.Get())) return false;
    o.controller->Close();
    return true;
  });
  std::erase_if(hidden_windows_, [this](HWND window) {
    if (std::any_of(orphans_.begin(), orphans_.end(), [&](Orphan& o) { return o.window == window; })) return false;
    DestroyWindow(window);
    return true;
  });
}

bool Downloads::TakesOver(HWND window) {
  if (std::none_of(orphans_.begin(), orphans_.end(), [&](Orphan& o) { return o.window == window; })) return false;
  hidden_windows_.push_back(window);
  return true;
}

void Downloads::Adopt(ComPtr<ICoreWebView2Controller> controller, ComPtr<ICoreWebView2> web, HWND window) {
  orphans_.push_back({controller, web, window});
}

void Downloads::Shutdown() {
  for (auto& i : items_) {
    if (i->record.state != "active") continue;
    i->record.state = "cancelled";
    if (i->operation) i->operation->Cancel();
    if (!i->is_private) Guard([&] { app().storage().UpdateDownload(i->record); });
  }
  for (auto& o : orphans_) o.controller->Close();
  orphans_.clear();
  for (auto& i : items_) {
    i->operation = nullptr;
    i->web = nullptr;
  }
}

void Downloads::EngineLost() {
  for (auto& i : items_) {
    if (i->record.state == "active") {
      i->record.state = "failed";
      i->problem = "The engine stopped";
      if (!i->is_private) Guard([&] { app().storage().UpdateDownload(i->record); });
    }
    i->can_resume = false;
    i->operation = nullptr;
    i->web = nullptr;
  }
  orphans_.clear();
  Changed();
}

std::shared_ptr<Downloads::Item> Downloads::Find(int64_t id) {
  for (auto& i : items_)
    if (i->record.id == id) return i;
  return nullptr;
}

json Downloads::List(bool is_private) {
  json out = json::array();
  auto add = [&](const DownloadRecord& r, const Item* live) {
    std::string state = r.state;
    if (state == "active" && !live) state = "failed";  // a previous run ended before it did
    fs::path path = Widen(r.path);
    std::error_code ec;
    json j = {{"id", r.id},       {"name", Narrow(path.filename().wstring())},
              {"host", HostOf(r.url)}, {"total", r.total},
              {"received", r.received}, {"state", live && live->paused && state == "active" ? "paused" : state},
              {"started", r.started},   {"problem", live ? live->problem : ""},
              {"speed", live ? live->speed : 0}, {"canResume", live && live->can_resume},
              {"missing", state == "complete" && !fs::exists(path, ec)}};
    out.push_back(std::move(j));
  };
  for (auto& i : items_)
    if (i->is_private == is_private) add(i->record, i.get());
  if (!is_private)
    for (auto& r : app().storage().Downloads(50))
      if (!Find(r.id)) add(r, nullptr);
  return out;
}

json Downloads::Summary(bool is_private) {
  int64_t received = 0, total = 0;
  int active = 0;
  bool known = true;
  for (auto& i : items_) {
    if (i->is_private != is_private || i->record.state != "active") continue;
    active++;
    received += i->record.received;
    total += i->record.total;
    known &= i->record.total > 0;
  }
  return {{"active", active}, {"progress", known && total ? (double)received / total : -1}};
}

int Downloads::ActiveCount(bool private_only) const {
  return (int)std::count_if(items_.begin(), items_.end(), [&](auto& i) {
    return i->record.state == "active" && (!private_only || i->is_private);
  });
}

void Downloads::CancelPrivate() {
  for (auto& i : items_) {
    if (!i->is_private) continue;
    if (i->record.state == "active" && i->operation) i->operation->Cancel();
    i->record.state = "cancelled";
  }
  std::erase_if(items_, [](auto& i) { return i->is_private; });
  DropIdleOrphans();
  Changed();
}

void Downloads::Act(int64_t id, const std::string& action, HWND window) {
  auto item = Find(id);
  DownloadRecord record;
  if (item) {
    record = item->record;
  } else {
    for (auto& r : app().storage().Downloads(1000))
      if (r.id == id) record = r;
    if (!record.id) return;
  }
  std::wstring path = Widen(record.path);
  if (action == "pause" && item && item->operation) {
    item->paused = true;
    item->operation->Pause();
  } else if (action == "resume" && item && item->operation) {
    item->paused = false;
    item->operation->Resume();
  } else if (action == "cancel" && item && item->operation) {
    item->record.state = "cancelled";
    item->operation->Cancel();
    StateChanged(item);
  } else if (action == "open") {
    ShellExecuteW(window, L"open", path.c_str(), nullptr, fs::path(path).parent_path().c_str(), SW_SHOWNORMAL);
  } else if (action == "show") {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr))) {
      SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
      CoTaskMemFree(pidl);
    } else {
      ShellExecuteW(window, L"open", fs::path(path).parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
  } else if (action == "remove") {
    if (item && item->record.state == "active") return;
    std::erase(items_, item);
    if (id > 0) app().storage().DeleteDownload(id);
  }
  Changed();
}

void Downloads::ClearFinished(bool is_private) {
  std::erase_if(items_, [&](auto& i) { return i->is_private == is_private && i->record.state != "active"; });
  if (!is_private)
    for (auto& r : app().storage().Downloads(100000))
      if (!Find(r.id)) app().storage().DeleteDownload(r.id);
  Changed();
}

void Downloads::ForgetRange(int64_t from, int64_t to) {
  std::erase_if(items_, [&](auto& i) {
    return !i->is_private && i->record.state != "active" && i->record.started >= from && i->record.started < to;
  });
  app().storage().DeleteDownloadRange(from, to);
  Changed();
}

void Downloads::Changed() {
  if (notify_pending_) return;
  notify_pending_ = true;
  app().After(200, [this] {
    notify_pending_ = false;
    for (auto& w : app().windows()) {
      w->Broadcast({{"type", "downloads"}, {"items", List(w->is_private())}, {"summary", Summary(w->is_private())}});
    }
  });
}

}  // namespace howl
