#pragma once
#include <functional>
#include <string>
#include <vector>

#include "app/common.h"
#include "core/secret.h"

namespace howl {

// Where passwords for the vault and for export files are typed: a native window, so that they
// never pass through a web view. One dialog at a time.
struct PasswordDialog {
  std::wstring title, text;
  std::wstring warning;              // shown in the danger colour
  std::vector<std::wstring> fields;  // labels
  std::wstring accept, busy;
  std::wstring alternative;  // an extra button, if not empty

  // Checks that need no key: returns what is wrong, or "".
  std::function<std::wstring(const std::vector<SecureBytes>&)> check;
  // Runs on another thread, because deriving a key takes about a second.
  std::function<void(const std::vector<SecureBytes>&)> work;
  // Then, back on this thread. An exception from either is shown and the user can try again.
  std::function<void()> finish;
  std::function<int()> wait_ms;  // how long until the next attempt is accepted

  enum class Result { Cancelled, Done, Alternative };
  Result Run(HWND owner);

  static void CancelOpen();  // when Windows is locked, for example
};

}  // namespace howl
