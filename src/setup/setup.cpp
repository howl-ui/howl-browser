// The installer: one window, one button. "/S" installs silently, "/D=folder" picks another folder.
#include <windows.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <string>

#include "setup/install.h"
#include "setup/native_theme.h"

using namespace howl;
using namespace howl::theme;

namespace {

enum { kPrimary = 100, kCheck = 101 };
std::string_view program;
std::filesystem::path folder;
std::wstring status = L"Installs for your account only. No administrator rights needed.";
bool desktop = true, installed = false;
HWND primary, check;
HFONT text_font, title_font;
UINT dpi = 96;

int Px(int v) { return MulDiv(v, dpi, 96); }

void DrawControl(const DRAWITEMSTRUCT& item) {
  if (item.CtlID == kPrimary) return DrawButton(item, text_font, dpi, true);
  wchar_t text[100];
  GetWindowTextW(item.hwndItem, text, 100);
  HBRUSH back = CreateSolidBrush(kBack);
  FillRect(item.hDC, &item.rcItem, back);
  DeleteObject(back);
  SetBkMode(item.hDC, TRANSPARENT);
  SelectObject(item.hDC, text_font);
  bool focus = (item.itemState & ODS_FOCUS) != 0;
  RECT r = item.rcItem;
  RECT box{r.left, r.top + (r.bottom - r.top - Px(18)) / 2, r.left + Px(18), 0};
  box.bottom = box.top + Px(18);
  Fill(item.hDC, box, desktop ? kPaper : kRaised, focus ? kText : desktop ? kPaper : kLine, Px(6));
  if (desktop) {
    HPEN pen = CreatePen(PS_SOLID, Px(2), kBack);
    auto old = SelectObject(item.hDC, pen);
    MoveToEx(item.hDC, box.left + Px(4), box.top + Px(9), nullptr);
    LineTo(item.hDC, box.left + Px(8), box.top + Px(13));
    LineTo(item.hDC, box.left + Px(14), box.top + Px(5));
    SelectObject(item.hDC, old);
    DeleteObject(pen);
  }
  r.left += Px(28);
  SetTextColor(item.hDC, kText);
  DrawTextW(item.hDC, text, -1, &r, DT_VCENTER | DT_SINGLELINE);
}

void AskDefault(HWND window) {
  if (IsDefaultBrowser()) return;
  TASKDIALOGCONFIG dialog{sizeof dialog};
  TASKDIALOG_BUTTON buttons[] = {{IDYES, L"Make it my main browser"}, {IDNO, L"Not now"}};
  dialog.hwndParent = window;
  dialog.hInstance = GetModuleHandleW(nullptr);
  dialog.pszMainIcon = MAKEINTRESOURCEW(1);
  dialog.pszWindowTitle = L"Howl Browser";
  dialog.pszMainInstruction = L"Make Howl your main browser?";
  dialog.pszContent = L"Windows opens its settings, where you confirm it with \u201CSet default\u201D.";
  dialog.pButtons = buttons;
  dialog.cButtons = 2;
  dialog.nDefaultButton = IDYES;
  dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
  int chosen = 0;
  if (SUCCEEDED(TaskDialogIndirect(&dialog, &chosen, nullptr, nullptr)) && chosen == IDYES) ChooseDefaultBrowser(window);
}

void Paint(HWND window) {
  PAINTSTRUCT paint;
  HDC dc = BeginPaint(window, &paint);
  RECT client;
  GetClientRect(window, &client);
  SetBkMode(dc, TRANSPARENT);
  HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, Px(48), Px(48), 0));
  DrawIconEx(dc, Px(32), Px(32), icon, Px(48), Px(48), 0, nullptr, DI_NORMAL);
  DestroyIcon(icon);
  SelectObject(dc, title_font);
  SetTextColor(dc, kText);
  RECT title{Px(96), Px(32), client.right - Px(24), Px(80)};
  DrawTextW(dc, L"Howl", -1, &title, DT_VCENTER | DT_SINGLELINE);
  SelectObject(dc, text_font);
  SetTextColor(dc, kMuted);
  RECT body{Px(32), Px(100), client.right - Px(32), Px(160)};
  DrawTextW(dc, status.c_str(), -1, &body, DT_WORDBREAK);
  EndPaint(window, &paint);
}

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_PAINT:
      Paint(window);
      return 0;
    case WM_DRAWITEM:
      DrawControl(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam));
      return TRUE;
    case WM_COMMAND:
      if (LOWORD(wparam) == kCheck) {
        desktop = !desktop;
        InvalidateRect(check, nullptr, FALSE);
      } else if (LOWORD(wparam) == kPrimary || LOWORD(wparam) == IDOK) {
        if (installed) {
          ShellExecuteW(window, L"open", (folder / L"HowlBrowser.exe").c_str(), L"--just-asked", folder.c_str(), SW_SHOWNORMAL);
          DestroyWindow(window);
          return 0;
        }
        std::wstring error = Install(program, folder, desktop);
        installed = error.empty();
        status = installed ? L"Installed. Howl Browser is in your Start menu." : error;
        if (installed) {
          SetWindowTextW(primary, L"Open Howl");
          ShowWindow(check, SW_HIDE);
          SetFocus(primary);
        }
        InvalidateRect(window, nullptr, TRUE);
        if (installed) AskDefault(window);
      } else if (LOWORD(wparam) == IDCANCEL) {
        DestroyWindow(window);
      }
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int) {
  if (FAILED(OleInitialize(nullptr))) return 1;
  HRSRC found = FindResourceW(instance, L"PROGRAM", L"FILES");
  program = {static_cast<const char*>(LockResource(LoadResource(instance, found))), SizeofResource(instance, found)};
  std::wstring args = command_line;
  folder = DefaultInstallFolder();
  if (size_t at = args.find(L"/D="); at != args.npos) {  // last argument, may contain spaces
    std::wstring wanted = args.substr(at + 3);
    // Shells like to add quotes and a trailing space, which Windows accepts for a folder name but
    // not in the middle of a path.
    while (!wanted.empty() && (wanted.back() == L' ' || wanted.back() == L'"')) wanted.pop_back();
    while (!wanted.empty() && wanted.front() == L'"') wanted.erase(0, 1);
    if (!wanted.empty()) folder = wanted;
    args.erase(at);
  }
  bool silent = args.find(L"/S") != args.npos;
  if (!RuntimePresent()) {
    if (!silent)
      MessageBoxW(nullptr,
                  L"Howl needs the Microsoft Edge WebView2 Runtime, which is missing on this PC.\n\nInstall the "
                  L"Evergreen Runtime from https://developer.microsoft.com/microsoft-edge/webview2/ first.",
                  L"Howl", MB_ICONERROR);
    return 3;
  }
  if (silent) return Install(program, folder, false).empty() ? 0 : 1;

  dpi = GetDpiForSystem();
  text_font = MakeFont(dpi, 13, FW_NORMAL, L"Segoe UI Variable Text");
  title_font = MakeFont(dpi, 28, FW_SEMIBOLD, L"Segoe UI Variable Display");
  WNDCLASSW wc{};
  wc.lpfnWndProc = Proc;
  wc.hInstance = instance;
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = CreateSolidBrush(kBack);
  wc.lpszClassName = L"HowlBrowserSetup";
  RegisterClassW(&wc);
  DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  RECT size{0, 0, Px(440), Px(264)};
  AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi);
  int w = size.right - size.left, h = size.bottom - size.top;
  HWND window = CreateWindowExW(0, wc.lpszClassName, L"Install Howl Browser", style,
                                (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h,
                                nullptr, nullptr, instance, nullptr);
  BOOL dark = TRUE;
  DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
  DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &kBack, sizeof kBack);
  check = CreateWindowExW(0, L"BUTTON", L"Add a desktop shortcut", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, Px(32),
                          Px(156), Px(260), Px(28), window, (HMENU)(INT_PTR)kCheck, instance, nullptr);
  primary = CreateWindowExW(0, L"BUTTON", L"Install", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, Px(440 - 32 - 128),
                            Px(204), Px(128), Px(36), window, (HMENU)(INT_PTR)kPrimary, instance, nullptr);
  ShowWindow(window, SW_SHOWNORMAL);
  SetFocus(primary);
  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (IsDialogMessageW(window, &msg)) continue;
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return 0;
}
