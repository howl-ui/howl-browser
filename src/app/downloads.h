#pragma once
#include <vector>

#include "app/common.h"
#include "core/storage.h"

namespace howl {

class Tab;

class Downloads {
 public:
  void Start(Tab* tab, bool is_private, HWND window, ICoreWebView2DownloadStartingEventArgs* args);
  json List(bool is_private);
  json Summary(bool is_private);
  // "pause", "resume", "cancel", "open", "show" or "remove".
  void Act(int64_t id, const std::string& action, HWND window);
  void ClearFinished(bool is_private);
  int ActiveCount(bool private_only = false) const;
  void CancelPrivate();
  void ForgetRange(int64_t from, int64_t to);

  // Closing a web view cancels its downloads, so a closing tab hands its view over instead.
  bool OwnsActive(ICoreWebView2* web) const;
  void Adopt(ComPtr<ICoreWebView2Controller> controller, ComPtr<ICoreWebView2> web, HWND window);
  // True if an adopted view still lives in `window`. The caller then hides the window instead of
  // destroying it, and it is destroyed here later.
  bool TakesOver(HWND window);
  void Shutdown();
  void EngineLost();

 private:
  struct Item {
    DownloadRecord record;
    bool is_private = false, paused = false, can_resume = false;
    std::string problem;
    double speed = 0;
    int64_t sample_time = 0, sample_bytes = 0;
    ComPtr<ICoreWebView2DownloadOperation> operation;
    ComPtr<ICoreWebView2> web;
  };
  struct Orphan {
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    HWND window;
  };
  void DropIdleOrphans();
  std::shared_ptr<Item> Find(int64_t id);
  void Watch(const std::shared_ptr<Item>& item);
  void StateChanged(const std::shared_ptr<Item>& item);
  void Changed();

  std::vector<std::shared_ptr<Item>> items_;  // this run, newest first
  std::vector<Orphan> orphans_;
  std::vector<HWND> hidden_windows_;
  int64_t next_private_id_ = -1;  // private downloads never reach the database
  bool notify_pending_ = false;
};

}  // namespace howl
