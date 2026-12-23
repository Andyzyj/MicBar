#pragma once

#include "meter.h"

inline const wchar_t* localized(const wchar_t* english, const wchar_t* chinese) {
    static const bool useChinese = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
    return useChinese ? chinese : english;
}

inline const wchar_t* label(Status status) {
    switch (status) {
        case Status::Connecting: return localized(L"Waiting", L"连接中");
        case Status::Silent: return localized(L"Idle", L"无输入");
        case Status::Weak: return localized(L"Low", L"音量低");
        case Status::Active: return localized(L"Live", L"有输入");
        case Status::Muted: return localized(L"Muted", L"已静音");
        case Status::ZeroVolume: return localized(L"Level 0", L"音量 0");
        case Status::Missing: return localized(L"No mic", L"未连接");
        case Status::Denied: return localized(L"Denied", L"无权限");
        case Status::Busy: return localized(L"Busy", L"被占用");
        case Status::Unavailable: return localized(L"Offline", L"不可用");
    }
    return L"";
}

class Strip {
public:
    static constexpr int Width = 248;
    static constexpr int Height = 34;
    static constexpr int CloseStart = 221;

    int px(int size) const { return MulDiv(size, static_cast<int>(dpi), 96); }

    bool resize(UINT newDpi) {
        if (dc && newDpi == dpi) return true;
        release();
        dpi = newDpi;
        width = px(Width);
        height = px(Height);
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
        if (!dc || !bitmap) {
            release();
            return false;
        }
        SelectObject(dc, bitmap);
        SetBkMode(dc, TRANSPARENT);
        filled = -1;
        return true;
    }

    void release() {
        if (dc) DeleteDC(dc);
        if (bitmap) DeleteObject(bitmap);
        dc = nullptr;
        bitmap = nullptr;
    }

    void show(HWND window, Reading next, bool hovering, BYTE opacity) {
        if (!dc) return;
        if (filled < 0 || status != next.status || overClose != hovering) {
            status = next.status;
            overClose = hovering;
            drawBase();
            filled = -1;
        } else if (next.bars == filled && opacity == alpha) {
            return;
        }

        for (int i = 0; i < Meter::Segments; ++i) {
            if (filled >= 0 && (i < filled) == (i < next.bars)) continue;
            const int x = 82 + i * 6;
            const DWORD color = i >= next.bars ? 0x39434f : status == Status::Weak ? 0xffc267 : segmentColor(i);
            box(x, 11, x + 4, 23, 1.5f, color, Background);
        }
        filled = next.bars;
        POINT source = {};
        SIZE size = {width, height};
        alpha = opacity;
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(window, nullptr, nullptr, &size, dc, &source, 0, &blend, ULW_ALPHA)) filled = -1;
    }

private:
    static constexpr DWORD Background = 0x171d26;

    static DWORD accent(Status state) {
        switch (state) {
            case Status::Active: return 0x53ebc0;
            case Status::Connecting: return 0xb8c4d3;
            case Status::Silent:
            case Status::Weak: return 0xffc267;
            default: return 0xff747c;
        }
    }

    static DWORD segmentColor(int i) {
        if (i >= 21) return 0xff767b;
        if (i >= 19) return 0xffc35c;
        if (i >= 16) return 0xaff17a;
        return 0x53ebc0;
    }

    static DWORD mix(DWORD first, DWORD second, DWORD weight) {
        const DWORD rb = ((first & 0xff00ff) * weight + (second & 0xff00ff) * (256 - weight)) >> 8;
        const DWORD ag = ((first >> 8 & 0xff00ff) * weight + (second >> 8 & 0xff00ff) * (256 - weight));
        return (rb & 0xff00ff) | (ag & 0xff00ff00);
    }

    void box(int left, int top, int right, int bottom, float radius, DWORD color, DWORD under) {
        const int x1 = px(left), y1 = px(top), x2 = px(right), y2 = px(bottom);
        const float r = radius * static_cast<float>(dpi) / 96;
        for (int y = y1; y < y2; ++y) {
            const float dy = fmaxf(0, r - fminf(static_cast<float>(y - y1) + 0.5f, static_cast<float>(y2 - y) - 0.5f));
            for (int x = x1; x < x2; ++x) {
                const float dx = fmaxf(0, r - fminf(static_cast<float>(x - x1) + 0.5f, static_cast<float>(x2 - x) - 0.5f));
                DWORD& p = pixels[y * width + x];
                const DWORD base = under ? 0xff000000 | under : p;
                const float cover = r + 0.5f - sqrtf(dx * dx + dy * dy);
                if (cover >= 1) p = 0xff000000 | color;
                else if (cover <= 0) p = base;
                else p = mix(0xff000000 | color, base, static_cast<DWORD>(cover * 256));
            }
        }
    }

    void text(const wchar_t* value, const wchar_t* face, int size, int weight, int left, int right, DWORD color) {
        HFONT font = CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
        const auto previous = SelectObject(dc, font);
        SetTextColor(dc, RGB(color >> 16, color >> 8, color));
        RECT rect = {px(left), px(6), px(right), px(28)};
        DrawTextW(dc, value, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(font);
    }

    void drawBase() {
        ZeroMemory(pixels, static_cast<size_t>(width) * height * sizeof(DWORD));
        box(0, 0, Width, Height, 16, 0x47515f, 0);
        box(1, 1, Width - 1, Height - 1, 15, Background, 0);
        if (overClose) box(224, 7, 244, 27, 10, 0x3f4956, 0);
        const DWORD color = accent(status);
        text(L"\uE720", L"Segoe MDL2 Assets", 16, FW_NORMAL, 9, 29, color);
        text(label(status), localized(L"Segoe UI", L"Microsoft YaHei UI"), 13, FW_MEDIUM, 29, 75, color);
        text(L"\uE8BB", L"Segoe MDL2 Assets", 10, FW_NORMAL, 225, 243, overClose ? 0xffffff : 0xb0baca);
        GdiFlush();
        for (int y = px(6); y < px(28); ++y) {
            for (int x = px(9); x < px(243); ++x) pixels[y * width + x] |= 0xff000000;
        }
    }

    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    DWORD* pixels = nullptr;
    UINT dpi = 96;
    int width = 0;
    int height = 0;
    int filled = -1;
    BYTE alpha = 255;
    bool overClose = false;
    Status status = Status::Connecting;
};
