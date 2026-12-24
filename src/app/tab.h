#pragma once
#include <optional>
#include <vector>

#include "app/common.h"
#include "app/passwords.h"
#include "core/session.h"

namespace howl {

class BrowserWindow;

// Internal pages are drawn by the UI view behind the page area; the tab's web view is hidden then.
enum class Page { Web, NewTab, Settings, History, Bookmarks, Passwords, Error, Certificate, Crash };

struct CertificateProblem {
  std::string host, subject, issuer;
  double valid_from = 0, valid_to = 0;
  int status = 0;
};

class Tab : public std::enable_shared_from_this<Tab> {
 public:
  Tab(BrowserWindow* window, int id) : window_(window), id_(id) {}
  ~Tab() { Close(); }

  int id() const { return id_; }
  Page page() const { return page_; }
  const std::string& url() const { return url_; }
  const std::string& title() const { return title_; }
  std::string shown_url() const { return pending_url_.empty() ? url_ : pending_url_; }
  bool has_view() const { return controller_ != nullptr; }
  bool audible() const { return audible_; }
  bool muted() const { return muted_; }
  ICoreWebView2Controller* controller() const { return controller_.Get(); }
  ICoreWebView2* web() const { return web_.Get(); }
  const std::vector<std::string>& blocked_popups() const { return blocked_popups_; }
  const std::vector<std::pair<std::string, int>>& blocked_hosts() const { return blocked_hosts_; }
  std::string SecurityState() const;
  // The origin that logins may be used on right now, from the browser process, or "".
  std::string LoginPageOrigin() const;
  PageAgent* agent() const { return agent_.get(); }
  BrowserWindow* window() const { return window_; }
  uint64_t document() const { return document_; }
  bool loading() const { return loading_; }
  json ToJson() const;
  SessionTab ToSession() const;

  void ShowInternal(Page page);
  void RestoreAsleep(const SessionTab& saved);  // loads when first shown
  void Navigate(const std::string& url, bool typed = false, bool scheme_guessed = false);
  void AdoptPopup(ICoreWebView2NewWindowRequestedEventArgs* args, ICoreWebView2Deferral* deferral);

  void Wake();  // called when the tab becomes active
  void Reload(bool bypass_cache);
  void Stop();
  void GoBack();
  void GoForward();
  void ProceedPastCertificate();
  void Recreate();  // for a renderer that no longer answers
  void ResumeWaiting() { hung_ = false; }
  void SetMuted(bool muted);
  void SetZoom(double factor);
  double zoom() const { return zoom_; }
  void MaybeSuspend(int64_t idle_ms);
  void Layout(const RECT& bounds, bool visible);
  void ApplySettings();
  // Closing a view skips the page's beforeunload handlers, so they are asked first. Reports true
  // when the page has unsaved work it wants to protect.
  void AskUnsaved(std::function<void(bool)> done);
  void Sleep();  // drops the view; the page loads again when shown
  void Close();

  bool pinned = false;
  bool transient = false;  // opened by a link: goes away again if it only starts a download
  int opener = 0;  // id of the tab that opened this one
  int64_t last_active = 0;
  std::optional<SentLogin> typed_name, sent_login;  // see Passwords

 private:
  void Create();
  void Attach();
  void AttachFilter();
  void UpdateFilter();
  void AttachAgent(std::function<void()> ready);
  void OnContentLoading(bool error_page);
  void OnNavigationCompleted(bool success, int status, int http_status);
  void OnResourceRequested(ICoreWebView2WebResourceRequestedEventArgs* args);
  void OnPermission(ICoreWebView2PermissionRequestedEventArgs* args);
  void OnNewWindow(ICoreWebView2NewWindowRequestedEventArgs* args);
  void OnCertificateError(ICoreWebView2ServerCertificateErrorDetectedEventArgs* args);
  void OnProcessFailed(COREWEBVIEW2_PROCESS_FAILED_KIND kind);
  void OnFavicon();
  void ChooseBackground();
  void HideElements();
  void ApplySiteZoom();
  void ZoomChosen(double factor);
  void CountBlocked(const std::string& url);
  void Changed();
  bool CoversDocument() const;  // a certificate warning over a page that is still loaded

  BrowserWindow* window_;
  int id_;
  Page page_ = Page::NewTab;
  std::string url_ = "howl://newtab", title_ = "New tab", icon_;
  std::string pending_url_;    // typed address that has not committed yet
  std::string http_fallback_;  // tried once if the guessed https address does not answer
  std::string to_load_;        // waits for the web view, or for the tab to be shown
  std::string requested_;      // address of the navigation in progress, until it commits
  std::string filter_host_;    // host of the committed document
  bool creating_ = false, loading_ = false, audible_ = false, muted_ = false, suspended_ = false;
  bool can_back_ = false, can_forward_ = false, typed_ = false, reload_ = false, history_move_ = false, committed_ = false;
  bool shield_ = true;  // blocking is on for the current site
  bool hung_ = false;
  bool attached_ = false, filtering_ = false;  // requests come past us
  // A popup that turned into a download: the engine has dropped the contents of the view, and
  // resizing or hiding it now would crash the browser process (seen with runtime 150).
  bool hollow_ = false;
  double zoom_ = 1;
  int blocked_ = 0;
  uint64_t document_ = 0;  // counts commits, to drop results that belong to an old document
  std::vector<std::pair<std::string, int>> blocked_hosts_;
  std::vector<std::string> blocked_popups_;
  int error_status_ = 0;
  CertificateProblem certificate_;
  RECT bounds_{};
  bool visible_ = false;
  ComPtr<ICoreWebView2NewWindowRequestedEventArgs> popup_args_;
  ComPtr<ICoreWebView2Deferral> popup_deferral_;
  ComPtr<ICoreWebView2Controller> controller_;
  ComPtr<ICoreWebView2> web_;
  std::shared_ptr<PageAgent> agent_;
};

const char* PageName(Page page);
bool WebPermissionName(COREWEBVIEW2_PERMISSION_KIND kind, std::string* name);

}  // namespace howl
