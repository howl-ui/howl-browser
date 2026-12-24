#pragma once
#include <dcomp.h>

#include "app/common.h"
#include "core/secret.h"

namespace howl {

struct KeyPress {
  UINT key;
  bool ctrl, shift, alt, repeat;
};

// Hosts one of our own HTML documents (the browser UI or the overlay) as a DirectComposition
// visual. The owner window receives the input and forwards it here. This is the only place
// where web messages are accepted.
class UiView : public std::enable_shared_from_this<UiView> {
 public:
  struct Events {
    std::function<void(const json&)> message;  // everything except "ready"
    std::function<void()> ready;               // the document (re)loaded and lost its state
    std::function<bool(const KeyPress&)> key;
    std::function<void(COREWEBVIEW2_MOVE_FOCUS_REASON)> tab_out;
    std::function<void(bool)> focus;
  };

  UiView(HWND window, const char* document, COREWEBVIEW2_COLOR background, Events events);
  void Create(ICoreWebView2Environment10* env);
  void SetTarget(IDCompositionDesktopDevice* device, IDCompositionVisual* visual) {  // before Create reports back
    device_ = device;
    visual_ = visual;
  }
  bool created() const { return env_ != nullptr; }
  bool ready() const { return ready_; }
  void Close();

  void Post(const json& message);
  // Sends `message` with `secret` in place of its empty "secretHex" member, keeping it out of
  // ordinary memory on this side.
  void PostSecret(const json& message, const SecureBytes& secret);
  // "passwordHex" and "notesHex" are cut out of a message before it is parsed. Valid while the
  // message is being handled; empty if there was none.
  SecureBytes TakePassword() { return std::move(password_); }
  SecureBytes TakeNotes() { return std::move(notes_); }
  void SetSize(SIZE size);
  void SetOffset(POINT offset) { offset_ = offset; }  // of the owner window's client area within the document
  void Focus(COREWEBVIEW2_MOVE_FOCUS_REASON reason = COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
  bool HandleMouse(UINT message, WPARAM wparam, LPARAM lparam);  // true when consumed
  void HoverAt(POINT client);  // for positions Windows treats as non-client
  bool HandleSetCursor();
  bool HandleGetObject(WPARAM wparam, LPARAM lparam, LRESULT* result);
  void ParentMoved();

 private:
  void Attach();
  void ServeFile(ICoreWebView2WebResourceRequestedEventArgs* args);

  HWND window_;
  std::string document_;
  COREWEBVIEW2_COLOR background_;
  Events events_;
  SIZE size_{};
  POINT offset_{};
  bool ready_ = false, tracking_ = false, want_focus_ = false;
  std::vector<std::wstring> queue_;
  SecureBytes password_, notes_;
  ComPtr<IDCompositionDesktopDevice> device_;
  ComPtr<IDCompositionVisual> visual_;
  ComPtr<ICoreWebView2Environment10> env_;
  ComPtr<ICoreWebView2CompositionController> composition_;
  ComPtr<ICoreWebView2Controller> controller_;
  ComPtr<ICoreWebView2> web_;
};

KeyPress ReadKey(ICoreWebView2AcceleratorKeyPressedEventArgs* args, bool* down);

}  // namespace howl
