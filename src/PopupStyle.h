#pragma once

#include <windows.h>
#include <commctrl.h>

namespace PopupStyle {
struct Palette {
    COLORREF surface, text, muted, divider, outline, accent, accentHover, accentPressed,
        accentText, neutralHover, neutralPressed, disabledSurface;
};

inline Palette Colors()
{
    HIGHCONTRASTW settings{};
    settings.cbSize = sizeof(settings);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(settings), &settings, 0) &&
        (settings.dwFlags & HCF_HIGHCONTRASTON)) {
        const auto surface = GetSysColor(COLOR_WINDOW);
        const auto text = GetSysColor(COLOR_WINDOWTEXT);
        const auto accent = GetSysColor(COLOR_HIGHLIGHT);
        return {surface, text, GetSysColor(COLOR_GRAYTEXT), text, text,
            accent, accent, accent, GetSysColor(COLOR_HIGHLIGHTTEXT), surface, surface, surface};
    }
    return {RGB(255, 255, 255), RGB(23, 23, 23), RGB(100, 100, 100),
        RGB(234, 234, 234), RGB(218, 218, 218), RGB(24, 24, 24),
        RGB(45, 45, 45), RGB(0, 0, 0), RGB(255, 255, 255),
        RGB(245, 245, 245), RGB(232, 232, 232), RGB(241, 241, 241)};
}

inline void RoundedRect(HDC dc, RECT bounds, int diameter, COLORREF fill, COLORREF outline)
{
    const auto brush = GetStockObject(DC_BRUSH);
    const auto pen = GetStockObject(DC_PEN);
    const auto oldBrush = SelectObject(dc, brush);
    const auto oldPen = SelectObject(dc, pen);
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, outline);
    RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, diameter, diameter);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
}

inline LRESULT CALLBACK ButtonHover(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
                                    UINT_PTR id, DWORD_PTR hovered)
{
    if (message == WM_MOUSEMOVE && !hovered) {
        TRACKMOUSEEVENT event{sizeof(event), TME_LEAVE, button, 0};
        if (TrackMouseEvent(&event)) {
            SetWindowSubclass(button, ButtonHover, id, 1);
            InvalidateRect(button, nullptr, FALSE);
        }
    } else if (message == WM_MOUSELEAVE) {
        SetWindowSubclass(button, ButtonHover, id, 0);
        InvalidateRect(button, nullptr, FALSE);
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(button, ButtonHover, id);
    }
    return DefSubclassProc(button, message, wParam, lParam);
}

inline void DrawButton(const DRAWITEMSTRUCT& item, bool primary, int diameter)
{
    const auto colors = Colors();
    RECT bounds = item.rcItem;
    SetDCBrushColor(item.hDC, colors.surface);
    FillRect(item.hDC, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    DWORD_PTR hoverState = 0;
    GetWindowSubclass(item.hwndItem, ButtonHover, 1, &hoverState);
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    COLORREF fill = colors.surface;
    COLORREF text = colors.text;
    if (primary) {
        fill = disabled ? colors.disabledSurface : pressed ? colors.accentPressed :
            hoverState ? colors.accentHover : colors.accent;
        text = disabled ? colors.muted : colors.accentText;
    } else if (pressed || hoverState) {
        fill = pressed ? colors.neutralPressed : colors.neutralHover;
    }
    RoundedRect(item.hDC, bounds, diameter, fill, fill);
    wchar_t caption[32]{};
    GetWindowTextW(item.hwndItem, caption, 32);
    const HFONT font = reinterpret_cast<HFONT>(SendMessageW(item.hwndItem, WM_GETFONT, 0, 0));
    const auto oldFont = font ? SelectObject(item.hDC, font) : nullptr;
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, text);
    DrawTextW(item.hDC, caption, -1, &bounds, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    if (oldFont) SelectObject(item.hDC, oldFont);
    if (item.itemState & ODS_FOCUS) {
        InflateRect(&bounds, -3, -3);
        DrawFocusRect(item.hDC, &bounds);
    }
}
}
