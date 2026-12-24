#include "app/password_dialog.h"

#include <dwmapi.h>

#include <thread>

#include "app/resources.h"
#include "setup/native_theme.h"

namespace howl {

using namespace theme;

static constexpr wchar_t kClass[] = L"HowlBrowserPassword";
static constexpr UINT kWorked = WM_APP + 1;
static constexpr int kMaxLength = 1024;
enum { kAccept = IDOK, kCancel = IDCANCEL, kAlternative = 100, kFirstField = 200 };

static HWND open_dialog = nullptr;

namespace {

struct Window {
  PasswordDialog& spec;
  HWND hwnd = nullptr, accept = nullptr;
  std::vector<HWND> edits;
  std::vector<RECT> frames;  // the painted boxes around the edits
  UINT dpi = 96;
  HFONT font = nullptr, bold = nullptr;
  HBRUSH back = CreateSolidBrush(kBack);
  RECT text{}, warning{}, message{};
  std::wstring error;
  bool working = false, done = false;
  PasswordDialog::Result result = PasswordDialog::Result::Cancelled;

  explicit Window(PasswordDialog& s) : spec(s) {}
  int Px(int v) const { return MulDiv(v, dpi, 96); }

  int Measure(const std::wstring& s, int width) const {
    if (s.empty()) return 0;
    HDC dc = GetDC(hwnd);
    auto old = SelectObject(dc, font);
    RECT r{0, 0, width, 0};
    DrawTextW(dc, s.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    return r.bottom;
  }

  void Build() {
    font = MakeFont(dpi, 13, FW_NORMAL, L"Segoe UI Variable Text");
    bold = MakeFont(dpi, 20, FW_SEMIBOLD, L"Segoe UI Variable Display");
    HINSTANCE instance = GetModuleHandleW(nullptr);
    const int left = Px(24), width = Px(400);
    int y = Px(72);
    auto block = [&](const std::wstring& s, RECT& r) {
      r = {left, y, left + width, y + Measure(s, width)};
      if (!s.empty()) y = r.bottom + Px(12);
    };
    block(spec.text, text);
    block(spec.warning, warning);
    for (size_t i = 0; i < spec.fields.size(); i++) {
      HWND label = CreateWindowExW(0, L"STATIC", spec.fields[i].c_str(), WS_CHILD | WS_VISIBLE, left, y, width, Px(20), hwnd,
                                   nullptr, instance, nullptr);
      SendMessageW(label, WM_SETFONT, (WPARAM)font, FALSE);
      y += Px(22);
      RECT frame{left, y, left + width, y + Px(36)};
      frames.push_back(frame);
      HWND edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
                                  left + Px(12), y + Px(9), width - Px(24), Px(20), hwnd,
                                  (HMENU)(INT_PTR)(kFirstField + i), instance, nullptr);
      SendMessageW(edit, WM_SETFONT, (WPARAM)font, FALSE);
      SendMessageW(edit, EM_LIMITTEXT, kMaxLength, 0);
      edits.push_back(edit);
      y += Px(48);
    }
    message = {left, y, left + width, y + Px(40)};
    y += Px(44);
    auto button = [&](int id, const std::wstring& label, int x, int w) {
      return CreateWindowExW(0, L"BUTTON", label.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, x, y, w, Px(36),
                             hwnd, (HMENU)(INT_PTR)id, instance, nullptr);
    };
    // Tab order follows creation: fields, accept, cancel, alternative.
    accept = button(kAccept, spec.accept, left + width - Px(140), Px(140));
    button(kCancel, L"Cancel", left + width - Px(140 + 8 + 88), Px(88));
    if (!spec.alternative.empty()) button(kAlternative, spec.alternative, left, Px(152));
    y += Px(36 + 24);

    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    RECT size{0, 0, width + 2 * left, y};
    AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi);
    int w = size.right - size.left, h = size.bottom - size.top;
    RECT owner;
    GetWindowRect(GetWindow(hwnd, GW_OWNER), &owner);
    SetWindowPos(hwnd, nullptr, owner.left + (owner.right - owner.left - w) / 2,
                 owner.top + (owner.bottom - owner.top - h) / 3, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
  }

  void Paint() {
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(hwnd, &paint);
    SetBkMode(dc, TRANSPARENT);
    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, Px(32), Px(32), 0));
    DrawIconEx(dc, Px(24), Px(22), icon, Px(32), Px(32), 0, nullptr, DI_NORMAL);
    DestroyIcon(icon);
    SelectObject(dc, bold);
    SetTextColor(dc, kText);
    RECT title{Px(68), Px(22), Px(424), Px(54)};
    DrawTextW(dc, spec.title.c_str(), -1, &title, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, font);
    auto write = [&](const std::wstring& s, RECT r, COLORREF color) {
      SetTextColor(dc, color);
      DrawTextW(dc, s.c_str(), -1, &r, DT_WORDBREAK | DT_NOPREFIX);
    };
    write(spec.text, text, kMuted);
    write(spec.warning, warning, kDanger);
    write(working ? spec.busy : error, message, working ? kMuted : kDanger);
    HWND focus = GetFocus();
    for (size_t i = 0; i < frames.size(); i++) Fill(dc, frames[i], kSurface, focus == edits[i] ? kPaper : kControl, Px(16));
    EndPaint(hwnd, &paint);
  }

  // Composed (NFC), so that the same password typed on another keyboard gives the same bytes.
  static SecureBytes Read(HWND edit) {
    int length = GetWindowTextLengthW(edit);
    if (length <= 0) return {};
    SecureBytes typed((length + 1) * sizeof(wchar_t));
    auto* wide = reinterpret_cast<wchar_t*>(typed.data());
    length = GetWindowTextW(edit, wide, length + 1);
    int room = NormalizeString(NormalizationC, wide, length, nullptr, 0);
    if (room <= 0) return {};
    SecureBytes composed((size_t)room * sizeof(wchar_t));
    auto* out = reinterpret_cast<wchar_t*>(composed.data());
    int n = NormalizeString(NormalizationC, wide, length, out, room);
    return n > 0 ? SecureBytes::FromWide({out, (size_t)n}) : SecureBytes();
  }
  // The edit control keeps its text in ordinary memory, so it is overwritten there first.
  void Clear() {
    for (HWND edit : edits) {
      int length = GetWindowTextLengthW(edit);
      if (length > 0) SetWindowTextW(edit, std::wstring((size_t)length, L'*').c_str());
      SetWindowTextW(edit, L"");
      SendMessageW(edit, EM_EMPTYUNDOBUFFER, 0, 0);
    }
  }

  void Say(const std::wstring& what) {
    error = what;
    InvalidateRect(hwnd, &message, TRUE);
    if (!what.empty()) NotifyWinEvent(EVENT_SYSTEM_ALERT, hwnd, OBJID_WINDOW, CHILDID_SELF);
  }

  bool Waiting() {
    int ms = spec.wait_ms ? spec.wait_ms() : 0;
    EnableWindow(accept, ms <= 0 && !working);
    if (ms <= 0) return false;
    Say(L"Too many wrong attempts. Try again in " + std::to_wstring((ms + 999) / 1000) + L" s.");
    SetTimer(hwnd, 1, 250, nullptr);
    return true;
  }

  void Submit() {
    if (working || Waiting()) return;
    auto passwords = std::make_shared<std::vector<SecureBytes>>();
    for (HWND edit : edits) passwords->push_back(Read(edit));
    if (std::wstring wrong = spec.check ? spec.check(*passwords) : L""; !wrong.empty()) return Say(wrong);
    working = true;
    Say(L"");
    EnableWindow(accept, FALSE);
    // The thread reports back with its error text; the dialog stays open until it has.
    // It owns copies of all it needs, in case the window goes first.
    std::thread([work = spec.work, passwords, target = hwnd] {
      auto* wrong = new std::string;
      try {
        work(*passwords);
      } catch (const std::exception& e) {
        *wrong = *e.what() ? e.what() : "Something went wrong.";
      }
      passwords->clear();
      PostMessageW(target, kWorked, 0, (LPARAM)wrong);
    }).detach();
  }

  void Worked(std::string wrong) {
    working = false;
    if (wrong.empty()) {
      try {
        spec.finish();
      } catch (const std::exception& e) {
        wrong = e.what();
      }
    }
    if (wrong.empty()) return Close(PasswordDialog::Result::Done);
    Clear();
    SetFocus(edits.front());
    if (!Waiting()) Say(Widen(wrong));
    EnableWindow(accept, !(spec.wait_ms && spec.wait_ms() > 0));
  }

  void Close(PasswordDialog::Result r) {
    if (done) return;
    if (working) {  // finish the attempt first, so its keys are wiped in order
      r = PasswordDialog::Result::Cancelled;
      closing = true;
      return;
    }
    result = r;
    done = true;
    Clear();
  }
  bool closing = false;

  LRESULT Handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
      case WM_PAINT:
        Paint();
        return 0;
      case WM_DRAWITEM:
        DrawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l), font, dpi, w == kAccept);
        return TRUE;
      case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)w, kText);
        SetBkColor((HDC)w, kBack);
        return (LRESULT)back;
      case WM_CTLCOLOREDIT:
        SetTextColor((HDC)w, kText);
        SetBkColor((HDC)w, kSurface);
        SetDCBrushColor((HDC)w, kSurface);
        return (LRESULT)GetStockObject(DC_BRUSH);
      case WM_COMMAND:
        if (HIWORD(w) == EN_SETFOCUS || HIWORD(w) == EN_KILLFOCUS) {
          for (auto& f : frames) InvalidateRect(hwnd, &f, FALSE);
        } else if (LOWORD(w) == kAccept) {
          Submit();
        } else if (LOWORD(w) == kCancel) {
          Close(PasswordDialog::Result::Cancelled);
        } else if (LOWORD(w) == kAlternative) {
          Close(PasswordDialog::Result::Alternative);
        }
        return 0;
      case WM_TIMER:
        KillTimer(hwnd, 1);
        if (!Waiting()) Say(L"");
        return 0;
      case kWorked: {
        std::unique_ptr<std::string> wrong(reinterpret_cast<std::string*>(l));
        if (closing) {
          working = false;
          Close(PasswordDialog::Result::Cancelled);
        } else {
          Worked(*wrong);
        }
        return 0;
      }
      case WM_DESTROY:  // the owner went away
        done = true;
        return 0;
      case WM_CLOSE:
        Close(PasswordDialog::Result::Cancelled);
        return 0;
    }
    return DefWindowProcW(hwnd, m, w, l);
  }

  static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return self ? self->Handle(m, w, l) : DefWindowProcW(h, m, w, l);
  }
};

}  // namespace

void PasswordDialog::CancelOpen() {
  if (open_dialog) PostMessageW(open_dialog, WM_CLOSE, 0, 0);
}

PasswordDialog::Result PasswordDialog::Run(HWND owner) {
  if (open_dialog) {
    SetForegroundWindow(open_dialog);
    return Result::Cancelled;
  }
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = Window::Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(kBack);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    registered = true;
  }
  Window window(*this);
  window.dpi = GetDpiForWindow(owner);
  // WS_CLIPCHILDREN is left out: the frames are painted around the edit controls.
  HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, kClass, title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 0, 100, 100,
                              owner, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!hwnd) return Result::Cancelled;
  open_dialog = window.hwnd = hwnd;
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)&window);
  BOOL dark = TRUE;
  DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
  DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &kBack, sizeof kBack);
  SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
  window.Build();
  EnableWindow(owner, FALSE);
  ShowWindow(hwnd, SW_SHOWNORMAL);
  SetForegroundWindow(hwnd);
  if (!window.edits.empty()) SetFocus(window.edits.front());
  window.Waiting();

  MSG msg;
  while (!window.done) {
    int got = GetMessageW(&msg, nullptr, 0, 0);
    if (got <= 0) {
      PostQuitMessage((int)msg.wParam);
      break;
    }
    if (IsDialogMessageW(hwnd, &msg)) continue;
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  window.Clear();
  // Enabled again before the dialog goes, or Windows would activate some other program.
  EnableWindow(owner, TRUE);
  SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
  DestroyWindow(hwnd);
  open_dialog = nullptr;
  DeleteObject(window.font);
  DeleteObject(window.bold);
  DeleteObject(window.back);
  return window.result;
}

}  // namespace howl
