#pragma once

#include <windows.h>
#include <algorithm>

// 两个窗口用同一套逻辑尺寸。先在目标屏幕创建隐藏窗口，再用实际 DPI 计算首屏大小。
namespace UiWindow {
inline int Pixels(int dip, UINT dpi) {
    return MulDiv(dip, dpi, 96);
}

inline RECT WorkArea(HMONITOR screen) {
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(screen, &info)) return info.rcWork;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    return work;
}

inline RECT LaunchArea() {
    POINT cursor{};
    GetCursorPos(&cursor);
    return WorkArea(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST));
}

inline void Center(HWND hwnd, RECT work, int widthDip, int heightDip) {
    const UINT dpi = GetDpiForWindow(hwnd);
    const int margin = Pixels(12, dpi);
    const int width = (std::min)(Pixels(widthDip, dpi), int(work.right - work.left) - 2 * margin);
    const int height = (std::min)(Pixels(heightDip, dpi), int(work.bottom - work.top) - 2 * margin);
    SetWindowPos(hwnd, nullptr, work.left + (work.right - work.left - width) / 2,
                 work.top + (work.bottom - work.top - height) / 2, width, height,
                 SWP_NOACTIVATE | SWP_NOZORDER);
}

inline void SizeLimits(HWND hwnd, MINMAXINFO& limits, int minWidth, int minHeight) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info)) return;
    const auto& work = info.rcWork;
    const UINT dpi = GetDpiForWindow(hwnd);
    limits.ptMaxPosition = {work.left - info.rcMonitor.left, work.top - info.rcMonitor.top};
    limits.ptMaxSize = {work.right - work.left, work.bottom - work.top};
    limits.ptMinTrackSize = {(std::min)(LONG(Pixels(minWidth, dpi)), limits.ptMaxSize.x),
                             (std::min)(LONG(Pixels(minHeight, dpi)), limits.ptMaxSize.y)};
}

inline void OnDpiChanged(HWND hwnd, const RECT& suggested) {
    RECT work = WorkArea(MonitorFromRect(&suggested, MONITOR_DEFAULTTONEAREST));
    LONG width = (std::min)(suggested.right - suggested.left, work.right - work.left);
    LONG height = (std::min)(suggested.bottom - suggested.top, work.bottom - work.top);
    SetWindowPos(hwnd, nullptr, std::clamp(suggested.left, work.left, work.right - width),
                 std::clamp(suggested.top, work.top, work.bottom - height), width, height,
                 SWP_NOACTIVATE | SWP_NOZORDER);
}

inline void Shape(HWND hwnd, int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (IsZoomed(hwnd)) {
        SetWindowRgn(hwnd, nullptr, TRUE);
        return;
    }
    const int diameter = Pixels(36, GetDpiForWindow(hwnd));
    HRGN clip = CreateRoundRectRgn(0, 0, width + 1, height + 1, diameter, diameter);
    if (clip && !SetWindowRgn(hwnd, clip, TRUE)) DeleteObject(clip);
}
}
