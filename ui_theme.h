#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include "ui_window.h"
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")

// 安装器不依赖 WebView2，使用与设置面板相同的颜色、字号和圆角。
constexpr COLORREF kBg = RGB(245,246,241), kWhite = RGB(255,255,255);
constexpr COLORREF kText = RGB(26,52,45), kMuted = RGB(82,104,96);
constexpr COLORREF kGreen = RGB(17,97,79), kField = RGB(247,249,246);
constexpr COLORREF kBorder = RGB(219,227,219);

struct Theme {
    HBRUSH bgBrush = CreateSolidBrush(kBg), editBrush = CreateSolidBrush(kField);
    HFONT font{}, note{}, heading{}, title{}, brand{};
    UINT dpi{};
    bool compact{};

    int Scale(int dip) const { return UiWindow::Pixels(dip,dpi); }

    HFONT Font(int size, int weight = FW_NORMAL, const wchar_t* face = L"Microsoft YaHei UI") const {
        return CreateFontW(-Scale(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,face);
    }
    void ClearFonts() {
        for (auto handle : {font,note,heading,title,brand}) if (handle) DeleteObject(handle);
    }
    bool Resize(UINT current, bool compactMode) {
        if (current == dpi && compactMode == compact) return false;
        ClearFonts();
        dpi = current;
        compact = compactMode;
        font = Font(compactMode ? 13 : 14);
        note = Font(compactMode ? 12 : 13);
        heading = Font(compactMode ? 16 : 18, FW_SEMIBOLD);
        title = Font(compactMode ? 18 : 23, FW_SEMIBOLD);
        brand = Font(compactMode ? 17 : 19, FW_BOLD, L"Segoe UI");
        return true;
    }
    ~Theme() {
        ClearFonts();
        DeleteObject(bgBrush);
        DeleteObject(editBrush);
    }
};

inline Gdiplus::Color Ink(COLORREF rgb) {
    return Gdiplus::Color(GetRValue(rgb),GetGValue(rgb),GetBValue(rgb));
}

inline void RoundPath(Gdiplus::GraphicsPath& path, RECT r, int radius) {
    const int d = (std::min)({radius * 2, int(r.right-r.left)-1, int(r.bottom-r.top)-1});
    path.AddArc(int(r.left),int(r.top),d,d,180,90);
    path.AddArc(int(r.right)-1-d,int(r.top),d,d,270,90);
    path.AddArc(int(r.right)-1-d,int(r.bottom)-1-d,d,d,0,90);
    path.AddArc(int(r.left),int(r.bottom)-1-d,d,d,90,90);
    path.CloseFigure();
}

inline void Surface(Gdiplus::Graphics& g, RECT r, int radius, COLORREF fill, COLORREF border = CLR_INVALID) {
    Gdiplus::GraphicsPath path;
    RoundPath(path,r,radius);
    Gdiplus::SolidBrush brush(Ink(fill));
    g.FillPath(&brush,&path);
    if (border != CLR_INVALID) {
        Gdiplus::Pen stroke(Ink(border));
        g.DrawPath(&stroke,&path);
    }
}

inline void Caption(HDC dc, const wchar_t* value, RECT r, HFONT font, COLORREF ink, UINT align=DT_LEFT) {
    const int saved = SaveDC(dc);
    SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,ink);
    DrawTextW(dc,value,-1,&r,align|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
    RestoreDC(dc,saved);
}
