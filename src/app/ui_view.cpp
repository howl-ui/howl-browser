#include "app/ui_view.h"

#include <shlwapi.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>

#include "app/resources.h"

namespace howl {

// ".invalid" can never resolve, so if interception ever failed nothing would leave the machine.
static const char kOrigin[] = "https://howl.invalid/";

KeyPress ReadKey(ICoreWebView2AcceleratorKeyPressedEventArgs* args, bool* down) {
  COREWEBVIEW2_KEY_EVENT_KIND kind{};
  UINT key = 0;
  COREWEBVIEW2_PHYSICAL_KEY_STATUS status{};
  args->get_KeyEventKind(&kind);
  args->get_VirtualKey(&key);
  args->get_PhysicalKeyStatus(&status);
  *down = kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN || kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN;
  auto held = [](int vk) { return GetKeyState(vk) < 0; };
  return {key, held(VK_CONTROL), held(VK_SHIFT), held(VK_MENU), status.WasKeyDown != 0};
}

UiView::UiView(HWND window, const char* document, COREWEBVIEW2_COLOR background, Events events)
    : window_(window), document_(document), background_(background), events_(std::move(events)) {}

void UiView::Create(ICoreWebView2Environment10* env) {
  env_ = env;
  ready_ = false;
  // A private profile of its own: the UI shares no storage with pages and writes nothing.
  ComPtr<ICoreWebView2ControllerOptions> options;
  env->CreateCoreWebView2ControllerOptions(&options);
  options->put_ProfileName(L"ui");
  options->put_IsInPrivateModeEnabled(TRUE);
  if (auto o3 = As<ICoreWebView2ControllerOptions3>(options)) o3->put_DefaultBackgroundColor(background_);
  std::weak_ptr<UiView> weak = weak_from_this();
  env->CreateCoreWebView2CompositionControllerWithOptions(
      window_, options.Get(),
      Callback<ICoreWebView2CreateCoreWebView2CompositionControllerCompletedHandler>(
          [weak](HRESULT hr, ICoreWebView2CompositionController* created) -> HRESULT {
            auto self = weak.lock();
            if (!self || !self->env_ || FAILED(hr)) {
              if (FAILED(hr)) Log("UI view failed: " + std::to_string(hr));
              if (auto c = As<ICoreWebView2Controller>(created)) c->Close();
              return S_OK;
            }
            self->composition_ = created;
            self->controller_ = As<ICoreWebView2Controller>(created);
            self->composition_->put_RootVisualTarget(self->visual_.Get());
            self->device_->Commit();
            self->Attach();
            return S_OK;
          })
          .Get());
}

void UiView::Close() {
  if (controller_) controller_->Close();
  controller_ = nullptr;
  composition_ = nullptr;
  web_ = nullptr;
  env_ = nullptr;
  ready_ = false;
  queue_.clear();
}

void UiView::Attach() {
  controller_->get_CoreWebView2(&web_);
  if (auto c2 = As<ICoreWebView2Controller2>(controller_)) c2->put_DefaultBackgroundColor(background_);
  if (auto c4 = As<ICoreWebView2Controller4>(controller_)) c4->put_AllowExternalDrop(FALSE);
  controller_->put_Bounds({0, 0, size_.cx, size_.cy});

  ComPtr<ICoreWebView2Settings> settings;
  web_->get_Settings(&settings);
  settings->put_AreHostObjectsAllowed(FALSE);
  settings->put_AreDefaultContextMenusEnabled(FALSE);
  settings->put_IsStatusBarEnabled(FALSE);
  settings->put_IsZoomControlEnabled(FALSE);
#ifdef NDEBUG
  settings->put_AreDevToolsEnabled(FALSE);
#endif
  if (auto s3 = As<ICoreWebView2Settings3>(settings)) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
  if (auto s4 = As<ICoreWebView2Settings4>(settings)) {
    s4->put_IsGeneralAutofillEnabled(FALSE);
    s4->put_IsPasswordAutosaveEnabled(FALSE);
  }
  if (auto s5 = As<ICoreWebView2Settings5>(settings)) s5->put_IsPinchZoomEnabled(FALSE);
  if (auto s6 = As<ICoreWebView2Settings6>(settings)) s6->put_IsSwipeNavigationEnabled(FALSE);
  if (auto s8 = As<ICoreWebView2Settings8>(settings)) s8->put_IsReputationCheckingRequired(FALSE);
  if (auto w13 = As<ICoreWebView2_13>(web_)) {
    ComPtr<ICoreWebView2Profile> profile;
    if (SUCCEEDED(w13->get_Profile(&profile))) profile->put_PreferredColorScheme(COREWEBVIEW2_PREFERRED_COLOR_SCHEME_DARK);
  }

  std::weak_ptr<UiView> weak = weak_from_this();
  EventRegistrationToken token;

  web_->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
  web_->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                                     [weak](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) {
                                       if (auto self = weak.lock()) self->ServeFile(args);
                                       return S_OK;
                                     })
                                     .Get(),
                                 &token);

  web_->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                                   [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) {
                                     if (!GetText(args, &ICoreWebView2NavigationStartingEventArgs::get_Uri).starts_with(kOrigin))
                                       args->put_Cancel(TRUE);
                                     return S_OK;
                                   })
                                   .Get(),
                               &token);
  web_->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                   [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) {
                                     args->put_Handled(TRUE);
                                     return S_OK;
                                   })
                                   .Get(),
                               &token);

  web_->add_WebMessageReceived(
      Callback<ICoreWebView2WebMessageReceivedEventHandler>(
          [weak](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) {
            auto self = weak.lock();
            if (!self || !GetText(args, &ICoreWebView2WebMessageReceivedEventArgs::get_Source).starts_with(kOrigin))
              return S_OK;
            LPWSTR raw = nullptr;
            if (FAILED(args->get_WebMessageAsJson(&raw)) || !raw) return S_OK;
            Guard([&] {
              self->password_ = CutSecret(raw, L"\"passwordHex\":\"");
              self->notes_ = CutSecret(raw, L"\"notesHex\":\"");
            });
            json message = json::parse(Narrow(raw), nullptr, false);
            CoTaskMemFree(raw);
            if (!message.is_object() || !message.contains("type") || !message["type"].is_string()) return S_OK;
            Guard([&] {
              if (message["type"] == "ready") {
                self->ready_ = true;
                self->events_.ready();
                for (auto& m : self->queue_) self->web_->PostWebMessageAsJson(m.c_str());
                self->queue_.clear();
              } else {
                self->events_.message(message);
              }
            });
            self->password_ = {};
            self->notes_ = {};
            return S_OK;
          })
          .Get(),
      &token);

  web_->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
                              [weak](ICoreWebView2* sender, ICoreWebView2ProcessFailedEventArgs* args) {
                                COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                                args->get_ProcessFailedKind(&kind);
                                if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
                                  if (auto self = weak.lock()) self->ready_ = false;
                                  sender->Reload();
                                }
                                return S_OK;
                              })
                              .Get(),
                          &token);

  controller_->add_AcceleratorKeyPressed(
      Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
          [weak](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) {
            bool down = false;
            KeyPress key = ReadKey(args, &down);
            auto self = weak.lock();
            if (self && down && self->events_.key(key)) args->put_Handled(TRUE);
            return S_OK;
          })
          .Get(),
      &token);
  controller_->add_MoveFocusRequested(Callback<ICoreWebView2MoveFocusRequestedEventHandler>(
                                          [weak](ICoreWebView2Controller*, ICoreWebView2MoveFocusRequestedEventArgs* args) {
                                            COREWEBVIEW2_MOVE_FOCUS_REASON reason{};
                                            args->get_Reason(&reason);
                                            args->put_Handled(TRUE);
                                            if (auto self = weak.lock()) self->events_.tab_out(reason);
                                            return S_OK;
                                          })
                                          .Get(),
                                      &token);
  for (bool gained : {true, false}) {
    auto handler = Callback<ICoreWebView2FocusChangedEventHandler>([weak, gained](ICoreWebView2Controller*, IUnknown*) {
      if (auto self = weak.lock()) self->events_.focus(gained);
      return S_OK;
    });
    if (gained) controller_->add_GotFocus(handler.Get(), &token);
    else controller_->add_LostFocus(handler.Get(), &token);
  }
  composition_->add_CursorChanged(Callback<ICoreWebView2CursorChangedEventHandler>(
                                      [weak](ICoreWebView2CompositionController*, IUnknown*) {
                                        if (auto self = weak.lock(); self && self->tracking_) self->HandleSetCursor();
                                        return S_OK;
                                      })
                                      .Get(),
                                  &token);

  web_->Navigate(Widen(kOrigin + document_).c_str());
  if (want_focus_) Focus();
}

void UiView::ServeFile(ICoreWebView2WebResourceRequestedEventArgs* args) {
  ComPtr<ICoreWebView2WebResourceRequest> request;
  args->get_Request(&request);
  std::string uri = GetText(request.Get(), &ICoreWebView2WebResourceRequest::get_Uri);
  std::string name = uri.starts_with(kOrigin) ? uri.substr(sizeof kOrigin - 1) : std::string();
  // Lists are embedded too, but they are not part of the UI.
  std::string_view body = name.ends_with(".html") || name.ends_with(".js") || name.ends_with(".css") || name.ends_with(".png")
                              ? EmbeddedFile(name)
                              : std::string_view();
  const wchar_t* type = name.ends_with(".html")   ? L"text/html"
                        : name.ends_with(".js")   ? L"text/javascript"
                        : name.ends_with(".png")  ? L"image/png"
                                                  : L"text/css";
  std::wstring headers =
      std::wstring(L"Content-Type: ") + type +
      L"; charset=utf-8\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
      L"Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
      L"base-uri 'none'; form-action 'none'; frame-ancestors 'none'; require-trusted-types-for 'script'; "
      L"trusted-types 'none'";
  ComPtr<IStream> stream;
  if (!body.empty()) stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(body.data()), (UINT)body.size()));
  ComPtr<ICoreWebView2WebResourceResponse> response;
  env_->CreateWebResourceResponse(stream.Get(), body.empty() ? 404 : 200, body.empty() ? L"Not Found" : L"OK",
                                  headers.c_str(), &response);
  args->put_Response(response.Get());
}

void UiView::Post(const json& message) {
  // Titles and filenames come from the web and may hold broken UTF-8.
  std::wstring text = Widen(message.dump(-1, ' ', false, json::error_handler_t::replace));
  if (ready_) web_->PostWebMessageAsJson(text.c_str());
  else queue_.push_back(std::move(text));
}

void UiView::PostSecret(const json& message, const SecureBytes& secret) {
  if (!ready_) return;
  std::wstring text = Widen(message.dump(-1, ' ', false, json::error_handler_t::replace));
  size_t at = text.find(L"\"secretHex\":\"\"");
  if (at == text.npos) return;
  SecureBytes full = SpliceHex(text, at + 13, secret);
  web_->PostWebMessageAsJson(reinterpret_cast<const wchar_t*>(full.data()));
}

void UiView::SetSize(SIZE size) {
  size_ = size;
  if (controller_) controller_->put_Bounds({0, 0, size.cx, size.cy});
}

void UiView::Focus(COREWEBVIEW2_MOVE_FOCUS_REASON reason) {
  want_focus_ = !controller_;
  if (controller_) controller_->MoveFocus(reason);
}

bool UiView::HandleMouse(UINT message, WPARAM wparam, LPARAM lparam) {
  if (!composition_) return false;
  POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
  DWORD data = 0;
  switch (message) {
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
      ScreenToClient(window_, &point);
      data = (DWORD)(int)GET_WHEEL_DELTA_WPARAM(wparam);
      break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
      data = GET_XBUTTON_WPARAM(wparam);
      break;
    case WM_MOUSEMOVE:
      if (!tracking_) {
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, window_, 0};
        TrackMouseEvent(&track);
        tracking_ = true;
      }
      break;
    case WM_MOUSELEAVE:
      tracking_ = false;
      point = {};
      break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
      SetCapture(window_);
      break;
    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
    case WM_RBUTTONUP:
      if (!(wparam & (MK_LBUTTON | MK_MBUTTON | MK_RBUTTON))) ReleaseCapture();
      break;
    default:
      return false;
  }
  if (message != WM_MOUSELEAVE) {
    point.x += offset_.x;
    point.y += offset_.y;
  }
  composition_->SendMouseInput(static_cast<COREWEBVIEW2_MOUSE_EVENT_KIND>(message),
                               static_cast<COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS>(GET_KEYSTATE_WPARAM(wparam)), data,
                               point);
  return true;
}

void UiView::HoverAt(POINT client) {
  if (composition_)
    composition_->SendMouseInput(COREWEBVIEW2_MOUSE_EVENT_KIND_MOVE, COREWEBVIEW2_MOUSE_EVENT_VIRTUAL_KEYS_NONE, 0,
                                 {client.x + offset_.x, client.y + offset_.y});
}

bool UiView::HandleSetCursor() {
  HCURSOR cursor = nullptr;
  if (!composition_ || FAILED(composition_->get_Cursor(&cursor)) || !cursor) return false;
  SetCursor(cursor);
  return true;
}

bool UiView::HandleGetObject(WPARAM wparam, LPARAM lparam, LRESULT* result) {
  if ((LONG)lparam != UiaRootObjectId) return false;
  auto c2 = As<ICoreWebView2CompositionController2>(composition_);
  ComPtr<IUnknown> unknown;
  if (!c2 || FAILED(c2->get_AutomationProvider(&unknown)) || !unknown) return false;
  auto provider = As<IRawElementProviderSimple>(unknown);
  if (!provider) return false;
  *result = UiaReturnRawElementProvider(window_, wparam, lparam, provider.Get());
  return true;
}

void UiView::ParentMoved() {
  if (controller_) controller_->NotifyParentWindowPositionChanged();
}

}  // namespace howl
