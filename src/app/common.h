#pragma once
#include <windows.h>
#include <windowsx.h>

#include <WebView2.h>
#include <wrl.h>

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

#include "core/text.h"

namespace howl {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using nlohmann::json;

// Calls a WebView2 string getter: GetText(args, &ICoreWebView2...::get_Uri).
template <class T, class I>
std::string GetText(T* object, HRESULT (STDMETHODCALLTYPE I::*getter)(LPWSTR*)) {
  LPWSTR text = nullptr;
  std::string out;
  if (object && SUCCEEDED((object->*getter)(&text)) && text) out = Narrow(text);
  CoTaskMemFree(text);
  return out;
}
template <class I>
bool GetFlag(I* object, HRESULT (STDMETHODCALLTYPE I::*getter)(BOOL*)) {
  BOOL value = FALSE;
  return object && SUCCEEDED((object->*getter)(&value)) && value;
}
template <class I, class T>
ComPtr<I> As(const ComPtr<T>& from) {
  ComPtr<I> out;
  if (from) from.As(&out);
  return out;
}
template <class I>
ComPtr<I> As(IUnknown* from) {
  ComPtr<I> out;
  if (from) from->QueryInterface(IID_PPV_ARGS(&out));
  return out;
}

inline ComPtr<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler> IgnoreResultHandler() {
  return Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>([](HRESULT, LPCWSTR) { return S_OK; });
}
#define IgnoreResult() IgnoreResultHandler().Get()

void Log(const std::string& text);

// Exceptions must not travel through COM or window procedures. A failed write to the
// profile costs that one record, never the browser.
template <class F>
void Guard(F&& f) {
  try {
    f();
  } catch (const std::exception& e) {
    Log(e.what());
  }
}

// #17181b, the ink token.
inline constexpr COLORREF kBackgroundRef = RGB(0x17, 0x18, 0x1B);
inline constexpr COREWEBVIEW2_COLOR kBackground{255, 0x17, 0x18, 0x1B};
inline constexpr COREWEBVIEW2_COLOR kWhite{255, 255, 255, 255};
inline constexpr COREWEBVIEW2_COLOR kTransparent{0, 0, 0, 0};

}  // namespace howl
