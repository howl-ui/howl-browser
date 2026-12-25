#pragma once
#include <shobjidl.h>

#include <string>
#include <vector>

#include "app/common.h"

namespace howl {

// The path the user chose, or "". Runs a message loop of its own.
std::wstring AskFile(HWND owner, bool save, const wchar_t* title, const wchar_t* name, std::vector<COMDLG_FILTERSPEC> types);

}  // namespace howl
