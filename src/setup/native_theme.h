#pragma once
#include <windows.h>

// The design tokens and controls for the few native windows: the installer and password dialogs.
namespace howl::theme {

// Pencil greys on paper, over near-black, taken from the logo.
inline constexpr COLORREF kBack = RGB(0x17, 0x18, 0x1B), kSurface = RGB(0x26, 0x28, 0x2D), kRaised = RGB(0x38, 0x3B, 0x42),
                          kLine = RGB(0x38, 0x3B, 0x42), kControl = RGB(0x7E, 0x82, 0x8B), kText = RGB(0xF0, 0xEF, 0xEC),
                          kMuted = RGB(0xA6, 0xA9, 0xB0), kPaper = RGB(0xF0, 0xEF, 0xEC), kDanger = RGB(0xF2, 0x7A, 0x6B);

inline HFONT MakeFont(UINT dpi, int size, int weight, const wchar_t* face) {
  return CreateFontW(-MulDiv(size, dpi, 96), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
}

inline void Fill(HDC dc, const RECT& r, COLORREF fill, COLORREF line, int radius) {
  HBRUSH brush = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, 1, line);
  auto old_brush = SelectObject(dc, brush);
  auto old_pen = SelectObject(dc, pen);
  RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
  SelectObject(dc, old_brush);
  SelectObject(dc, old_pen);
  DeleteObject(brush);
  DeleteObject(pen);
}

// An owner-drawn button; `primary` is the light one.
inline void DrawButton(const DRAWITEMSTRUCT& item, HFONT font, UINT dpi, bool primary) {
  auto px = [dpi](int v) { return MulDiv(v, dpi, 96); };
  wchar_t text[100];
  GetWindowTextW(item.hwndItem, text, 100);
  HBRUSH back = CreateSolidBrush(kBack);
  FillRect(item.hDC, &item.rcItem, back);
  DeleteObject(back);
  bool focus = (item.itemState & ODS_FOCUS) != 0, off = (item.itemState & ODS_DISABLED) != 0;
  COLORREF fill = primary && !off ? kPaper : kRaised;
  RECT r = item.rcItem;
  Fill(item.hDC, r, fill, focus ? kText : primary && !off ? kPaper : kLine, px(20));
  if (focus) {
    InflateRect(&r, -px(2), -px(2));
    Fill(item.hDC, r, fill, kBack, px(16));
  }
  SetBkMode(item.hDC, TRANSPARENT);
  SelectObject(item.hDC, font);
  SetTextColor(item.hDC, off ? kMuted : primary ? kBack : kText);
  DrawTextW(item.hDC, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

}  // namespace howl::theme
