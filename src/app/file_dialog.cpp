#include "app/file_dialog.h"

namespace howl {

std::wstring AskFile(HWND owner, bool save, const wchar_t* title, const wchar_t* name, std::vector<COMDLG_FILTERSPEC> types) {
  ComPtr<IFileDialog> dialog;
  if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
    return {};
  dialog->SetTitle(title);
  dialog->SetFileTypes((UINT)types.size(), types.data());
  if (save) {
    dialog->SetFileName(name);
    dialog->SetDefaultExtension(types[0].pszSpec + 2);
  }
  ComPtr<IShellItem> item;
  PWSTR path = nullptr;
  std::wstring out;
  if (dialog->Show(owner) == S_OK && SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
    out = path;
  CoTaskMemFree(path);
  return out;
}

}  // namespace howl
