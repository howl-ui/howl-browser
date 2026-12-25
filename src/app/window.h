#pragma once
#include <deque>
#include <set>
#include <unordered_map>

#include "app/tab.h"
#include "app/ui_view.h"
#include "core/address.h"

namespace howl {

class BrowserWindow {
 public:
  BrowserWindow(bool is_private, const SessionWindow* saved);
  ~BrowserWindow();
  static void RegisterClasses();

  HWND hwnd() const { return hwnd_; }
  bool is_private() const { return private_; }
  void StartViews();   // the engine is available (again)
  void EngineLost();   // the browser process died; every view is gone
  SessionWindow ToSession() const;
  const std::vector<std::shared_ptr<Tab>>& tabs() const { return tabs_; }
  Tab* active() const { return Find(active_); }
  Tab* Find(int id) const;

  // Tabs
  Tab* AddTab(int index = -1, bool activate = true, int opener = 0);
  Tab* OpenUrl(const std::string& url, bool activate = true, int opener = 0);
  void OpenInternal(Page page);
  void OpenPopup(Tab* from, ICoreWebView2NewWindowRequestedEventArgs* args, bool background);
  void Activate(int id);
  void CloseTab(int id, bool remember = true);
  void UserCloseTab(int id);  // lets the page object first
  void Close(bool confirmed);
  void ConfirmClose(int downloads, bool quit);
  void Command(const std::string& name);
  bool OnKey(const KeyPress& key, bool from_page);

  // Called by tabs
  void TabChanged(Tab* tab);
  void TabPageChanged(Tab* tab);  // visibility may have to change
  void PageFocused();
  void PageTabbedOut(COREWEBVIEW2_MOVE_FOCUS_REASON reason);
  void SetContentFullscreen(bool on);
  void AskPermission(Tab* tab, const std::string& origin, const std::string& kind,
                     std::function<void(std::optional<bool>)> done);
  void ShowPageMenu(Tab* tab, ICoreWebView2ContextMenuRequestedEventArgs* args);
  void ShowUnresponsive(Tab* tab);
  void DropPrompts(int tab_id, bool closing);
  void Toast(const std::string& text);
  void ChooseLogin(const json& data, std::function<void(const json&)> done);
  // Stays while the page navigates, because logging in usually does. Gone after a minute.
  void AskSaveLogin(Tab* tab, const json& data, std::function<void(const json&)> done);
  void AskDefaultBrowser();
  bool AskUpdate(const std::string& version);  // false if this is a bad moment
  bool AsksUpdate() const;
  void DropUpdateQuestion();
  void HideFromCapture(bool hide);  // while a password is on the screen

  // Broadcasts from the app
  void Invalidate();  // tab state is sent once per message loop turn
  void Broadcast(const json& message);
  void BookmarksChanged();

  std::set<std::string> allowed_certificate_hosts;  // private windows keep their own
  std::unordered_map<std::string, bool> private_permissions;

 private:
  struct Prompt {
    int id;
    int tab;  // 0: belongs to the window
    std::string kind;
    json data;
    std::function<void(const json&)> done;
    bool stays = false;  // through navigations
  };
  enum class FocusTarget { Ui, Page };

  static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK OverlayProc(HWND, UINT, WPARAM, LPARAM);
  LRESULT Handle(UINT, WPARAM, LPARAM);
  LRESULT HitTest(LPARAM);
  LRESULT CalcSize(WPARAM, LPARAM);

  void OnUiMessage(const json& m);
  void OnOverlayMessage(const json& m);
  void HandleRequest(const json& m, UiView& from);
  json Request(const std::string& method, const json& p);  // synchronous methods
  bool RequestAsync(const std::string& method, const json& p, std::function<void(json)> reply);
  void SendState();
  void SendIcon(const std::string& key);
  json BookmarkList();
  void FocusStartPage();
  void SendEverything(UiView& to);
  void SiteInfo(std::function<void(json)> reply);
  void TabAction(int id, const std::string& action);
  void Submit(const std::string& text, bool new_tab);

  void Layout();
  void TearDown();
  RECT ContentRect() const;
  void SetWindowFullscreen(bool on);
  void ApplyFullscreen();
  void RestoreFocus();
  void OpenOverlay(const std::string& kind, const json& data, std::function<void(const json&)> done = nullptr);
  void CloseOverlay(bool replacing = false);
  void ShowOverlayPanel(const json& rect, bool focus);
  void HideOverlay();
  int AddPrompt(int tab, const std::string& kind, json data, std::function<void(const json&)> done);
  void RefreshPrompt();
  void ReopenClosed();
  void MoveTab(int id, int index);
  void SetPinned(int id, bool pinned);
  void Duplicate(int id);
  void FindInPage(const json& m);
  void StopFind();
  void OpenFileDialog();
  void UpdateTitle();
  void UiReady();
  int IndexOf(int id) const;
  int PinnedCount() const;

  bool private_;
  HWND hwnd_ = nullptr, overlay_hwnd_ = nullptr;
  ComPtr<IDCompositionDesktopDevice> device_;
  ComPtr<IDCompositionTarget> ui_target_, overlay_target_;
  ComPtr<IDCompositionVisual2> ui_visual_, overlay_visual_;
  std::shared_ptr<UiView> ui_, overlay_;

  std::vector<std::shared_ptr<Tab>> tabs_;
  int active_ = 0;
  bool state_pending_ = false, closing_ = false;
  int next_tab_id_ = 1;

  int content_top_ = 0;            // physical pixels, reported by the UI
  std::vector<RECT> interactive_;  // parts of the title bar that take clicks
  int caption_height_ = 0;
  RECT maximize_button_{};
  bool maximize_pressed_ = false, maximize_hover_ = false;

  bool window_fullscreen_ = false, content_fullscreen_ = false, fullscreen_ = false;
  WINDOWPLACEMENT before_fullscreen_{sizeof(WINDOWPLACEMENT)};

  FocusTarget focus_ = FocusTarget::Ui;
  bool overlay_focused_ = false, overlay_shown_ = false;
  bool overlay_open_ = false;  // a menu or panel, as opposed to a prompt
  bool overlay_takes_focus_ = false;
  std::string overlay_kind_;
  std::function<void(const json&)> overlay_done_;
  int overlay_token_ = 0;
  std::deque<Prompt> prompts_;
  int next_prompt_ = 1, shown_prompt_ = 0;

  std::set<std::string> sent_icons_;
  std::unordered_map<int, json> sent_tabs_;  // what the UI knows
  uint64_t state_sent_ = 0;
  std::string window_title_;
  std::vector<std::vector<std::pair<int, SessionTab>>> closed_;  // private windows only
  ComPtr<ICoreWebView2Find> find_;
  std::string find_text_;
  std::set<void*> find_seen_;  // views whose find object already reports to us
};

}  // namespace howl
