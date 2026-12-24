#include "app/tab.h"

#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "app/app.h"

namespace howl {

#define TAB_EVENT(Handler, Args, Body)                          \
  Callback<Handler>([weak](ICoreWebView2*, Args* args) -> HRESULT { \
    (void)args;                                                 \
    if (auto self = weak.lock()) Guard([&] { self->Body; });    \
    return S_OK;                                                \
  }).Get()

#define TAB_EVENT_DO(Handler, Args, ...)                            \
  Callback<Handler>([weak](ICoreWebView2*, Args* args) -> HRESULT { \
    (void)args;                                                     \
    if (auto self = weak.lock()) Guard([&] __VA_ARGS__);            \
    return S_OK;                                                    \
  }).Get()

static App& app() { return App::Get(); }

const char* PageName(Page page) {
  switch (page) {
    case Page::NewTab: return "newtab";
    case Page::Settings: return "settings";
    case Page::History: return "history";
    case Page::Bookmarks: return "bookmarks";
    case Page::Passwords: return "passwords";
    case Page::Error: return "error";
    case Page::Certificate: return "certificate";
    case Page::Crash: return "crash";
    default: return "web";
  }
}

bool WebPermissionName(COREWEBVIEW2_PERMISSION_KIND kind, std::string* name) {
  switch (kind) {
    case COREWEBVIEW2_PERMISSION_KIND_CAMERA: *name = "camera"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_MICROPHONE: *name = "microphone"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_GEOLOCATION: *name = "location"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_NOTIFICATIONS: *name = "notifications"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_CLIPBOARD_READ: *name = "clipboard"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_MULTIPLE_AUTOMATIC_DOWNLOADS: *name = "downloads"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_FILE_READ_WRITE: *name = "files"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_LOCAL_FONTS: *name = "fonts"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_MIDI_SYSTEM_EXCLUSIVE_MESSAGES: *name = "midi"; return true;
    case COREWEBVIEW2_PERMISSION_KIND_WINDOW_MANAGEMENT: *name = "windows"; return true;
    default: return false;  // autoplay, sensors, persistent storage: the engine's defaults are fine
  }
}

// ---- State

void Tab::Changed() { window_->TabChanged(this); }

std::string Tab::SecurityState() const {
  if (page_ == Page::Certificate) return "certificate";
  if (page_ != Page::Web) return "internal";
  auto parts = SplitUrl(url_);
  if (!parts) return "internal";
  if (parts->scheme == "https") {
    auto& allowed = window_->allowed_certificate_hosts;
    return allowed.contains(parts->host) ? "certificate" : "secure";
  }
  if (parts->scheme == "file") return "file";
  bool local = parts->host == "localhost" || parts->host == "127.0.0.1" || parts->host == "[::1]" ||
               parts->host.ends_with(".localhost");
  return local ? "local" : "insecure";
}

std::string Tab::LoginPageOrigin() const {
  if (!web_ || page_ != Page::Web || !committed_ || SecurityState() == "certificate") return {};
  std::string source = GetText(web_.Get(), &ICoreWebView2::get_Source);
  return source.starts_with("https://") || source.starts_with("http://") ? OriginOf(source) : std::string();
}

json Tab::ToJson() const {
  json j = {{"id", id_},
            {"title", title_},
            {"url", shown_url()},
            {"icon", icon_},
            {"page", PageName(page_)},
            {"loading", loading_},
            {"audible", audible_},
            {"muted", muted_},
            {"pinned", pinned},
            {"asleep", suspended_ || (!to_load_.empty() && !controller_ && !creating_)},
            {"canGoBack", page_ == Page::Certificate ? CoversDocument() : can_back_},
            {"canGoForward", can_forward_},
            {"security", SecurityState()},
            {"blocked", blocked_},
            {"blockedPopups", blocked_popups_.size()},
            {"shield", shield_ && app().settings().blocking},
            {"login", !agent_ || agent_->forms() == PageAgent::Forms::None ? "none"
                      : agent_->forms() == PageAgent::Forms::Usable        ? "form"
                                                                           : "frame"},
            {"zoom", zoom_}};
  if (page_ == Page::Error) j["error"] = {{"status", error_status_}, {"host", HostOf(url_)}};
  if (page_ == Page::Certificate)
    j["certificate"] = {{"host", certificate_.host},           {"subject", certificate_.subject},
                        {"issuer", certificate_.issuer},       {"validFrom", certificate_.valid_from},
                        {"validTo", certificate_.valid_to},    {"status", certificate_.status}};
  return j;
}

SessionTab Tab::ToSession() const {
  return {to_load_.empty() ? shown_url() : to_load_, title_, pinned, muted_};
}

void Tab::ShowInternal(Page page) {
  page_ = page;
  url_ = std::string("howl://") + PageName(page);
  title_ = page == Page::NewTab     ? "New tab"
           : page == Page::Settings ? "Settings"
           : page == Page::History  ? "History"
           : page == Page::Passwords ? "Passwords"
                                     : "Bookmarks";
  icon_.clear();
  window_->TabPageChanged(this);
}

void Tab::RestoreAsleep(const SessionTab& saved) {
  pinned = saved.pinned;
  muted_ = saved.muted;
  for (Page page : {Page::NewTab, Page::Settings, Page::History, Page::Bookmarks, Page::Passwords}) {
    if (saved.url == std::string("howl://") + PageName(page)) {
      ShowInternal(page);
      return;
    }
  }
  page_ = Page::Web;
  url_ = to_load_ = saved.url;
  title_ = saved.title.empty() ? saved.url : saved.title;
  if (!window_->is_private()) {
    std::string png = app().storage().Icon(HostOf(saved.url));
    if (!png.empty()) icon_ = app().AddIcon(png);
  }
}

// ---- Navigation

void Tab::Navigate(const std::string& url, bool typed, bool scheme_guessed) {
  typed_ = typed;
  http_fallback_ = scheme_guessed ? "http" + url.substr(5) : std::string();
  pending_url_ = url;
  loading_ = true;
  if (web_) {
    HRESULT hr = web_->Navigate(Widen(url).c_str());
    if (FAILED(hr)) {
      loading_ = false;
      page_ = Page::Error;
      url_ = url;
      pending_url_.clear();
      error_status_ = COREWEBVIEW2_WEB_ERROR_STATUS_UNEXPECTED_ERROR;
      window_->TabPageChanged(this);
    }
  } else {
    to_load_ = url;
    Create();
  }
  Changed();
}

void Tab::Wake() {
  last_active = NowMs();
  if (!controller_ && !creating_ && (!to_load_.empty() || popup_args_)) {
    loading_ = true;
    Create();
  }
}

void Tab::Reload(bool bypass_cache) {
  if (!web_) return Wake();
  if (page_ == Page::Crash || page_ == Page::Error || page_ == Page::Certificate) {
    if (hung_) return Recreate();
    // A failed document has nothing to reload; ask for the address again.
    return page_ == Page::Crash ? (void)web_->Reload() : Navigate(url_);
  }
  if (page_ == Page::Web && !committed_) return Navigate(url_);  // stopped before it arrived
  if (bypass_cache) web_->CallDevToolsProtocolMethod(L"Page.reload", L"{\"ignoreCache\":true}", IgnoreResult());
  else web_->Reload();
}

void Tab::Stop() {
  transient = false;
  if (web_) web_->Stop();
  if (loading_ && page_ != Page::Web) pending_url_.clear();
}
void Tab::GoBack() {
  if (!web_) return;
  if (page_ == Page::Certificate && CoversDocument()) {
    // The refused site never replaced the previous page, so that page is still there.
    url_ = GetText(web_.Get(), &ICoreWebView2::get_Source);
    std::string title = GetText(web_.Get(), &ICoreWebView2::get_DocumentTitle);
    title_ = title.empty() ? url_ : title;
    page_ = Page::Web;
    OnFavicon();
    window_->TabPageChanged(this);
    return;
  }
  web_->GoBack();
}
bool Tab::CoversDocument() const {
  return page_ == Page::Certificate && web_ && GetText(web_.Get(), &ICoreWebView2::get_Source) != "about:blank";
}
void Tab::GoForward() {
  if (web_) web_->GoForward();
}

void Tab::ProceedPastCertificate() {
  if (page_ != Page::Certificate || certificate_.status == COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_REVOKED) return;
  window_->allowed_certificate_hosts.insert(certificate_.host);
  Navigate(url_);
}

void Tab::Recreate() {
  std::string url = url_;
  Close();
  hung_ = false;
  Navigate(url);
}

void Tab::SetMuted(bool muted) {
  muted_ = muted;
  if (auto w8 = As<ICoreWebView2_8>(web_)) w8->put_IsMuted(muted);
  Changed();
}

void Tab::SetZoom(double factor) {
  if (!controller_ || page_ != Page::Web) return;
  factor = std::clamp(factor, 0.25, 5.0);
  controller_->put_ZoomFactor(factor);
  ZoomChosen(factor);
}

void Tab::ZoomChosen(double factor) {
  zoom_ = factor;
  std::string host = HostOf(url_);
  if (page_ == Page::Web && !window_->is_private() && !host.empty())
    app().storage().SetZoom(host, std::fabs(factor - 1) < 0.001 ? 0 : factor);
  Changed();
}

void Tab::ApplySiteZoom() {
  zoom_ = window_->is_private() ? 0 : app().storage().Zoom(HostOf(url_));
  if (zoom_ == 0) zoom_ = 1;
  // The engine keeps its own zoom per site and may have switched already.
  double now = 1;
  controller_->get_ZoomFactor(&now);
  if (std::fabs(now - zoom_) > 0.001) controller_->put_ZoomFactor(zoom_);
}

void Tab::Layout(const RECT& bounds, bool visible) {
  // Until something has committed there is only the dark backdrop to show.
  bool show = visible && page_ == Page::Web && committed_;
  if (controller_ && !hollow_) {
    if (!EqualRect(&bounds_, &bounds)) controller_->put_Bounds(bounds);
    bounds_ = bounds;
    if (show != visible_) controller_->put_IsVisible(show);
  }
  if (show && suspended_) {
    suspended_ = false;  // the engine resumes a view when it becomes visible
    Changed();
  }
  visible_ = show;
}

void Tab::MaybeSuspend(int64_t idle_ms) {
  if (!web_ || suspended_ || visible_ || audible_ || loading_ || page_ != Page::Web) return;
  if (window_->active() == this || NowMs() - last_active < idle_ms || app().downloads().OwnsActive(web_.Get())) return;
  auto w3 = As<ICoreWebView2_3>(web_);
  if (!w3) return;
  std::weak_ptr<Tab> weak = weak_from_this();
  w3->TrySuspend(Callback<ICoreWebView2TrySuspendCompletedHandler>([weak](HRESULT hr, BOOL done) {
                   auto self = weak.lock();
                   if (self && SUCCEEDED(hr) && done && !self->visible_) {
                     self->suspended_ = true;
                     self->Changed();
                   }
                   return S_OK;
                 }).Get());
}

void Tab::AskUnsaved(std::function<void(bool)> done) {
  if (!web_ || page_ != Page::Web || suspended_ || hung_ || hollow_ || !committed_) return done(false);
  static const wchar_t kAsk[] =
      L"(()=>{if(!navigator.userActivation.hasBeenActive)return false;"
      L"const e=document.createEvent('BeforeUnloadEvent');e.initEvent('beforeunload',false,true);"
      L"dispatchEvent(e);return e.defaultPrevented||!!e.returnValue})()";
  auto once = std::make_shared<std::function<void(bool)>>(std::move(done));
  auto finish = [once](bool unsaved) {
    if (!*once) return;
    auto f = std::move(*once);
    *once = nullptr;
    f(unsaved);
  };
  web_->ExecuteScript(kAsk, Callback<ICoreWebView2ExecuteScriptCompletedHandler>([finish](HRESULT hr, LPCWSTR result) {
                              Guard([&] { finish(SUCCEEDED(hr) && result && wcscmp(result, L"true") == 0); });
                              return S_OK;
                            }).Get());
  app().After(500, [finish] { finish(false); });  // a busy page does not get to keep its tab
}

void Tab::Sleep() {
  std::string url = shown_url();
  Close();
  if (page_ == Page::Web || page_ == Page::Crash) {
    page_ = Page::Web;
    to_load_ = url;
  }
}

void Tab::Close() {
  if (popup_deferral_) popup_deferral_->Complete();
  popup_deferral_ = nullptr;
  popup_args_ = nullptr;
  if (controller_) {
    if (app().downloads().OwnsActive(web_.Get())) {
      if (committed_) {
        controller_->put_IsVisible(FALSE);
        web_->Stop();
        if (auto w8 = As<ICoreWebView2_8>(web_)) w8->put_IsMuted(TRUE);
      }
      app().downloads().Adopt(controller_, web_, window_->hwnd());
    } else {
      controller_->Close();
    }
  }
  if (agent_) agent_->Detach();
  agent_ = nullptr;
  controller_ = nullptr;
  web_ = nullptr;
  bounds_ = {};
  attached_ = filtering_ = false;
  creating_ = suspended_ = audible_ = hollow_ = visible_ = loading_ = can_back_ = can_forward_ = committed_ = false;
}

// ---- Creating the web view

void Tab::AdoptPopup(ICoreWebView2NewWindowRequestedEventArgs* args, ICoreWebView2Deferral* deferral) {
  popup_args_ = args;
  popup_deferral_ = deferral;
  transient = true;
  page_ = Page::Web;
  url_ = "about:blank";
  title_ = "Loading";
  pending_url_ = GetText(args, &ICoreWebView2NewWindowRequestedEventArgs::get_Uri);
  loading_ = true;
  Create();
}

void Tab::Create() {
  if (creating_ || controller_ || !app().env()) return;  // StartViews wakes the active tab later
  creating_ = true;
  std::weak_ptr<Tab> weak = weak_from_this();
  app().WhenFiltersReady([weak] {
    auto self = weak.lock();
    if (!self || !app().env()) return;
    ComPtr<ICoreWebView2ControllerOptions> options;
    app().env()->CreateCoreWebView2ControllerOptions(&options);
    bool priv = self->window_->is_private();
    options->put_ProfileName(priv ? L"private" : L"main");
    options->put_IsInPrivateModeEnabled(priv);
    if (auto o3 = As<ICoreWebView2ControllerOptions3>(options)) o3->put_DefaultBackgroundColor(kBackground);
    HRESULT hr = app().env()->CreateCoreWebView2ControllerWithOptions(
        self->window_->hwnd(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            [weak](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
              auto tab = weak.lock();
              if (!tab || !tab->creating_) {
                if (controller) controller->Close();
                return S_OK;
              }
              tab->creating_ = false;
              if (FAILED(result) || !controller) {
                Log("Tab view failed: " + std::to_string(result));
                tab->loading_ = false;
                tab->page_ = Page::Crash;
                tab->window_->TabPageChanged(tab.get());
                return S_OK;
              }
              tab->controller_ = controller;
              Guard([&] { tab->Attach(); });
              return S_OK;
            })
            .Get());
    if (FAILED(hr)) self->creating_ = false;
  });
}

void Tab::Attach() {
  controller_->get_CoreWebView2(&web_);
  if (auto c2 = As<ICoreWebView2Controller2>(controller_)) c2->put_DefaultBackgroundColor(kBackground);
  controller_->put_IsVisible(FALSE);
  visible_ = false;

  ComPtr<ICoreWebView2Settings> settings;
  web_->get_Settings(&settings);
  settings->put_IsWebMessageEnabled(FALSE);  // pages have no way to talk to the host
  settings->put_AreHostObjectsAllowed(FALSE);
  settings->put_IsBuiltInErrorPageEnabled(FALSE);
  if (auto s6 = As<ICoreWebView2Settings6>(settings)) s6->put_IsSwipeNavigationEnabled(TRUE);
  if (auto w13 = As<ICoreWebView2_13>(web_)) {
    ComPtr<ICoreWebView2Profile> profile;
    if (SUCCEEDED(w13->get_Profile(&profile))) {
      profile->put_PreferredColorScheme(COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK);
      if (auto p3 = As<ICoreWebView2Profile3>(profile))  // our own lists do this job
        p3->put_PreferredTrackingPreventionLevel(COREWEBVIEW2_TRACKING_PREVENTION_LEVEL_NONE);
    }
  }
  ApplySettings();
  if (muted_) SetMuted(true);

  std::weak_ptr<Tab> weak = weak_from_this();
  EventRegistrationToken token;

  web_->add_NavigationStarting(
      TAB_EVENT_DO(ICoreWebView2NavigationStartingEventHandler, ICoreWebView2NavigationStartingEventArgs, {
        std::string uri = GetText(args, &ICoreWebView2NavigationStartingEventArgs::get_Uri);
        COREWEBVIEW2_NAVIGATION_KIND kind = COREWEBVIEW2_NAVIGATION_KIND_NEW_DOCUMENT;
        if (auto a3 = As<ICoreWebView2NavigationStartingEventArgs3>(args)) a3->get_NavigationKind(&kind);
        self->reload_ = kind == COREWEBVIEW2_NAVIGATION_KIND_RELOAD;
        self->history_move_ = kind == COREWEBVIEW2_NAVIGATION_KIND_BACK_OR_FORWARD;
        self->to_load_ = self->requested_ = uri;
        self->loading_ = true;
        self->hung_ = false;
        self->error_status_ = 0;
        if (self->page_ == Page::Crash) self->pending_url_ = uri;
        self->window_->DropPrompts(self->id_, false);
        self->Changed();
      }),
      &token);
  web_->add_ContentLoading(TAB_EVENT(ICoreWebView2ContentLoadingEventHandler, ICoreWebView2ContentLoadingEventArgs,
                                     OnContentLoading(GetFlag(args, &ICoreWebView2ContentLoadingEventArgs::get_IsErrorPage))),
                           &token);
  web_->add_SourceChanged(
      TAB_EVENT_DO(ICoreWebView2SourceChangedEventHandler, ICoreWebView2SourceChangedEventArgs, {
        std::string previous = self->url_;
        self->url_ = GetText(self->web_.Get(), &ICoreWebView2::get_Source);
        // Pages that swap their address without loading (single-page apps) are visits too.
        if (!GetFlag(args, &ICoreWebView2SourceChangedEventArgs::get_IsNewDocument) && self->url_ != previous &&
            !self->window_->is_private() && HostOf(self->url_) != "")
          app().storage().AddVisit(self->url_, self->title_, false, NowMs());
        self->Changed();
      }),
      &token);
  web_->add_NavigationCompleted(
      TAB_EVENT_DO(ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2NavigationCompletedEventArgs, {
        COREWEBVIEW2_WEB_ERROR_STATUS status{};
        int http = 0;
        args->get_WebErrorStatus(&status);
        if (auto a2 = As<ICoreWebView2NavigationCompletedEventArgs2>(args)) a2->get_HttpStatusCode(&http);
        self->OnNavigationCompleted(GetFlag(args, &ICoreWebView2NavigationCompletedEventArgs::get_IsSuccess), status, http);
      }),
      &token);
  web_->add_HistoryChanged(TAB_EVENT_DO(ICoreWebView2HistoryChangedEventHandler, IUnknown, {
                             self->can_back_ = GetFlag(self->web_.Get(), &ICoreWebView2::get_CanGoBack);
                             self->can_forward_ = GetFlag(self->web_.Get(), &ICoreWebView2::get_CanGoForward);
                             self->Changed();
                           }),
                           &token);
  web_->add_DocumentTitleChanged(TAB_EVENT_DO(ICoreWebView2DocumentTitleChangedEventHandler, IUnknown, {
                                   if (self->page_ != Page::Web) return;
                                   std::string title = GetText(self->web_.Get(), &ICoreWebView2::get_DocumentTitle);
                                   self->title_ = title.empty() ? self->url_ : title;
                                   if (!title.empty() && !self->window_->is_private())
                                     app().storage().SetTitle(self->url_, title);
                                   self->Changed();
                                 }),
                                 &token);
  web_->add_PermissionRequested(TAB_EVENT(ICoreWebView2PermissionRequestedEventHandler,
                                          ICoreWebView2PermissionRequestedEventArgs, OnPermission(args)),
                                &token);
  web_->add_NewWindowRequested(TAB_EVENT(ICoreWebView2NewWindowRequestedEventHandler,
                                         ICoreWebView2NewWindowRequestedEventArgs, OnNewWindow(args)),
                               &token);
  web_->add_WindowCloseRequested(TAB_EVENT_DO(ICoreWebView2WindowCloseRequestedEventHandler, IUnknown, {
                                   self->hollow_ = !self->committed_;
                                   // Closing it at once would do the same, so the engine gets time to finish.
                                   app().After(self->hollow_ ? 600 : 0, [weak] {
                                     if (auto tab = weak.lock()) tab->window_->CloseTab(tab->id_);
                                   });
                                 }),
                                 &token);
  web_->add_ContainsFullScreenElementChanged(
      TAB_EVENT_DO(ICoreWebView2ContainsFullScreenElementChangedEventHandler, IUnknown, {
        if (self->window_->active() == self.get())
          self->window_->SetContentFullscreen(GetFlag(self->web_.Get(), &ICoreWebView2::get_ContainsFullScreenElement));
      }),
      &token);
  web_->add_ProcessFailed(TAB_EVENT_DO(ICoreWebView2ProcessFailedEventHandler, ICoreWebView2ProcessFailedEventArgs, {
                            COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                            args->get_ProcessFailedKind(&kind);
                            self->OnProcessFailed(kind);
                          }),
                          &token);
  if (auto w4 = As<ICoreWebView2_4>(web_))
    w4->add_DownloadStarting(
        TAB_EVENT_DO(ICoreWebView2DownloadStartingEventHandler, ICoreWebView2DownloadStartingEventArgs,
                  { app().downloads().Start(self.get(), self->window_->is_private(), self->window_->hwnd(), args); }),
        &token);
  if (auto w8 = As<ICoreWebView2_8>(web_))
    w8->add_IsDocumentPlayingAudioChanged(
        TAB_EVENT_DO(ICoreWebView2IsDocumentPlayingAudioChangedEventHandler, IUnknown, {
          self->audible_ = GetFlag(As<ICoreWebView2_8>(self->web_).Get(), &ICoreWebView2_8::get_IsDocumentPlayingAudio);
          self->last_active = NowMs();  // silence starts the idle clock again
          self->Changed();
        }),
        &token);
  if (auto w11 = As<ICoreWebView2_11>(web_))
    w11->add_ContextMenuRequested(TAB_EVENT(ICoreWebView2ContextMenuRequestedEventHandler,
                                            ICoreWebView2ContextMenuRequestedEventArgs,
                                            window_->ShowPageMenu(self.get(), args)),
                                  &token);
  if (auto w14 = As<ICoreWebView2_14>(web_))
    w14->add_ServerCertificateErrorDetected(TAB_EVENT(ICoreWebView2ServerCertificateErrorDetectedEventHandler,
                                                      ICoreWebView2ServerCertificateErrorDetectedEventArgs,
                                                      OnCertificateError(args)),
                                            &token);
  if (auto w15 = As<ICoreWebView2_15>(web_))
    w15->add_FaviconChanged(TAB_EVENT(ICoreWebView2FaviconChangedEventHandler, IUnknown, OnFavicon()), &token);

  controller_->add_AcceleratorKeyPressed(
      Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
          [weak](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) {
            bool down = false;
            KeyPress key = ReadKey(args, &down);
            auto self = weak.lock();
            if (self && down) Guard([&] {
                if (self->window_->OnKey(key, true)) args->put_Handled(TRUE);
              });
            return S_OK;
          })
          .Get(),
      &token);
  controller_->add_GotFocus(Callback<ICoreWebView2FocusChangedEventHandler>([weak](ICoreWebView2Controller*, IUnknown*) {
                              if (auto self = weak.lock()) self->window_->PageFocused();
                              return S_OK;
                            }).Get(),
                            &token);
  controller_->add_MoveFocusRequested(
      Callback<ICoreWebView2MoveFocusRequestedEventHandler>(
          [weak](ICoreWebView2Controller*, ICoreWebView2MoveFocusRequestedEventArgs* args) {
            COREWEBVIEW2_MOVE_FOCUS_REASON reason{};
            args->get_Reason(&reason);
            args->put_Handled(TRUE);
            if (auto self = weak.lock()) self->window_->PageTabbedOut(reason);
            return S_OK;
          })
          .Get(),
      &token);
  controller_->add_ZoomFactorChanged(
      Callback<ICoreWebView2ZoomFactorChangedEventHandler>([weak](ICoreWebView2Controller* sender, IUnknown*) {
        auto self = weak.lock();
        double factor = 1;
        if (!self || FAILED(sender->get_ZoomFactor(&factor))) return S_OK;
        // Raised for Ctrl+wheel, not for put_ZoomFactor.
        if (std::fabs(factor - self->zoom_) > 0.001) Guard([&] { self->ZoomChosen(factor); });
        return S_OK;
      }).Get(),
      &token);

  if (popup_args_) {
    // Order matters: settings first, then the hand-over, then the request filter.
    popup_args_->put_NewWindow(web_.Get());
    popup_args_->put_Handled(TRUE);
    AttachFilter();
    popup_deferral_->Complete();
    popup_args_ = nullptr;
    popup_deferral_ = nullptr;
    AttachAgent([] {});  // may come after the first document, which it then joins
  } else {
    AttachFilter();
    AttachAgent([] {});  // its calls are on their way before the navigation is
    std::string url = to_load_;
    if (FAILED(web_->Navigate(Widen(url).c_str())))
      OnNavigationCompleted(false, COREWEBVIEW2_WEB_ERROR_STATUS_UNEXPECTED_ERROR, 0);
  }
  window_->TabPageChanged(this);
}

void Tab::AttachFilter() {
  attached_ = true;
  UpdateFilter();
  EventRegistrationToken token;
  std::weak_ptr<Tab> weak = weak_from_this();
  web_->add_WebResourceRequested(TAB_EVENT(ICoreWebView2WebResourceRequestedEventHandler,
                                           ICoreWebView2WebResourceRequestedEventArgs, OnResourceRequested(args)),
                                 &token);
}

// With the filter on, the engine asks this process about every request and waits for the answer.
void Tab::UpdateFilter() {
  bool on = app().settings().blocking;
  if (on == filtering_) return;
  filtering_ = on;
  constexpr auto all = COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL;
  constexpr auto kinds = COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL;
  if (auto w22 = As<ICoreWebView2_22>(web_)) {
    if (on) w22->AddWebResourceRequestedFilterWithRequestSourceKinds(L"*", all, kinds);
    else w22->RemoveWebResourceRequestedFilterWithRequestSourceKinds(L"*", all, kinds);
  } else {
    if (on) web_->AddWebResourceRequestedFilter(L"*", all);
    else web_->RemoveWebResourceRequestedFilter(L"*", all);
  }
}

void Tab::AttachAgent(std::function<void()> ready) {
  std::weak_ptr<Tab> weak = weak_from_this();
  PageAgent::Events events;
  events.origin = [weak] {
    auto self = weak.lock();
    return self ? self->LoginPageOrigin() : std::string();
  };
  events.fields = [weak] {
    auto self = weak.lock();
    if (!self) return;
    self->Changed();
    app().passwords().PageSettled(self.get());
  };
  events.username = [weak](const std::string& origin, SecureBytes username) {
    if (auto self = weak.lock()) app().passwords().NameTyped(self.get(), origin, std::move(username));
  };
  events.login = [weak](const std::string& origin, SecureBytes username, SecureBytes password) {
    if (auto self = weak.lock()) app().passwords().LoginSent(self.get(), origin, std::move(username), std::move(password));
  };
  agent_ = std::make_shared<PageAgent>(std::move(events));
  agent_->Attach(web_.Get(), !window_->is_private(), std::move(ready));
}

void Tab::ApplySettings() {
  if (!web_) return;
  if (attached_) UpdateFilter();
  ComPtr<ICoreWebView2Settings> settings;
  web_->get_Settings(&settings);
  if (auto s8 = As<ICoreWebView2Settings8>(settings)) s8->put_IsReputationCheckingRequired(app().settings().smartscreen);
  if (auto s4 = As<ICoreWebView2Settings4>(settings)) {
    s4->put_IsPasswordAutosaveEnabled(FALSE);  // the vault does this, see passwords.h
    s4->put_IsGeneralAutofillEnabled(FALSE);
  }
}

// ---- Page life cycle

void Tab::OnContentLoading(bool error_page) {
  document_++;
  error_status_ = error_page ? -1 : 0;  // the reason arrives with NavigationCompleted
  requested_.clear();
  if (error_page) return;
  url_ = GetText(web_.Get(), &ICoreWebView2::get_Source);
  bool first = !committed_;
  committed_ = true;
  transient = false;
  to_load_.clear();
  pending_url_.clear();
  http_fallback_.clear();
  blocked_ = 0;
  blocked_hosts_.clear();
  blocked_popups_.clear();
  icon_.clear();
  if (history_move_ && url_ == "about:blank") {  // back at the very start of the tab
    loading_ = false;
    ShowInternal(Page::NewTab);
    return;
  }
  std::string host = HostOf(url_);
  filter_host_ = host;
  shield_ = app().BlockingEnabledFor(host, window_);
  std::string title = GetText(web_.Get(), &ICoreWebView2::get_DocumentTitle);
  title_ = title.empty() ? url_ : title;
  if (!host.empty() && !reload_ && !window_->is_private()) app().storage().AddVisit(url_, title, typed_, NowMs());
  typed_ = false;
  ApplySiteZoom();
  if (auto c2 = As<ICoreWebView2Controller2>(controller_)) c2->put_DefaultBackgroundColor(kBackground);
  if (page_ != Page::Web || first) {
    page_ = Page::Web;
    window_->TabPageChanged(this);
  }
  if (agent_) agent_->DocumentChanged();
  HideElements();
  ChooseBackground();
  Changed();
}

void Tab::OnNavigationCompleted(bool success, int status, int http_status) {
  loading_ = false;
  bool failed_document = error_status_ == -1;
  if (!failed_document) app().passwords().PageSettled(this);
  if (success || (http_status != 0 && !failed_document)) {
    Changed();
    return;
  }
  // A navigation that turns into a download is reported as an aborted connection, but unlike a
  // real one it never replaces the document.
  bool download = !failed_document && status == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED;
  if (status == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED || download) {
    // Stopped, or replaced by another navigation.
    pending_url_.clear();
    to_load_.clear();
    if (!committed_ && transient) {
      // Opened only to download something. DownloadStarting is raised after this event, and the
      // view has to live until then.
      std::weak_ptr<Tab> weak = weak_from_this();
      app().After(1000, [weak] {
        auto tab = weak.lock();
        if (tab && !tab->committed_ && !tab->loading_) tab->window_->CloseTab(tab->id_, false);
      });
    }
    Changed();
    return;
  }
  bool unreachable = status == COREWEBVIEW2_WEB_ERROR_STATUS_CANNOT_CONNECT ||
                     status == COREWEBVIEW2_WEB_ERROR_STATUS_TIMEOUT ||
                     status == COREWEBVIEW2_WEB_ERROR_STATUS_SERVER_UNREACHABLE ||
                     status == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_RESET ||
                     status == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED ||
                     status == COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
  if (!http_fallback_.empty() && unreachable) {
    std::string http = std::move(http_fallback_);
    http_fallback_.clear();
    Navigate(http, true);
    return;
  }
  if (!to_load_.empty()) url_ = std::move(to_load_);
  to_load_.clear();
  pending_url_.clear();
  http_fallback_.clear();
  committed_ = true;
  icon_.clear();
  std::string host = HostOf(url_);
  title_ = host.empty() ? url_ : host;
  error_status_ = status;
  page_ = Page::Error;
  window_->TabPageChanged(this);
}

void Tab::OnCertificateError(ICoreWebView2ServerCertificateErrorDetectedEventArgs* args) {
  std::string uri = GetText(args, &ICoreWebView2ServerCertificateErrorDetectedEventArgs::get_RequestUri);
  std::string host = HostOf(uri);
  COREWEBVIEW2_WEB_ERROR_STATUS status{};
  args->get_ErrorStatus(&status);
  if (window_->allowed_certificate_hosts.contains(host) &&
      status != COREWEBVIEW2_WEB_ERROR_STATUS_CERTIFICATE_REVOKED) {
    args->put_Action(COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_ALWAYS_ALLOW);
    return;
  }
  args->put_Action(COREWEBVIEW2_SERVER_CERTIFICATE_ERROR_ACTION_CANCEL);
  if (requested_.empty() || host != HostOf(requested_)) return;  // a subresource: refusing it is enough
  // The refused navigation itself only ends as "cancelled", so the warning is raised from here.
  certificate_ = {host};
  certificate_.status = status;
  ComPtr<ICoreWebView2Certificate> certificate;
  if (SUCCEEDED(args->get_ServerCertificate(&certificate)) && certificate) {
    certificate_.subject = GetText(certificate.Get(), &ICoreWebView2Certificate::get_Subject);
    certificate_.issuer = GetText(certificate.Get(), &ICoreWebView2Certificate::get_Issuer);
    certificate->get_ValidFrom(&certificate_.valid_from);
    certificate->get_ValidTo(&certificate_.valid_to);
  }
  url_ = std::move(requested_);
  requested_.clear();
  to_load_.clear();
  pending_url_.clear();
  http_fallback_.clear();
  icon_.clear();
  title_ = host;
  loading_ = false;
  committed_ = true;
  page_ = Page::Certificate;
  window_->TabPageChanged(this);
}

void Tab::OnProcessFailed(COREWEBVIEW2_PROCESS_FAILED_KIND kind) {
  switch (kind) {
    case COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED: app().Post([] { app().EngineCrashed(); });
      break;
    case COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED:
      loading_ = audible_ = false;
      page_ = Page::Crash;
      if (window_->active() == this) window_->SetContentFullscreen(false);
      window_->TabPageChanged(this);
      break;
    case COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE:
      if (!hung_) window_->ShowUnresponsive(this);
      hung_ = true;
      break;
    default:
      break;  // the engine restarts its helpers by itself
  }
}

void Tab::OnFavicon() {
  auto w15 = As<ICoreWebView2_15>(web_);
  std::weak_ptr<Tab> weak = weak_from_this();
  uint64_t document = document_;
  w15->GetFavicon(COREWEBVIEW2_FAVICON_IMAGE_FORMAT_PNG,
                  Callback<ICoreWebView2GetFaviconCompletedHandler>([weak, document](HRESULT hr, IStream* stream) {
                    auto self = weak.lock();
                    if (!self || FAILED(hr) || !stream || self->document_ != document) return S_OK;
                    std::string png;
                    char buffer[4096];
                    ULONG read = 0;
                    while (SUCCEEDED(stream->Read(buffer, sizeof buffer, &read)) && read && png.size() < 1 << 20)
                      png.append(buffer, read);
                    if (png.empty()) return S_OK;
                    self->icon_ = app().AddIcon(png);
                    std::string host = HostOf(self->url_);
                    if (!self->window_->is_private() && !host.empty())
                      Guard([&] { app().storage().SetIcon(host, png); });
                    self->Changed();
                    return S_OK;
                  }).Get());
}

// The area behind a page stays dark while it loads. A page that sets no background of its own
// and uses dark text was written for a white canvas, so it gets one as soon as that is certain.
void Tab::ChooseBackground() {
  static const std::string kScript = R"js(
new Promise(done => {
  const start = performance.now();
  const parse = c => (c.match(/[\d.]+/g) || [0, 0, 0, 0]).map(Number);
  const opaque = e => { const c = parse(getComputedStyle(e).backgroundColor); return c.length < 4 || c[3] > 0.5; };
  const covered = e => { for (; e; e = e.parentElement) if (opaque(e)) return true; return false; };
  const darkText = e => { const c = parse(getComputedStyle(e).color); return 0.3 * c[0] + 0.6 * c[1] + 0.1 * c[2] < 128; };
  const decide = () => {
    const age = performance.now() - start, body = document.body;
    if (!body) return age > 10000 ? 'dark' : null;
    const waiting = [...document.querySelectorAll('link[rel~=stylesheet]')]
      .some(l => !l.sheet && !l.disabled && matchMedia(l.media || 'all').matches);
    if (waiting && age < 5000) return null;
    if (opaque(document.documentElement) || opaque(body)) return 'dark';
    const walker = document.createTreeWalker(body, NodeFilter.SHOW_TEXT);
    for (let n, seen = 0; seen < 40 && (n = walker.nextNode());) {
      const e = n.parentElement;
      if (!n.data.trim() || !e || /^(SCRIPT|STYLE|NOSCRIPT)$/.test(e.tagName) || !e.getClientRects().length) continue;
      seen++;
      if (!covered(e) && darkText(e)) return 'light';
    }
    if (document.readyState !== 'complete' || age < 1500) return null;
    return darkText(body) && !covered(document.elementFromPoint(innerWidth / 2, innerHeight / 2)) ? 'light' : 'dark';
  };
  const poll = () => { const r = decide(); if (r) done(r); else setTimeout(poll, 40); };
  poll();
}))js";
  json params = {{"expression", kScript}, {"awaitPromise", true}, {"returnByValue", true}};
  std::weak_ptr<Tab> weak = weak_from_this();
  uint64_t document = document_;
  web_->CallDevToolsProtocolMethod(
      L"Runtime.evaluate", Widen(params.dump()).c_str(),
      Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>([weak, document](HRESULT hr, LPCWSTR result) {
        auto self = weak.lock();
        if (!self || FAILED(hr) || !result || self->document_ != document || !self->controller_) return S_OK;
        json j = json::parse(Narrow(result), nullptr, false);
        if (j.is_object() && j.contains("result") && j["result"].value("value", json()) == "light")
          if (auto c2 = As<ICoreWebView2Controller2>(self->controller_)) c2->put_DefaultBackgroundColor(kWhite);
        return S_OK;
      }).Get());
}

void Tab::HideElements() {
  if (!shield_ || !app().settings().blocking || !app().filters() || filter_host_.empty()) return;
  auto selectors = app().filters()->HiddenSelectors(filter_host_);
  if (selectors.empty()) return;
  std::string script =
      "(()=>{const s=new CSSStyleSheet();for(const x of " + json(selectors).dump(-1, ' ', false, json::error_handler_t::replace) +
      ")try{s.insertRule(x+'{display:none!important}')}catch{}"
      "document.adoptedStyleSheets=[...document.adoptedStyleSheets,s]})()";
  web_->ExecuteScript(Widen(script).c_str(), nullptr);
}

// ---- Requests, popups, permissions

static ResourceType TypeOf(COREWEBVIEW2_WEB_RESOURCE_CONTEXT context) {
  switch (context) {
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT: return kSubdocument;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_STYLESHEET: return kStylesheet;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_IMAGE: return kImage;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_MEDIA: return kMedia;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FONT: return kFont;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_SCRIPT: return kScript;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_XML_HTTP_REQUEST:
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_FETCH:
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_EVENT_SOURCE: return kXhr;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_WEBSOCKET: return kWebsocket;
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_PING:
    case COREWEBVIEW2_WEB_RESOURCE_CONTEXT_CSP_VIOLATION_REPORT: return kPing;
    default: return kOther;
  }
}

void Tab::OnResourceRequested(ICoreWebView2WebResourceRequestedEventArgs* args) {
  if (!shield_ || !app().settings().blocking || !app().filters()) return;
  ComPtr<ICoreWebView2WebResourceRequest> request;
  if (FAILED(args->get_Request(&request)) || !request) return;
  COREWEBVIEW2_WEB_RESOURCE_CONTEXT context{};
  args->get_ResourceContext(&context);
  std::string uri = GetText(request.Get(), &ICoreWebView2WebResourceRequest::get_Uri);
  if (context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT && uri == to_load_) return;  // the page itself

  // The Referer names the frame that asked; without one, assume the top document did.
  std::string source;
  ComPtr<ICoreWebView2HttpRequestHeaders> headers;
  if (SUCCEEDED(request->get_Headers(&headers)) && headers) {
    LPWSTR referer = nullptr;
    if (SUCCEEDED(headers->GetHeader(L"Referer", &referer)) && referer) source = HostOf(Narrow(referer));
    CoTaskMemFree(referer);
  }
  if (source.empty()) source = filter_host_;
  if (!app().filters()->ShouldBlock(uri, source, TypeOf(context))) return;

  ComPtr<ICoreWebView2WebResourceResponse> response;
  app().env()->CreateWebResourceResponse(nullptr, 403, L"Blocked by Howl", L"", &response);
  args->put_Response(response.Get());
  CountBlocked(uri);
}

void Tab::CountBlocked(const std::string& url) {
  blocked_++;
  std::string host = HostOf(url);
  auto it = std::find_if(blocked_hosts_.begin(), blocked_hosts_.end(), [&](auto& p) { return p.first == host; });
  if (it != blocked_hosts_.end()) it->second++;
  else if (blocked_hosts_.size() < 200) blocked_hosts_.push_back({host, 1});
  Changed();
}

void Tab::OnNewWindow(ICoreWebView2NewWindowRequestedEventArgs* args) {
  std::string uri = GetText(args, &ICoreWebView2NewWindowRequestedEventArgs::get_Uri);
  bool gesture = GetFlag(args, &ICoreWebView2NewWindowRequestedEventArgs::get_IsUserInitiated);
  std::string origin = OriginOf(url_);
  if (!gesture) {
    std::optional<bool> allowed;
    if (window_->is_private()) {
      auto it = window_->private_permissions.find(origin + " popups");
      if (it != window_->private_permissions.end()) allowed = it->second;
    } else {
      allowed = app().storage().Permission(origin, "popups");
    }
    if (!allowed.value_or(false)) {
      args->put_Handled(TRUE);
      if (blocked_popups_.size() < 20) blocked_popups_.push_back(uri);
      Changed();
      return;
    }
  }
  if (shield_ && app().settings().blocking && app().filters() &&
      (app().filters()->ShouldBlock(uri, filter_host_, kPopup) || app().filters()->ShouldBlock(uri, filter_host_, kDocument))) {
    args->put_Handled(TRUE);
    CountBlocked(uri);
    return;
  }
  // Ctrl+click and middle click open behind the current tab; the button is already up again
  // when the event arrives, so its last-press flag is checked as well.
  bool background = GetKeyState(VK_CONTROL) < 0 || (GetAsyncKeyState(VK_MBUTTON) & 0x8001);
  if (GetKeyState(VK_SHIFT) < 0) background = false;
  window_->OpenPopup(this, args, background);
}

void Tab::OnPermission(ICoreWebView2PermissionRequestedEventArgs* args) {
  COREWEBVIEW2_PERMISSION_KIND kind{};
  args->get_PermissionKind(&kind);
  std::string name;
  if (!WebPermissionName(kind, &name)) return;
  std::string origin = OriginOf(GetText(args, &ICoreWebView2PermissionRequestedEventArgs::get_Uri));
  if (auto a3 = As<ICoreWebView2PermissionRequestedEventArgs3>(args)) a3->put_SavesInProfile(FALSE);
  if (auto a2 = As<ICoreWebView2PermissionRequestedEventArgs2>(args)) a2->put_Handled(TRUE);

  std::optional<bool> saved;
  if (window_->is_private()) {
    auto it = window_->private_permissions.find(origin + " " + name);
    if (it != window_->private_permissions.end()) saved = it->second;
  } else {
    saved = app().storage().Permission(origin, name);
  }
  auto& s = app().settings();
  const std::string* policy = name == "camera"          ? &s.camera
                              : name == "microphone"    ? &s.microphone
                              : name == "location"      ? &s.location
                              : name == "notifications" ? &s.notifications
                                                        : nullptr;
  if (!saved && policy && *policy == "block") saved = false;
  if (saved) {
    args->put_State(*saved ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);
    return;
  }
  ComPtr<ICoreWebView2Deferral> deferral;
  args->GetDeferral(&deferral);
  ComPtr<ICoreWebView2PermissionRequestedEventArgs> held = args;
  window_->AskPermission(this, origin, name, [held, deferral](std::optional<bool> allowed) {
    held->put_State(allowed.value_or(false) ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);
    deferral->Complete();
  });
}

}  // namespace howl
