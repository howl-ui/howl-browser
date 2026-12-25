#include "app/window.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>

#include "app/app.h"
#include "app/resources.h"
#include "setup/install.h"

namespace howl {

static App& app() { return App::Get(); }

static constexpr wchar_t kWindowClass[] = L"HowlBrowserWindow";
static constexpr wchar_t kOverlayClass[] = L"HowlBrowserOverlay";
static constexpr UINT kSendState = WM_APP + 1;
static constexpr UINT_PTR kStateTimer = 1;
static constexpr int kFrameMs = 16;
// The overlay window is parked out of sight rather than hidden: the engine stops drawing a view
// whose window is hidden, and the next panel would then appear late or with old contents.
static constexpr int kParked = -100;
static constexpr int kMinWidth = 500, kMinHeight = 320;

// For callbacks that may arrive after the window object is gone.
static bool Alive(HWND hwnd, BrowserWindow* window) {
  return IsWindow(hwnd) && GetWindowLongPtrW(hwnd, GWLP_USERDATA) == (LONG_PTR)window;
}

void BrowserWindow::RegisterClasses() {
  WNDCLASSEXW wc{sizeof wc};
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.style = CS_DBLCLKS;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(IDI_APP));
  wc.hbrBackground = CreateSolidBrush(kBackgroundRef);  // what shows before anything else has painted
  wc.lpfnWndProc = WindowProc;
  wc.lpszClassName = kWindowClass;
  RegisterClassExW(&wc);
  wc.lpfnWndProc = OverlayProc;
  wc.lpszClassName = kOverlayClass;
  wc.hbrBackground = nullptr;
  RegisterClassExW(&wc);
}

BrowserWindow::BrowserWindow(bool is_private, const SessionWindow* saved) : private_(is_private) {
  UINT dpi = GetDpiForSystem();
  CreateWindowExW(0, kWindowClass, L"Howl", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                  MulDiv(1280, dpi, 96), MulDiv(820, dpi, 96), nullptr, nullptr, GetModuleHandleW(nullptr), this);
  BOOL dark = TRUE;
  COLORREF border = RGB(0x38, 0x3B, 0x42);
  DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
  DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &border, sizeof border);
  DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR, &kBackgroundRef, sizeof kBackgroundRef);

  ui_ = std::make_shared<UiView>(
      hwnd_, "index.html", kBackground,
      UiView::Events{[this](const json& m) { OnUiMessage(m); }, [this] { UiReady(); },
                     [this](const KeyPress& k) { return OnKey(k, false); },
                     [this](COREWEBVIEW2_MOVE_FOCUS_REASON reason) {
                       Tab* tab = active();
                       if (tab && tab->controller() && tab->page() == Page::Web) tab->controller()->MoveFocus(reason);
                       else ui_->Focus(reason);
                     },
                     [this](bool gained) {
                       if (gained) focus_ = FocusTarget::Ui;
                     }});
  if (app().env()) ui_->Create(app().env());

  // Pages are child windows. The UI visual sits behind them, and the overlay is a child window
  // of its own that is raised above them while it has something to show.
  DCompositionCreateDevice2(nullptr, IID_PPV_ARGS(&device_));
  device_->CreateTargetForHwnd(hwnd_, FALSE, &ui_target_);
  device_->CreateVisual(&ui_visual_);
  ui_target_->SetRoot(ui_visual_.Get());
  overlay_hwnd_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, kOverlayClass, L"", WS_CHILD | WS_CLIPSIBLINGS | WS_VISIBLE, kParked, kParked, 1, 1,
                                  hwnd_, nullptr, GetModuleHandleW(nullptr), this);
  device_->CreateTargetForHwnd(overlay_hwnd_, TRUE, &overlay_target_);
  device_->CreateVisual(&overlay_visual_);
  overlay_target_->SetRoot(overlay_visual_.Get());
  device_->Commit();

  overlay_ = std::make_shared<UiView>(
      overlay_hwnd_, "overlay.html", kTransparent,
      UiView::Events{[this](const json& m) { OnOverlayMessage(m); }, [this] {
                       SendEverything(*overlay_);
                       app().PanelsReady();
                     },
                     [this](const KeyPress& k) { return OnKey(k, false); },
                     [this](COREWEBVIEW2_MOVE_FOCUS_REASON reason) { overlay_->Focus(reason); },
                     [this](bool gained) {
                       overlay_focused_ = gained;
                       if (!gained && overlay_open_ && overlay_takes_focus_) CloseOverlay();
                     }});

  ui_->SetTarget(device_.Get(), ui_visual_.Get());
  overlay_->SetTarget(device_.Get(), overlay_visual_.Get());

  if (saved) {
    for (auto& s : saved->tabs) {
      auto tab = std::make_shared<Tab>(this, next_tab_id_++);
      tabs_.push_back(tab);
      tab->RestoreAsleep(s);
    }
    active_ = tabs_[saved->active]->id();
  } else {
    tabs_.push_back(std::make_shared<Tab>(this, next_tab_id_++));
    active_ = tabs_.front()->id();
  }

  WINDOWPLACEMENT placement{sizeof placement};
  GetWindowPlacement(hwnd_, &placement);
  placement.showCmd = SW_SHOWNORMAL;
  if (saved && saved->width >= 200 && saved->height >= 150) {
    placement.rcNormalPosition = {saved->x, saved->y, saved->x + saved->width, saved->y + saved->height};
    if (saved->maximized) placement.showCmd = SW_SHOWMAXIMIZED;
  }
  // The frame was first measured before this object could answer WM_NCCALCSIZE for it.
  SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPlacement(hwnd_, &placement);
  UpdateTitle();
}

BrowserWindow::~BrowserWindow() = default;

void BrowserWindow::StartViews() {
  if (!ui_->created()) ui_->Create(app().env());
  if (Tab* tab = active()) {
    tab->Wake();
    if (tab->page() == Page::NewTab) FocusStartPage();
    else focus_ = FocusTarget::Page;
  }
  Layout();
}

void BrowserWindow::UiReady() {
  SendEverything(*ui_);
  // The first page comes before a panel that nobody has opened yet. Whatever is sent to it waits.
  if (!overlay_->created()) overlay_->Create(app().env());
}

void BrowserWindow::EngineLost() {
  CloseOverlay();
  prompts_.clear();
  shown_prompt_ = 0;
  HideOverlay();
  ui_->Close();
  overlay_->Close();
  sent_icons_.clear();
  find_ = nullptr;
  for (auto& tab : tabs_) tab->Sleep();
}

// ---- Window procedure

LRESULT CALLBACK BrowserWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    auto* self = static_cast<BrowserWindow*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
  }
  auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
  LRESULT result = 0;
  Guard([&] { result = self->Handle(message, wparam, lparam); });
  return result;
}

LRESULT CALLBACK BrowserWindow::OverlayProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE)
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
  auto* self = reinterpret_cast<BrowserWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!self || !self->overlay_) return DefWindowProcW(hwnd, message, wparam, lparam);
  LRESULT result = 0;
  switch (message) {
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;  // focus moves only when the panel asks for it
    case WM_SETCURSOR:
      if (self->overlay_->HandleSetCursor()) return TRUE;
      break;
    case WM_GETOBJECT:
      if (self->overlay_->HandleGetObject(wparam, lparam, &result)) return result;
      break;
    case WM_ERASEBKGND:
      return TRUE;
  }
  if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || message == WM_MOUSELEAVE)
    if (self->overlay_->HandleMouse(message, wparam, lparam)) return 0;
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT BrowserWindow::Handle(UINT message, WPARAM wparam, LPARAM lparam) {
  LRESULT result = 0;
  switch (message) {
    case WM_NCCALCSIZE:
      return CalcSize(wparam, lparam);
    case WM_NCHITTEST:
      return HitTest(lparam);
    case WM_NCMOUSEMOVE: {
      if (!ui_) break;
      if (wparam == HTMAXBUTTON) {
        // Windows shows the snap flyout for this area, so the hover state is passed on by hand.
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(hwnd_, &point);
        ui_->HoverAt(point);
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE | TME_NONCLIENT, hwnd_, 0};
        TrackMouseEvent(&track);
        maximize_hover_ = true;
        return 0;
      }
      if (maximize_hover_) ui_->HandleMouse(WM_MOUSELEAVE, 0, 0);
      maximize_hover_ = false;
      break;
    }
    case WM_NCMOUSELEAVE:
      if (maximize_hover_ && ui_) ui_->HandleMouse(WM_MOUSELEAVE, 0, 0);
      maximize_hover_ = maximize_pressed_ = false;
      break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
      CloseOverlay();
      if (wparam == HTMAXBUTTON) {
        maximize_pressed_ = true;
        return 0;
      }
      break;
    case WM_NCLBUTTONUP:
      if (wparam == HTMAXBUTTON) {
        if (maximize_pressed_) ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
        maximize_pressed_ = false;
        return 0;
      }
      break;
    case WM_SETCURSOR:
      if ((HWND)wparam == hwnd_ && LOWORD(lparam) == HTCLIENT && ui_ && ui_->HandleSetCursor()) return TRUE;
      break;
    case WM_XBUTTONUP:
      Command(GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? "back" : "forward");
      return TRUE;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
      if (ui_) ui_->Focus();
      [[fallthrough]];
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
    case WM_RBUTTONUP:
      if (ui_ && ui_->HandleMouse(message, wparam, lparam)) return 0;
      break;
    case WM_GETOBJECT:
      if (ui_ && ui_->HandleGetObject(wparam, lparam, &result)) return result;
      break;
    case WM_ACTIVATE:
      if (LOWORD(wparam) != WA_INACTIVE) app().WindowActivated(this);
      else if (ui_) CloseOverlay();
      if (ui_ && ui_->ready()) ui_->Post({{"type", "inUse"}, {"on", LOWORD(wparam) != WA_INACTIVE && !HIWORD(wparam)}});
      break;
    case WM_SETFOCUS:
      RestoreFocus();
      return 0;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      UINT dpi = GetDpiForWindow(hwnd_);
      info->ptMinTrackSize = {MulDiv(kMinWidth, dpi, 96), MulDiv(kMinHeight, dpi, 96)};
      return 0;
    }
    case WM_DPICHANGED: {
      auto* r = reinterpret_cast<RECT*>(lparam);
      SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case WM_ENTERSIZEMOVE:
      CloseOverlay();
      break;
    case WM_MOVE:
      if (ui_) ui_->ParentMoved();
      if (Tab* tab = active(); tab && tab->controller()) tab->controller()->NotifyParentWindowPositionChanged();
      app().SessionChanged();
      break;
    case WM_SIZE:
      if (overlay_ && wparam != SIZE_MINIMIZED) {
        SIZE size{LOWORD(lparam), HIWORD(lparam)};
        ui_->SetSize(size);
        overlay_->SetSize(size);
      }
      Layout();
      Invalidate();
      app().SessionChanged();
      return 0;
    case WM_TIMER:
      if (wparam != kStateTimer) break;
      KillTimer(hwnd_, kStateTimer);
      [[fallthrough]];
    case kSendState:
      state_pending_ = false;
      SendState();
      return 0;
    case WM_CLOSE:
      Close(false);
      return 0;
    case WM_DESTROY:
      TearDown();
      return 0;
  }
  return DefWindowProcW(hwnd_, message, wparam, lparam);
}

void BrowserWindow::TearDown() {
  if (closing_) return;
  closing_ = true;
  CloseOverlay();
  auto prompts = std::move(prompts_);
  prompts_.clear();
  for (auto& p : prompts)
    if (p.done) p.done(nullptr);
  app().WindowClosed(this);  // deletes this object, but not before the current message is done
  for (auto& tab : tabs_) tab->Close();
  ui_->Close();
  overlay_->Close();
  SetWindowLongPtrW(overlay_hwnd_, GWLP_USERDATA, 0);
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
}

LRESULT BrowserWindow::CalcSize(WPARAM wparam, LPARAM lparam) {
  if (!wparam) return DefWindowProcW(hwnd_, WM_NCCALCSIZE, wparam, lparam);
  if (fullscreen_) return 0;
  // Keep the standard side and bottom frames (they hold the resize borders) and drop the caption.
  auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);
  LONG top = params->rgrc[0].top;
  LRESULT result = DefWindowProcW(hwnd_, WM_NCCALCSIZE, wparam, lparam);
  if (result) return result;
  params->rgrc[0].top = top;
  if (IsZoomed(hwnd_)) {
    UINT dpi = GetDpiForWindow(hwnd_);
    params->rgrc[0].top += GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    // Leave a sliver for an auto-hidden taskbar, or it could never be summoned.
    MONITORINFO monitor{sizeof monitor};
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor);
    for (UINT edge : {ABE_BOTTOM, ABE_TOP, ABE_LEFT, ABE_RIGHT}) {
      APPBARDATA bar{sizeof bar};
      bar.uEdge = edge;
      bar.rc = monitor.rcMonitor;
      if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar)) continue;
      if (edge == ABE_BOTTOM) params->rgrc[0].bottom -= 2;
      if (edge == ABE_TOP) params->rgrc[0].top += 2;
      if (edge == ABE_LEFT) params->rgrc[0].left += 2;
      if (edge == ABE_RIGHT) params->rgrc[0].right -= 2;
    }
  }
  return 0;
}

LRESULT BrowserWindow::HitTest(LPARAM lparam) {
  LRESULT hit = DefWindowProcW(hwnd_, WM_NCHITTEST, 0, lparam);
  if (hit != HTCLIENT) return hit;
  POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
  ScreenToClient(hwnd_, &point);
  if (fullscreen_) return HTCLIENT;
  if (!IsZoomed(hwnd_)) {
    UINT dpi = GetDpiForWindow(hwnd_);
    int edge = GetSystemMetricsForDpi(SM_CYFRAME, dpi);
    RECT client;
    GetClientRect(hwnd_, &client);
    if (point.y < edge) return point.x < edge * 3 ? HTTOPLEFT : point.x >= client.right - edge * 3 ? HTTOPRIGHT : HTTOP;
  }
  if (PtInRect(&maximize_button_, point)) return HTMAXBUTTON;
  if (point.y < caption_height_ &&
      std::none_of(interactive_.begin(), interactive_.end(), [&](const RECT& r) { return PtInRect(&r, point); }))
    return HTCAPTION;
  return HTCLIENT;
}

// ---- Layout, focus, fullscreen

RECT BrowserWindow::ContentRect() const {
  RECT r;
  GetClientRect(hwnd_, &r);
  if (!fullscreen_) r.top = (std::min)((LONG)content_top_, r.bottom);
  return r;
}

void BrowserWindow::Layout() {
  if (closing_ || !ui_) return;
  RECT bounds = ContentRect();
  bool shown = !IsIconic(hwnd_) && content_top_ > 0;  // the UI reports its height once it is up
  // The new page is shown before the old one goes, so nothing flashes in between.
  if (Tab* tab = active()) tab->Layout(bounds, shown);
  for (auto& tab : tabs_)
    if (tab->id() != active_) tab->Layout(bounds, false);
}

void BrowserWindow::RestoreFocus() {
  if (closing_) return;
  Tab* tab = active();
  if (focus_ == FocusTarget::Page && tab && tab->controller() && tab->page() == Page::Web)
    tab->controller()->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
  else if (ui_)
    ui_->Focus();
}

void BrowserWindow::FocusStartPage() {
  focus_ = FocusTarget::Ui;
  ui_->Focus();
  ui_->Post({{"type", "command"}, {"name", "focus-start"}, {"tab", active_}});
}

void BrowserWindow::PageFocused() {
  focus_ = FocusTarget::Page;
  ui_->Post({{"type", "pageFocused"}});
}

void BrowserWindow::PageTabbedOut(COREWEBVIEW2_MOVE_FOCUS_REASON reason) {
  if (!fullscreen_) ui_->Focus(reason);
}

void BrowserWindow::SetContentFullscreen(bool on) {
  if (content_fullscreen_ == on) return;
  content_fullscreen_ = on;
  ApplyFullscreen();
}
void BrowserWindow::SetWindowFullscreen(bool on) {
  window_fullscreen_ = on;
  ApplyFullscreen();
}

void BrowserWindow::ApplyFullscreen() {
  bool on = window_fullscreen_ || content_fullscreen_;
  if (on == fullscreen_) return;
  CloseOverlay();
  LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
  if (on) {
    GetWindowPlacement(hwnd_, &before_fullscreen_);
    MONITORINFO monitor{sizeof monitor};
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor);
    fullscreen_ = true;
    SetWindowLongPtrW(hwnd_, GWL_STYLE, style & ~(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZE));
    const RECT& r = monitor.rcMonitor;
    SetWindowPos(hwnd_, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    Toast(content_fullscreen_ ? "Press Esc to exit full screen" : "Press F11 to exit full screen");
  } else {
    fullscreen_ = false;
    SetWindowLongPtrW(hwnd_, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
    SetWindowPlacement(hwnd_, &before_fullscreen_);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
  }
  Layout();
  Invalidate();
}

void BrowserWindow::UpdateTitle() {
  Tab* tab = active();
  std::string title = (tab ? tab->title() : "") + (private_ ? " - Howl (Private)" : " - Howl");
  if (title == window_title_) return;
  window_title_ = title;
  SetWindowTextW(hwnd_, Widen(title).c_str());
}

// ---- Tabs

Tab* BrowserWindow::Find(int id) const {
  int i = IndexOf(id);
  return i < 0 ? nullptr : tabs_[i].get();
}
int BrowserWindow::IndexOf(int id) const {
  for (size_t i = 0; i < tabs_.size(); i++)
    if (tabs_[i]->id() == id) return (int)i;
  return -1;
}
int BrowserWindow::PinnedCount() const {
  return (int)std::count_if(tabs_.begin(), tabs_.end(), [](auto& t) { return t->pinned; });
}

Tab* BrowserWindow::AddTab(int index, bool activate, int opener) {
  auto tab = std::make_shared<Tab>(this, next_tab_id_++);
  tab->opener = opener;
  tab->last_active = NowMs();
  if (index < 0) {
    index = (int)tabs_.size();
    if (int from = IndexOf(opener); opener && from >= 0) {
      index = from + 1;  // next to its opener, after its earlier siblings
      while (index < (int)tabs_.size() && tabs_[index]->opener == opener) index++;
    }
  }
  index = std::clamp(index, PinnedCount(), (int)tabs_.size());
  tabs_.insert(tabs_.begin() + index, tab);
  if (activate) Activate(tab->id());
  Invalidate();
  app().SessionChanged();
  return tab.get();
}

Tab* BrowserWindow::OpenUrl(const std::string& url, bool activate, int opener) {
  for (Page page : {Page::NewTab, Page::Settings, Page::History, Page::Bookmarks, Page::Passwords}) {
    if (!url.starts_with(std::string("howl://") + PageName(page))) continue;
    if (page == Page::NewTab) return AddTab(-1, activate, opener);
    OpenInternal(page);
    return active();
  }
  Tab* tab = AddTab(-1, false, opener);
  tab->transient = opener != 0;
  tab->Navigate(url);
  if (activate) {
    focus_ = FocusTarget::Page;
    Activate(tab->id());
  }
  return tab;
}

void BrowserWindow::OpenInternal(Page page) {
  for (auto& tab : tabs_)
    if (tab->page() == page) return Activate(tab->id());
  Tab* tab = active();
  if (!tab || tab->page() != Page::NewTab || tab->has_view()) tab = AddTab(-1, false, active_);
  tab->ShowInternal(page);
  focus_ = FocusTarget::Ui;
  Activate(tab->id());
  ui_->Focus();
}

void BrowserWindow::OpenPopup(Tab* from, ICoreWebView2NewWindowRequestedEventArgs* args, bool background) {
  ComPtr<ICoreWebView2Deferral> deferral;
  args->GetDeferral(&deferral);
  Tab* tab = AddTab(-1, false, from->id());
  tab->AdoptPopup(args, deferral.Get());
  if (!background) {
    focus_ = FocusTarget::Page;
    Activate(tab->id());
  }
}

void BrowserWindow::Activate(int id) {
  Tab* tab = Find(id);
  if (!tab || closing_) return;
  if (id != active_) {
    CloseOverlay();
    StopFind();
    if (Tab* old = active()) old->last_active = NowMs();
    SetContentFullscreen(false);
  }
  active_ = id;
  tab->Wake();
  Layout();
  if (tab->page() == Page::NewTab && !tab->has_view()) {
    FocusStartPage();
  } else if (tab->page() == Page::Web) {
    focus_ = FocusTarget::Page;
    if (GetActiveWindow() == hwnd_) RestoreFocus();
  }
  RefreshPrompt();
  UpdateTitle();
  Invalidate();
  app().SessionChanged();
}

void BrowserWindow::CloseTab(int id, bool remember) {
  int index = IndexOf(id);
  if (index < 0 || closing_) return;
  if (tabs_.size() == 1) return Close(false);
  std::shared_ptr<Tab> tab = tabs_[index];
  if (remember && tab->page() != Page::NewTab) {
    auto& closed = private_ ? closed_ : app().closed_tabs;
    closed.push_back({{index, tab->ToSession()}});
    if (closed.size() > 50) closed.erase(closed.begin());
  }
  DropPrompts(id, true);
  if (id == active_) {
    // Prefer a sibling opened from the same page, then the opener, then the right neighbour.
    int next = index + 1 < (int)tabs_.size() ? index + 1 : index - 1;
    if (tab->opener && IndexOf(tab->opener) >= 0 && tabs_[next]->opener != tab->opener) next = IndexOf(tab->opener);
    Activate(tabs_[next]->id());
  }
  std::erase(tabs_, tab);
  tab->Close();
  Invalidate();
  app().SessionChanged();
}

void BrowserWindow::UserCloseTab(int id) {
  Tab* tab = Find(id);
  if (!tab) return;
  tab->AskUnsaved([this, id, hwnd = hwnd_](bool unsaved) {
    if (!Alive(hwnd, this)) return;
    if (!unsaved) return CloseTab(id);
    if (std::any_of(prompts_.begin(), prompts_.end(), [&](Prompt& p) { return p.tab == id && p.kind == "confirm"; })) return;
    Activate(id);
    AddPrompt(id, "confirm",
              {{"title", "Close this page?"},
               {"text", "Changes you made may not be saved."},
               {"accept", "Close page"},
               {"cancel", "Stay"}},
              [this, id](const json& value) {
                if (value == true) CloseTab(id);
              });
  });
}

void BrowserWindow::ReopenClosed() {
  auto& closed = private_ ? closed_ : app().closed_tabs;
  if (closed.empty()) return;
  auto group = std::move(closed.back());
  closed.pop_back();
  Tab* last = nullptr;
  for (auto& [index, saved] : group) {
    last = AddTab(group.size() == 1 ? index : -1, false);
    last->RestoreAsleep(saved);
    if (saved.pinned) {
      last->pinned = false;
      SetPinned(last->id(), true);
    }
  }
  Activate(last->id());
}

void BrowserWindow::MoveTab(int id, int index) {
  int from = IndexOf(id);
  if (from < 0) return;
  auto tab = tabs_[from];
  index = ClampTabIndex(index, tab->pinned, PinnedCount(), (int)tabs_.size());
  tabs_.erase(tabs_.begin() + from);
  tabs_.insert(tabs_.begin() + index, tab);
  Invalidate();
  app().SessionChanged();
}

void BrowserWindow::SetPinned(int id, bool pinned) {
  int from = IndexOf(id);
  if (from < 0 || tabs_[from]->pinned == pinned) return;
  auto tab = tabs_[from];
  tabs_.erase(tabs_.begin() + from);
  tab->pinned = pinned;
  tabs_.insert(tabs_.begin() + (int)std::count_if(tabs_.begin(), tabs_.end(), [](auto& t) { return t->pinned; }), tab);
  Invalidate();
  app().SessionChanged();
}

void BrowserWindow::Duplicate(int id) {
  int index = IndexOf(id);
  if (index < 0) return;
  SessionTab copy = tabs_[index]->ToSession();
  copy.pinned = false;
  Tab* tab = AddTab(index + 1, false);
  tab->RestoreAsleep(copy);
  Activate(tab->id());
}

void BrowserWindow::TabChanged(Tab* tab) {
  if (closing_) return;
  if (tab->id() == active_) UpdateTitle();
  Invalidate();
  app().SessionChanged();
}

void BrowserWindow::TabPageChanged(Tab* tab) {
  if (closing_) return;
  bool is_active = tab->id() == active_;
  if (is_active) {
    Layout();
    bool page = tab->page() == Page::Web && tab->has_view();
    // Focus follows the page in and out, unless the user is already typing somewhere else.
    if (page && focus_ == FocusTarget::Page && GetActiveWindow() == hwnd_ && !overlay_focused_) RestoreFocus();
    if (!page && tab->page() != Page::NewTab && focus_ == FocusTarget::Page && GetActiveWindow() == hwnd_) ui_->Focus();
  }
  TabChanged(tab);
}

SessionWindow BrowserWindow::ToSession() const {
  WINDOWPLACEMENT placement{sizeof placement};
  if (fullscreen_) placement = before_fullscreen_;
  else GetWindowPlacement(hwnd_, &placement);
  const RECT& r = placement.rcNormalPosition;
  bool maximized = placement.showCmd == SW_SHOWMAXIMIZED ||
                   (placement.showCmd == SW_SHOWMINIMIZED && (placement.flags & WPF_RESTORETOMAXIMIZED));
  SessionWindow out{r.left, r.top, r.right - r.left, r.bottom - r.top, maximized, (std::max)(0, IndexOf(active_)), {}};
  for (auto& tab : tabs_) out.tabs.push_back(tab->ToSession());
  return out;
}

void BrowserWindow::Close(bool confirmed) {
  if (closing_) return;
  if (!confirmed) {
    int private_active = private_ ? app().downloads().ActiveCount(true) : 0;
    int active = app().IsLastWindow(this) ? app().downloads().ActiveCount() : private_active;
    if (active > 0) return ConfirmClose(active, false);
  }
  HWND window = hwnd_;
  TearDown();
  if (app().downloads().TakesOver(window)) ShowWindow(window, SW_HIDE);
  else DestroyWindow(window);
}

void BrowserWindow::ConfirmClose(int downloads, bool quit) {
  for (auto& p : prompts_)
    if (p.kind == "confirm") return;
  std::string text = downloads == 1 ? "A download is still running. Closing Howl cancels it."
                                    : std::to_string(downloads) + " downloads are still running. Closing Howl cancels them.";
  AddPrompt(0, "confirm",
            {{"title", "Close and cancel downloads?"}, {"text", text}, {"accept", "Close anyway"}, {"cancel", "Keep open"}},
            [this, quit](const json& value) {
              if (value == true) app().Post([hwnd = hwnd_, quit] {
                  if (quit) return app().Quit(nullptr, true);
                  for (auto& w : app().windows())
                    if (w->hwnd() == hwnd) return w->Close(true);
                });
            });
}

// ---- State

void BrowserWindow::Invalidate() {
  if (state_pending_ || closing_ || !hwnd_) return;
  state_pending_ = true;
  // The first change goes out at once. A page that causes hundreds gets one message per frame.
  auto since = GetTickCount64() - state_sent_;
  if (since >= kFrameMs) PostMessageW(hwnd_, kSendState, 0, 0);
  else SetTimer(hwnd_, kStateTimer, (UINT)(kFrameMs - since), nullptr);
}

void BrowserWindow::SendIcon(const std::string& key) {
  if (key.empty() || !sent_icons_.insert(key).second) return;
  json message = {{"type", "icon"}, {"key", key}, {"url", app().IconUrl(key)}};
  ui_->Post(message);
}

void BrowserWindow::SendState() {
  if (closing_ || !ui_->ready()) return;  // it gets everything once it is up
  state_sent_ = GetTickCount64();
  json tabs = json::array();
  std::unordered_map<int, json> sent;
  for (auto& tab : tabs_) {
    json j = tab->ToJson();
    auto before = sent_tabs_.find(tab->id());
    if (before != sent_tabs_.end() && before->second == j) {
      tabs.push_back(tab->id());  // the UI still has it
    } else {
      SendIcon(j["icon"].get_ref<const std::string&>());
      tabs.push_back(j);
    }
    sent.emplace(tab->id(), std::move(j));
  }
  sent_tabs_ = std::move(sent);
  ui_->Post({{"type", "state"},
             {"tabs", tabs},
             {"active", active_},
             {"private", private_},
             {"maximized", IsZoomed(hwnd_) != 0},
             {"fullscreen", fullscreen_}});
}

void BrowserWindow::SendEverything(UiView& to) {
  to.Post({{"type", "settings"}, {"settings", app().settings().ToJson()}});
  to.Post({{"type", "bookmarks"}, {"items", BookmarkList()}});
  to.Post(app().passwords().State());
  to.Post(app().UpdateInfo());
  to.Post({{"type", "downloads"}, {"items", app().downloads().List(private_)}, {"summary", app().downloads().Summary(private_)}});
  if (&to == ui_.get()) {
    to.Post({{"type", "homePicture"}, {"url", app().HomePicture()}});
    to.Post({{"type", "inUse"}, {"on", GetForegroundWindow() == hwnd_}});
    sent_icons_.clear();
    sent_tabs_.clear();
    SendState();
  } else {
    shown_prompt_ = 0;
    RefreshPrompt();
  }
}

void BrowserWindow::Broadcast(const json& message) {
  if (closing_) return;
  ui_->Post(message);
  overlay_->Post(message);
}

void BrowserWindow::BookmarksChanged() { Broadcast({{"type", "bookmarks"}, {"items", BookmarkList()}}); }

json BrowserWindow::BookmarkList() {
  json out = json::array();
  for (auto& b : app().storage().Bookmarks())
    out.push_back({{"id", b.id}, {"parent", b.parent}, {"folder", b.folder}, {"title", b.title}, {"url", b.url}});
  return out;
}

// ---- Overlay

void BrowserWindow::OpenOverlay(const std::string& kind, const json& data, std::function<void(const json&)> done) {
  CloseOverlay(true);
  overlay_open_ = true;
  overlay_kind_ = kind;
  overlay_done_ = std::move(done);
  overlay_->Post({{"type", "open"}, {"token", ++overlay_token_}, {"kind", kind}, {"data", data}});
}

void BrowserWindow::CloseOverlay(bool replacing) {
  if (!overlay_open_) return;
  overlay_open_ = overlay_takes_focus_ = false;
  if (!replacing) overlay_->Post({{"type", "close"}, {"token", overlay_token_}});
  auto done = std::move(overlay_done_);
  overlay_done_ = nullptr;
  if (done) done(nullptr);
}

void BrowserWindow::ShowOverlayPanel(const json& rect, bool focus) {
  int x = rect.at(0), y = rect.at(1), w = rect.at(2), h = rect.at(3);
  overlay_visual_->SetOffsetX((float)-x);
  overlay_visual_->SetOffsetY((float)-y);
  overlay_->SetOffset({x, y});
  // A child window is not blended with its siblings, so the corners are cut to the panel's shape.
  int corner = MulDiv(20, GetDpiForWindow(hwnd_), 96);
  SetWindowRgn(overlay_hwnd_, CreateRoundRectRgn(0, 0, w + 1, h + 1, corner, corner), FALSE);
  SetWindowPos(overlay_hwnd_, HWND_TOP, x, y, w, h, SWP_NOACTIVATE);
  overlay_shown_ = true;
  device_->Commit();
  if (focus && !overlay_focused_ && GetActiveWindow() == hwnd_) overlay_->Focus();
}

void BrowserWindow::HideOverlay() {
  if (!overlay_shown_) return;
  overlay_shown_ = false;
  if (overlay_focused_) RestoreFocus();
  SetWindowPos(overlay_hwnd_, HWND_BOTTOM, kParked, kParked, 1, 1, SWP_NOACTIVATE);
}

void BrowserWindow::Toast(const std::string& text) { OpenOverlay("toast", {{"text", text}}); }

int BrowserWindow::AddPrompt(int tab, const std::string& kind, json data, std::function<void(const json&)> done) {
  // The downloads panel opens by itself and must not cover a question about the same download.
  if (overlay_kind_ == "downloads") CloseOverlay();
  prompts_.push_back({next_prompt_++, tab, kind, std::move(data), std::move(done)});
  RefreshPrompt();
  return prompts_.back().id;
}

void BrowserWindow::RefreshPrompt() {
  if (closing_ || !overlay_) return;
  const Prompt* show = nullptr;
  for (auto& p : prompts_) {
    if (p.tab != 0 && p.tab != active_) continue;
    // What Howl asks by itself can wait for any other question.
    auto waits = [](const Prompt& q) { return q.kind == "default" || q.kind == "update"; };
    if (!show || (!waits(p) && (waits(*show) || (p.tab == 0 && show->tab != 0)))) show = &p;
  }
  int id = show ? show->id : 0;
  if (id == shown_prompt_) return;
  shown_prompt_ = id;
  overlay_->Post({{"type", "prompt"}, {"id", id}, {"kind", show ? show->kind : ""}, {"data", show ? show->data : json()}});
}

void BrowserWindow::DropPrompts(int tab_id, bool closing) {
  std::vector<Prompt> dropped;
  for (auto it = prompts_.begin(); it != prompts_.end();) {
    if (it->tab == tab_id && (closing || !it->stays)) {
      dropped.push_back(std::move(*it));
      it = prompts_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto& p : dropped)
    if (p.done) p.done(nullptr);
  RefreshPrompt();
}

void BrowserWindow::AskPermission(Tab* tab, const std::string& origin, const std::string& kind,
                                  std::function<void(std::optional<bool>)> done) {
  AddPrompt(tab->id(), "permission", {{"origin", origin}, {"kind", kind}, {"private", private_}},
            [this, origin, kind, done](const json& value) {
              if (!value.is_boolean()) return done(std::nullopt);  // dismissed: ask again next time
              bool allowed = value;
              if (private_) private_permissions[origin + " " + kind] = allowed;
              else app().storage().SetPermission(origin, kind, allowed);
              done(allowed);
            });
}

void BrowserWindow::ChooseLogin(const json& data, std::function<void(const json&)> done) {
  OpenOverlay("logins", data, std::move(done));
}

void BrowserWindow::AskSaveLogin(Tab* tab, const json& data, std::function<void(const json&)> done) {
  std::erase_if(prompts_, [&](Prompt& p) { return p.tab == tab->id() && p.kind == "login"; });
  prompts_.push_back({next_prompt_++, tab->id(), "login", data, std::move(done), true});
  int id = prompts_.back().id;
  RefreshPrompt();
  app().After(60000, [this, id, hwnd = hwnd_] {
    if (!Alive(hwnd, this)) return;
    std::erase_if(prompts_, [&](Prompt& p) { return p.id == id; });
    RefreshPrompt();
  });
}

void BrowserWindow::AskDefaultBrowser() {
  AddPrompt(0, "default",
            {{"title", "Make Howl your main browser?"},
             {"text", "Links from other programs then open here. Windows opens its settings, where you confirm it with \u201CSet default\u201D."},
             {"accept", "Make it my main browser"},
             {"cancel", "Not now"}},
            [this](const json& value) {
              if (value == true) ChooseDefaultBrowser(hwnd_);
            });
}

bool BrowserWindow::AskUpdate(const std::string& version) {
  if (fullscreen_ || closing_ || IsIconic(hwnd_) || !overlay_ || !overlay_->ready() || !ui_->ready()) return false;
  AddPrompt(0, "update", {{"version", version}}, [this](const json& value) {
    if (!value.is_boolean()) return;  // the window closed: ask again another time
    app().UpdateAnswered();
    if (value == true) ui_->Post({{"type", "command"}, {"name", "install-update"}});
  });
  return true;
}
bool BrowserWindow::AsksUpdate() const {
  return std::any_of(prompts_.begin(), prompts_.end(), [](const Prompt& p) { return p.kind == "update"; });
}
void BrowserWindow::DropUpdateQuestion() {
  if (std::erase_if(prompts_, [](const Prompt& p) { return p.kind == "update"; })) RefreshPrompt();
}

void BrowserWindow::HideFromCapture(bool hide) {
  SetWindowDisplayAffinity(hwnd_, hide ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void BrowserWindow::ShowUnresponsive(Tab* tab) {
  AddPrompt(tab->id(), "confirm",
            {{"title", "This page is not responding"},
             {"text", tab->title()},
             {"accept", "Reload page"},
             {"cancel", "Wait"}},
            [this, id = tab->id()](const json& value) {
              Tab* t = Find(id);
              if (value == true && t) t->Recreate();
              else if (t) t->ResumeWaiting();
            });
}

// ---- Commands and keys

bool BrowserWindow::OnKey(const KeyPress& k, bool from_page) {
  if (k.ctrl && k.alt) return false;  // AltGr types characters
  const char* command = nullptr;
  bool repeats = false;  // whether holding the key repeats the command
  if (k.ctrl && !k.shift) {
    switch (k.key) {
      case 'T': command = "new-tab"; break;
      case 'N': command = "new-window"; break;
      case 'W': case VK_F4: command = "close-tab"; break;
      case VK_TAB: case VK_NEXT: command = "next-tab"; repeats = true; break;
      case VK_PRIOR: command = "previous-tab"; repeats = true; break;
      case 'L': command = "focus-address"; break;
      case 'K': case 'E': command = "focus-search"; break;
      case 'R': command = "reload"; break;
      case VK_F5: command = "hard-reload"; break;
      case 'F': command = "find"; break;
      case 'G': command = "find-next"; repeats = true; break;
      case 'P': command = "print"; break;
      case 'S': command = "save-page"; break;
      case 'U': command = "view-source"; break;
      case 'O': command = "open-file"; break;
      case 'D': command = "bookmark-page"; break;
      case 'H': command = "history"; break;
      case 'J': command = "downloads"; break;
      case VK_OEM_PLUS: case VK_ADD: command = "zoom-in"; repeats = true; break;
      case VK_OEM_MINUS: case VK_SUBTRACT: command = "zoom-out"; repeats = true; break;
      case '0': case VK_NUMPAD0: command = "zoom-reset"; break;
      case '9': case VK_NUMPAD9: command = "last-tab"; break;
    }
    int digit = k.key >= '1' && k.key <= '8' ? k.key - '1' : k.key >= VK_NUMPAD1 && k.key <= VK_NUMPAD8 ? k.key - VK_NUMPAD1 : -1;
    if (digit >= 0) {
      if (digit < (int)tabs_.size()) Activate(tabs_[digit]->id());
      return true;
    }
  } else if (k.ctrl && k.shift) {
    switch (k.key) {
      case 'N': command = "new-private-window"; break;
      case 'W': command = "close-window"; break;
      case 'T': command = "reopen-tab"; break;
      case VK_TAB: command = "previous-tab"; repeats = true; break;
      case VK_PRIOR: command = "move-tab-left"; repeats = true; break;
      case VK_NEXT: command = "move-tab-right"; repeats = true; break;
      case 'R': command = "hard-reload"; break;
      case 'G': command = "find-previous"; repeats = true; break;
      case 'B': command = "toggle-bookmarks-bar"; break;
      case 'O': command = "bookmarks"; break;
      case 'D': command = "bookmark-all"; break;
      case 'I': case 'J': case 'C': command = "devtools"; break;
      case VK_DELETE: command = "clear-data"; break;
      case VK_OEM_PLUS: command = "zoom-in"; repeats = true; break;
      case 'L': command = "fill-login"; break;
    }
  } else if (k.alt) {
    switch (k.key) {
      case VK_LEFT: command = "back"; break;
      case VK_RIGHT: command = "forward"; break;
      case VK_HOME: command = "home"; break;
      case 'D': command = "focus-address"; break;
      case 'E': case 'F': command = "menu"; break;
      case VK_F4: command = "close-window"; break;
      case VK_SPACE: command = "system-menu"; break;
    }
  } else {
    switch (k.key) {
      case VK_F3: command = k.shift ? "find-previous" : "find-next"; repeats = true; break;
      case VK_F5: command = k.shift ? "hard-reload" : "reload"; break;
      case VK_F6: command = from_page ? "focus-address" : "focus-page"; break;
      case VK_F10: if (!k.shift) command = "menu"; break;
      case VK_F11: command = "fullscreen"; break;
      case VK_F12: command = "devtools"; break;
      case VK_BROWSER_BACK: command = "back"; break;
      case VK_BROWSER_FORWARD: command = "forward"; break;
      case VK_BROWSER_REFRESH: command = "reload"; break;
      case VK_ESCAPE:
        if (k.shift) command = "task-manager";
        else if (from_page) {
          if (Tab* tab = active()) tab->Stop();
          return false;  // the page may want it too
        }
        break;
    }
  }
  if (!command) return false;
  if (!k.repeat || repeats) app().Post([this, hwnd = hwnd_, name = std::string(command)] {
      if (Alive(hwnd, this)) Command(name);
    });
  return true;
}

void BrowserWindow::Command(const std::string& name) {
  Tab* tab = active();
  if (!tab || closing_) return;
  bool web = tab->web() && tab->page() == Page::Web;
  int index = IndexOf(active_), count = (int)tabs_.size();

  if (name == "new-tab") AddTab();
  else if (name == "new-window") app().NewWindow(false);
  else if (name == "new-private-window") app().NewWindow(true);
  else if (name == "close-tab") UserCloseTab(active_);
  else if (name == "close-window") Close(false);
  else if (name == "reopen-tab") ReopenClosed();
  else if (name == "next-tab") Activate(tabs_[(index + 1) % count]->id());
  else if (name == "previous-tab") Activate(tabs_[(index + count - 1) % count]->id());
  else if (name == "last-tab") Activate(tabs_.back()->id());
  else if (name == "move-tab-left") MoveTab(active_, index - 1);
  else if (name == "move-tab-right") MoveTab(active_, index + 1);
  else if (name == "back") tab->GoBack();
  else if (name == "forward") tab->GoForward();
  else if (name == "reload") tab->Reload(false);
  else if (name == "hard-reload") tab->Reload(true);
  else if (name == "stop") tab->Stop();
  else if (name == "home") OpenUrl("howl://newtab");
  else if (name == "history") OpenInternal(Page::History);
  else if (name == "bookmarks") OpenInternal(Page::Bookmarks);
  else if (name == "passwords") OpenInternal(Page::Passwords);
  else if (name == "lock-passwords") app().passwords().Lock();
  else if (name == "settings") OpenInternal(Page::Settings);
  else if (name == "quit") app().Quit(this, false);
  else if (name == "fullscreen") {
    if (content_fullscreen_ && tab->web()) tab->web()->ExecuteScript(L"document.exitFullscreen()", nullptr);
    else SetWindowFullscreen(!window_fullscreen_);
  } else if (name == "toggle-bookmarks-bar") {
    app().settings().bookmarks_bar = !app().settings().bookmarks_bar;
    app().SaveSettings();
  } else if (name == "print") {
    if (auto w16 = As<ICoreWebView2_16>(tab->web()); w16 && web) w16->ShowPrintUI(COREWEBVIEW2_PRINT_DIALOG_KIND_BROWSER);
  } else if (name == "save-page") {
    if (auto w25 = As<ICoreWebView2_25>(tab->web()); w25 && web)
      w25->ShowSaveAsUI(Callback<ICoreWebView2ShowSaveAsUICompletedHandler>([](HRESULT, COREWEBVIEW2_SAVE_AS_UI_RESULT) {
                          return S_OK;
                        }).Get());
  } else if (name == "view-source") {
    if (web && !tab->url().starts_with("view-source:")) OpenUrl("view-source:" + tab->url(), true, active_);
  } else if (name == "devtools") {
    if (web) tab->web()->OpenDevToolsWindow();
  } else if (name == "task-manager") {
    if (auto w6 = As<ICoreWebView2_6>(tab->web())) w6->OpenTaskManagerWindow();
  } else if (name == "open-file") {
    OpenFileDialog();
  } else if (name == "zoom-in" || name == "zoom-out" || name == "zoom-reset") {
    static const double levels[] = {0.25, 0.33, 0.5, 0.67, 0.75, 0.8, 0.9, 1, 1.1, 1.25, 1.5, 1.75, 2, 2.5, 3, 4, 5};
    double now = tab->zoom(), next = name == "zoom-reset" ? 1 : now;
    if (name == "zoom-in") {
      for (double l : levels)
        if (l > now + 0.005) {
          next = l;
          break;
        }
    } else if (name == "zoom-out") {
      for (double l : levels)
        if (l < now - 0.005) next = l;
    }
    tab->SetZoom(next);
  } else if (name == "focus-page") {
    focus_ = FocusTarget::Page;
    RestoreFocus();
  } else if (name == "system-menu") {
    RECT r;
    GetWindowRect(hwnd_, &r);
    int chosen = TrackPopupMenu(GetSystemMenu(hwnd_, FALSE), TPM_RETURNCMD, r.left + 8, r.top + caption_height_, 0, hwnd_, nullptr);
    if (chosen) PostMessageW(hwnd_, WM_SYSCOMMAND, chosen, 0);
  } else if (fullscreen_ && !window_fullscreen_) {
    return;  // the toolbar is not there to act on
  } else if (name == "find-next" || name == "find-previous") {
    if (find_text_.empty()) {
      ui_->Focus();
      ui_->Post({{"type", "command"}, {"name", "find"}});
    } else {
      FindInPage({{"text", find_text_}, {"backwards", name == "find-previous"}});
    }
  } else {
    // The rest belongs to the UI: focus-address, focus-search, find, menu, downloads, bookmark-page...
    if (fullscreen_) SetWindowFullscreen(false);
    if (name == "clear-data") OpenInternal(Page::Settings);
    // Menus and panels take the focus themselves and give it back to where it was.
    if (name.starts_with("focus-") || name == "find") ui_->Focus();
    ui_->Post({{"type", "command"}, {"name", name}});
  }
}

void BrowserWindow::OpenFileDialog() {
  ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
  if (dialog->Show(hwnd_) != S_OK) return;
  ComPtr<IShellItem> item;
  PWSTR path = nullptr;
  if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return;
  Submit(Narrow(path), false);
  CoTaskMemFree(path);
}

// ---- Find in page

void BrowserWindow::FindInPage(const json& m) {
  Tab* tab = active();
  auto w28 = tab ? As<ICoreWebView2_28>(tab->web()) : nullptr;
  auto e15 = As<ICoreWebView2Environment15>(app().env());
  if (!w28 || !e15) return;
  std::string text = m.value("text", "");
  if (text.empty()) return StopFind();
  if (find_ && text == find_text_) {
    if (m.value("backwards", false)) find_->FindPrevious();
    else find_->FindNext();
    return;
  }
  bool fresh = !find_;
  if (fresh) w28->get_Find(&find_);
  if (!find_) return;
  find_text_ = text;
  if (fresh) {
    EventRegistrationToken token;
    auto report = [this](ICoreWebView2Find* f) {
      if (closing_ || f != find_.Get()) return;
      INT32 index = -1, count = 0;
      f->get_ActiveMatchIndex(&index);
      f->get_MatchCount(&count);
      ui_->Post({{"type", "find"}, {"index", index}, {"count", count}});
    };
    if (find_seen_.insert(tab->web()).second) {
      find_->add_MatchCountChanged(Callback<ICoreWebView2FindMatchCountChangedEventHandler>([report](ICoreWebView2Find* f, IUnknown*) {
                                     report(f);
                                     return S_OK;
                                   }).Get(),
                                   &token);
      find_->add_ActiveMatchIndexChanged(
          Callback<ICoreWebView2FindActiveMatchIndexChangedEventHandler>([report](ICoreWebView2Find* f, IUnknown*) {
            report(f);
            return S_OK;
          }).Get(),
          &token);
    }
  } else {
    find_->Stop();
  }
  ComPtr<ICoreWebView2FindOptions> options;
  e15->CreateFindOptions(&options);
  options->put_FindTerm(Widen(text).c_str());
  options->put_SuppressDefaultFindDialog(TRUE);
  options->put_ShouldHighlightAllMatches(TRUE);
  find_->Start(options.Get(), Callback<ICoreWebView2FindStartCompletedHandler>([this](HRESULT) {
                                if (closing_ || !find_) return S_OK;
                                INT32 index = -1, count = 0;
                                find_->get_ActiveMatchIndex(&index);
                                find_->get_MatchCount(&count);
                                ui_->Post({{"type", "find"}, {"index", index}, {"count", count}});
                                return S_OK;
                              }).Get());
}

void BrowserWindow::StopFind() {
  if (find_) find_->Stop();
  find_ = nullptr;
  find_text_.clear();
}

}  // namespace howl
