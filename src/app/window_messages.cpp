// The message protocol between native code and our two HTML documents. ui/src/protocol.ts
// describes the same messages from the other side.
#include "app/app.h"
#include "app/bookmark_import.h"
#include "setup/install.h"

#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>

namespace howl {

static App& app() { return App::Get(); }

static RECT ToRect(const json& j) {
  int x = j.at(0), y = j.at(1);
  return {x, y, x + j.at(2).get<int>(), y + j.at(3).get<int>()};
}

void BrowserWindow::OnUiMessage(const json& m) {
  const std::string type = m.at("type");
  auto id = [&] { return m.at("id").get<int>(); };

  if (type == "layout") {
    content_top_ = m.at("top");
    caption_height_ = m.at("caption");
    interactive_.clear();
    for (auto& r : m.at("interactive")) interactive_.push_back(ToRect(r));
    maximize_button_ = ToRect(m.at("maximize"));
    Layout();
  } else if (type == "request") {
    HandleRequest(m, *ui_);
  } else if (type == "command") {
    Command(m.at("name"));
  } else if (type == "submit") {
    Submit(m.at("text"), m.value("newTab", false));
  } else if (type == "open") {
    std::string url = m.at("url");
    bool background = m.value("background", false);
    Tab* tab = active();
    if (background) OpenUrl(url, false, active_);
    else if (m.value("newTab", false) || !tab) OpenUrl(url, true, active_);
    else Submit(url, false);
  } else if (type == "activateTab") {
    Activate(id());
  } else if (type == "closeTab") {
    UserCloseTab(id());
  } else if (type == "moveTab") {
    MoveTab(id(), m.at("index"));
  } else if (type == "tabAction") {
    TabAction(id(), m.at("action"));
  } else if (type == "minimize") {
    ShowWindow(hwnd_, SW_MINIMIZE);
  } else if (type == "maximize") {  // keyboard only; the mouse goes through HTMAXBUTTON
    ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
  } else if (type == "close") {
    Close(false);
  } else if (type == "find") {
    FindInPage(m);
  } else if (type == "fillLogin") {
    app().passwords().StartFill(this, m.at("anchor"), m.at("direct"));
  } else if (type == "findClose") {
    StopFind();
    focus_ = FocusTarget::Page;
    RestoreFocus();
  } else if (type == "focusPage") {
    focus_ = FocusTarget::Page;
    RestoreFocus();
  } else if (type == "overlay") {
    int tag = m.at("tag");
    OpenOverlay(m.at("kind"), m.at("data"), [this, tag](const json& value) {
      if (!closing_) ui_->Post({{"type", "overlayResult"}, {"tag", tag}, {"value", value}});
    });
  } else if (type == "closeOverlay") {
    CloseOverlay();
  } else if (type == "proceed") {
    if (Tab* tab = active()) tab->ProceedPastCertificate();
  }
}

void BrowserWindow::OnOverlayMessage(const json& m) {
  const std::string type = m.at("type");
  if (type == "panel") {
    if (m.at("rect").is_null()) {
      overlay_takes_focus_ = false;
      HideOverlay();
      return;
    }
    // A slow answer for a panel that was closed or replaced meanwhile is ignored.
    int token = m.at("token"), prompt = m.at("prompt");
    if (token ? !overlay_open_ || token != overlay_token_ : prompt != shown_prompt_) return;
    bool focus = m.at("focus");
    ShowOverlayPanel(m.at("rect"), focus && !m.value("moved", false));
    if (token) overlay_takes_focus_ = focus;
  } else if (type == "result") {
    if (!overlay_open_ || m.at("token") != overlay_token_) return;
    overlay_open_ = overlay_takes_focus_ = false;
    auto done = std::move(overlay_done_);
    overlay_done_ = nullptr;
    if (done) done(m.at("value"));
  } else if (type == "promptResult") {
    int id = m.at("id");
    auto it = std::find_if(prompts_.begin(), prompts_.end(), [&](auto& p) { return p.id == id; });
    if (it == prompts_.end()) return;
    auto done = std::move(it->done);
    prompts_.erase(it);
    RefreshPrompt();
    if (done) done(m.at("value"));
  } else if (type == "command") {
    CloseOverlay();
    Command(m.at("name"));
  } else if (type == "request") {
    HandleRequest(m, *overlay_);
  }
}

void BrowserWindow::TabAction(int id, const std::string& action) {
  Tab* tab = Find(id);
  if (!tab) return;
  int index = IndexOf(id);
  if (action == "pin") SetPinned(id, !tab->pinned);
  else if (action == "mute") tab->SetMuted(!tab->muted());
  else if (action == "duplicate") Duplicate(id);
  else if (action == "reload") tab->Reload(false);
  else if (action == "close") UserCloseTab(id);
  else if (action == "new") AddTab(index + 1);
  else if (action == "close-others" || action == "close-right") {
    std::vector<int> doomed;
    for (int i = 0; i < (int)tabs_.size(); i++)
      if (i != index && !tabs_[i]->pinned && (action == "close-others" || i > index)) doomed.push_back(tabs_[i]->id());
    Activate(id);
    for (int other : doomed) CloseTab(other);
  }
}

// What the user typed into the address bar, the new tab page, or picked from a list.
void BrowserWindow::Submit(const std::string& text, bool new_tab) {
  Address address = ParseAddress(text, app().suffixes());
  if (address.kind == AddressKind::Empty) return;
  Tab* tab = active();
  if (address.kind == AddressKind::Url && address.text.starts_with("howl://")) {
    OpenUrl(address.text);
    return;
  }
  std::string url =
      address.kind == AddressKind::Search ? SearchUrl(app().settings().Engine().url, address.text) : address.text;
  if (new_tab || !tab) tab = AddTab(-1, false, active_);
  tab->Navigate(url, true, address.scheme_guessed);
  focus_ = FocusTarget::Page;
  if (tab->id() != active_) Activate(tab->id());
  else RestoreFocus();
}

// ---- Requests

void BrowserWindow::HandleRequest(const json& m, UiView& from) {
  int id = m.at("id");
  std::string method = m.at("method");
  json params = m.value("params", json::object());
  std::weak_ptr<UiView> view = from.weak_from_this();
  if (method.starts_with("vault")) return app().passwords().Handle(this, from, id, method, params);
  auto reply = [view, id](json result) {
    if (auto v = view.lock()) v->Post({{"type", "response"}, {"id", id}, {"result", std::move(result)}});
  };
  try {
    if (!RequestAsync(method, params, reply)) reply(Request(method, params));
  } catch (const std::exception& e) {
    Log(method + ": " + e.what());
    from.Post({{"type", "response"}, {"id", id}, {"error", e.what()}});
  }
}

json BrowserWindow::Request(const std::string& method, const json& p) {
  Storage& storage = app().storage();
  Settings& settings = app().settings();

  if (method == "suggest") {
    std::string text = p.at("text");
    Address address = ParseAddress(text, app().suffixes());
    json items = json::array();
    std::string direct = address.kind == AddressKind::Url ? address.text : "";
    if (address.kind == AddressKind::Url) items.push_back({{"kind", "url"}, {"url", address.text}, {"title", ""}});
    else if (address.kind == AddressKind::Search)
      items.push_back({{"kind", "search"}, {"url", "? " + address.text}, {"title", address.text}, {"engine", settings.Engine().name}});
    for (auto& s : storage.Suggest(text, 7, NowMs())) {
      if (s.url == direct || s.url == direct + "/") {
        items[0]["title"] = s.title;
        continue;
      }
      items.push_back({{"kind", s.bookmark ? "bookmark" : "history"}, {"url", s.url}, {"title", s.title}});
    }
    if (address.kind == AddressKind::Url)
      items.push_back({{"kind", "search"}, {"url", "? " + text}, {"title", text}, {"engine", settings.Engine().name}});
    return items;
  }
  if (method == "icons") {
    json out = json::object();
    for (auto& host : p.at("hosts")) {
      std::string url = app().SiteIcon(host);
      if (!url.empty()) out[host.get<std::string>()] = url;
    }
    return out;
  }
  if (method == "history") {
    json out = json::array();
    for (auto& e : storage.History(p.at("search"), p.value("before", INT64_MAX), 150))
      out.push_back({{"id", e.visit_id}, {"url", e.url}, {"title", e.title}, {"time", e.time}});
    return out;
  }
  if (method == "deleteHistory") {
    storage.DeleteVisits(p.at("ids").get<std::vector<int64_t>>());
    storage.Checkpoint();
    return true;
  }

  if (method == "addBookmark") {
    int64_t id = storage.AddBookmark(p.at("parent"), p.at("folder"), p.at("title"), p.at("url"), p.value("index", -1));
    app().BookmarksChanged();
    return id;
  }
  if (method == "editBookmark") {
    storage.EditBookmark(p.at("id"), p.at("title"), p.at("url"));
    if (p.contains("parent")) storage.MoveBookmark(p.at("id"), p.at("parent"), -1);
    app().BookmarksChanged();
    return true;
  }
  if (method == "moveBookmark") {
    bool ok = storage.MoveBookmark(p.at("id"), p.at("parent"), p.at("index"));
    app().BookmarksChanged();
    return ok;
  }
  if (method == "deleteBookmark") {
    storage.DeleteBookmark(p.at("id"));
    app().BookmarksChanged();
    return true;
  }
  if (method == "bookmarkSources") {
    json out = json::array();
    for (auto& s : FindBookmarkSources()) out.push_back({{"id", s.id}, {"name", s.name}});
    return out;
  }
  if (method == "bookmarkAllTabs") {
    int64_t folder = storage.AddBookmark(kOtherBookmarks, true, p.at("title"), "");
    for (auto& tab : tabs_)
      if (tab->page() == Page::Web) storage.AddBookmark(folder, false, tab->title(), tab->url());
    app().BookmarksChanged();
    return folder;
  }

  if (method == "setSettings") {
    settings.Merge(p);
    app().SaveSettings();
    app().ApplySettingsToTabs();
    return settings.ToJson();
  }
  if (method == "engines") {
    json out = json::array();
    for (auto& e : Settings::Engines()) out.push_back({{"id", e.id}, {"name", e.name}});
    return out;
  }
  if (method == "about")
    return {{"version", HOWL_VERSION},
            {"engine", app().browser_version},
            {"downloadFolder", Narrow(app().download_folder().wstring())},
            {"filters", app().FilterInfo()}};
  if (method == "sites") {
    json permissions = json::array();
    for (auto& s : storage.Permissions())
      permissions.push_back({{"origin", s.origin}, {"kind", s.kind}, {"allowed", s.allowed}});
    return {{"permissions", permissions}, {"unblocked", storage.BlockingDisabledSites()}};
  }
  if (method == "setPermission") {
    std::string origin = p.at("origin"), kind = p.at("kind");
    std::optional<bool> allowed;
    if (p.at("allowed").is_boolean()) allowed = p.at("allowed").get<bool>();
    if (!private_) storage.SetPermission(origin, kind, allowed);
    else if (allowed) private_permissions[origin + " " + kind] = *allowed;
    else private_permissions.erase(origin + " " + kind);
    return true;
  }
  if (method == "setBlocking") {
    app().SetBlockingFor(p.at("host"), p.at("enabled"), this);
    if (p.value("reload", false))
      if (Tab* tab = active()) tab->Reload(false);
    return true;
  }
  if (method == "download") {
    app().downloads().Act(p.at("id"), p.at("action"), hwnd_);
    return true;
  }
  if (method == "clearDownloads") {
    app().downloads().ClearFinished(private_);
    return true;
  }
  if (method == "removeHomePicture") {
    app().RemoveHomePicture();
    return true;
  }
  if (method == "openDownloadFolder") {
    ShellExecuteW(hwnd_, L"open", app().download_folder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return true;
  }
  if (method == "updateAnswered") {
    app().UpdateAnswered();
    return nullptr;
  }
  if (method == "defaultBrowser") {
    ChooseDefaultBrowser(hwnd_);
    return true;
  }
  throw std::runtime_error("unknown method " + method);
}

bool BrowserWindow::RequestAsync(const std::string& method, const json& p, std::function<void(json)> reply) {
  if (method == "clearData") {
    int64_t from = p.at("minutes").get<int64_t>();
    app().ClearData(p.at("kinds"), from ? NowMs() - from * 60000 : 0, [reply](bool ok) { reply(ok); });
    return true;
  }
  if (method == "updateFilters") {
    app().UpdateFilters([reply](bool ok) { reply({{"ok", ok}, {"filters", app().FilterInfo()}}); });
    return true;
  }
  if (method == "checkUpdate") {
    app().CheckForUpdate([reply](bool ok) { reply(ok); });
    return true;
  }
  if (method == "importBookmarks") {
    app().Post([hwnd = hwnd_, source = p.at("source").get<std::string>(), reply] { app().ImportBookmarks(hwnd, source, reply); });
    return true;
  }
  if (method == "installUpdate") {
    app().InstallUpdate([reply](std::string error) { reply(error); });
    return true;
  }
  if (method == "chooseHomePicture") {
    app().Post([hwnd = hwnd_, reply] { reply(app().ChooseHomePicture(hwnd)); });
    return true;
  }
  if (method == "chooseFolder") {
    app().Post([hwnd = hwnd_, reply] {
      ComPtr<IFileOpenDialog> dialog;
      json chosen;
      PWSTR path = nullptr;
      ComPtr<IShellItem> item;
      if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) &&
          SUCCEEDED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)) && dialog->Show(hwnd) == S_OK &&
          SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        chosen = Narrow(path);
      CoTaskMemFree(path);
      reply(chosen);
    });
    return true;
  }
  if (method == "siteInfo") {
    SiteInfo(reply);
    return true;
  }
  return false;
}

// Details for the panel behind the lock and shield buttons. The certificate comes from the
// engine's security domain, which reports the current state as soon as it is enabled.
void BrowserWindow::SiteInfo(std::function<void(json)> reply) {
  Tab* tab = active();
  if (!tab) return reply(nullptr);
  std::string origin = OriginOf(tab->url()), host = HostOf(tab->url());
  json permissions = json::object();
  if (private_) {
    for (auto& [key, allowed] : private_permissions)
      if (key.starts_with(origin + " ")) permissions[key.substr(origin.size() + 1)] = allowed;
  } else {
    for (auto& s : app().storage().Permissions())
      if (s.origin == origin) permissions[s.kind] = s.allowed;
  }
  json hosts = json::array();
  auto counted = tab->blocked_hosts();
  std::stable_sort(counted.begin(), counted.end(), [](auto& a, auto& b) { return a.second > b.second; });
  for (size_t i = 0; i < counted.size() && i < 50; i++) hosts.push_back({{"host", counted[i].first}, {"count", counted[i].second}});
  json info = {{"origin", origin},
               {"host", host},
               {"security", tab->SecurityState()},
               {"permissions", permissions},
               {"shield", app().BlockingEnabledFor(host, this)},
               {"blocking", app().settings().blocking},
               {"blockedHosts", hosts},
               {"popups", tab->blocked_popups()},
               {"certificate", nullptr}};
  if (!tab->web() || !tab->url().starts_with("https://") || tab->page() != Page::Web) return reply(info);

  struct Wait {
    ComPtr<ICoreWebView2> web;
    ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> receiver;
    EventRegistrationToken token{};
    std::function<void(json)> reply;
    json info;
    void Finish() {
      if (!reply) return;
      auto r = std::move(reply);
      reply = nullptr;
      receiver->remove_DevToolsProtocolEventReceived(token);
      web->CallDevToolsProtocolMethod(L"Security.disable", L"{}", IgnoreResult());
      r(std::move(info));
    }
  };
  auto wait = std::make_shared<Wait>();
  wait->web = tab->web();
  wait->reply = std::move(reply);
  wait->info = std::move(info);
  tab->web()->GetDevToolsProtocolEventReceiver(L"Security.visibleSecurityStateChanged", &wait->receiver);
  wait->receiver->add_DevToolsProtocolEventReceived(
      Callback<ICoreWebView2DevToolsProtocolEventReceivedEventHandler>(
          [wait](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) {
            json j = json::parse(GetText(args, &ICoreWebView2DevToolsProtocolEventReceivedEventArgs::get_ParameterObjectAsJson),
                                 nullptr, false);
            Guard([&] {
              const json& c = j.at("visibleSecurityState").at("certificateSecurityState");
              wait->info["certificate"] = {{"subject", c.value("subjectName", "")}, {"issuer", c.value("issuer", "")},
                                           {"validFrom", c.value("validFrom", 0.0)}, {"validTo", c.value("validTo", 0.0)},
                                           {"protocol", c.value("protocol", "")},    {"cipher", c.value("cipher", "")}};
            });
            app().Post([wait] { wait->Finish(); });
            return S_OK;
          })
          .Get(),
      &wait->token);
  tab->web()->CallDevToolsProtocolMethod(L"Security.enable", L"{}", IgnoreResult());
  app().After(400, [wait] { wait->Finish(); });
}

// ---- Page context menu

void BrowserWindow::ShowPageMenu(Tab* tab, ICoreWebView2ContextMenuRequestedEventArgs* args) {
  if (tab->id() != active_) return;
  ComPtr<ICoreWebView2ContextMenuItemCollection> source;
  ComPtr<ICoreWebView2ContextMenuTarget> target;
  POINT at{};
  args->get_MenuItems(&source);
  args->get_ContextMenuTarget(&target);
  args->get_Location(&at);
  using Target = ICoreWebView2ContextMenuTarget;
  std::string link = GetFlag(target.Get(), &Target::get_HasLinkUri) ? GetText(target.Get(), &Target::get_LinkUri) : "";
  std::string selection =
      GetFlag(target.Get(), &Target::get_HasSelection) ? GetText(target.Get(), &Target::get_SelectionText) : "";
  bool editable = GetFlag(target.Get(), &Target::get_IsEditable);

  json items = json::array();
  auto separator = [&] {
    if (!items.empty() && !items.back().contains("separator")) items.push_back({{"separator", true}});
  };
  bool web_link = link.starts_with("http://") || link.starts_with("https://") || link.starts_with("file://");
  if (web_link) {
    items.push_back({{"id", "open-tab"}, {"label", "Open link in new tab"}});
    items.push_back({{"id", "open-window"}, {"label", "Open link in new window"}});
    items.push_back({{"id", "open-private"}, {"label", "Open link in private window"}});
    separator();
  }
  std::string terms(Trim(selection));
  if (!terms.empty() && !editable && link.empty()) {
    std::wstring brief = Widen(terms);
    if (brief.size() > 28) brief = brief.substr(0, 27) + L"\u2026";
    items.push_back({{"id", "search"}, {"label", "Search " + app().settings().Engine().name + " for \u201C" + Narrow(brief) + "\u201D"}});
    separator();
  }

  // Entries that lead to Edge services or duplicate ours are left out.
  static const std::set<std::string> kHidden = {"openLinkInNewWindow", "share",       "webSelect",      "webCapture",
                                                "magnifyImage",        "copilot",     "createQrCode",   "searchWeb",
                                                "visualSearch",        "addToCollections", "openInImmersiveReader",
                                                "readAloud",           "translate",   "smartExplore",   "openLinkAs",
                                                "sendTabToSelf"};
  std::function<void(ICoreWebView2ContextMenuItemCollection*)> add = [&](ICoreWebView2ContextMenuItemCollection* list) {
    UINT32 count = 0;
    list->get_Count(&count);
    for (UINT32 i = 0; i < count; i++) {
      ComPtr<ICoreWebView2ContextMenuItem> item;
      if (FAILED(list->GetValueAtIndex(i, &item))) continue;
      COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND kind{};
      INT32 command = -1;
      item->get_Kind(&kind);
      item->get_CommandId(&command);
      std::string name = GetText(item.Get(), &ICoreWebView2ContextMenuItem::get_Name);
      if (kind == COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_SEPARATOR) {
        separator();
        continue;
      }
      if (kHidden.contains(name) || kind == COREWEBVIEW2_CONTEXT_MENU_ITEM_KIND_SUBMENU) continue;
      std::string label, raw = GetText(item.Get(), &ICoreWebView2ContextMenuItem::get_Label);
      for (size_t c = 0; c < raw.size(); c++) {  // "&Back" -> "Back", "A && B" -> "A & B"
        if (raw[c] == '&' && c + 1 < raw.size()) c++;
        label += raw[c];
      }
      if (label.empty()) continue;
      items.push_back({{"id", "#" + std::to_string(command)},
                       {"label", label},
                       {"shortcut", GetText(item.Get(), &ICoreWebView2ContextMenuItem::get_ShortcutKeyDescription)},
                       {"enabled", GetFlag(item.Get(), &ICoreWebView2ContextMenuItem::get_IsEnabled)},
                       {"checked", GetFlag(item.Get(), &ICoreWebView2ContextMenuItem::get_IsChecked)}});
    }
  };
  if (source) add(source.Get());
  while (!items.empty() && items.back().contains("separator")) items.erase(items.size() - 1);
  args->put_Handled(TRUE);
  if (items.empty()) return;

  ComPtr<ICoreWebView2Deferral> deferral;
  args->GetDeferral(&deferral);
  ComPtr<ICoreWebView2ContextMenuRequestedEventArgs> held = args;
  RECT content = ContentRect();
  json data = {{"items", items}, {"point", {at.x + content.left, at.y + content.top}}};
  OpenOverlay("menu", data, [this, held, deferral, link, terms](const json& value) {
    std::string id = value.is_string() ? value.get<std::string>() : "";
    if (id.starts_with("#")) held->put_SelectedCommandId(std::stoi(id.substr(1)));
    deferral->Complete();
    if (closing_ || id.empty() || id[0] == '#') return;
    if (id == "open-tab") OpenUrl(link, false, active_);
    else if (id == "search") OpenUrl(SearchUrl(app().settings().Engine().url, terms), true, active_);
    else if (id == "open-window" || id == "open-private")
      app().NewWindow(id == "open-private")->tabs().front()->Navigate(link);
  });
}

}  // namespace howl
