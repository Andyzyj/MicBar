#pragma once

#include "meter.h"
#include <vector>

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
    enum class Part { None, Body, Microphone, Close };
    RECT micButton() const { return {px(5), px(3), px(34), px(31)}; }

    Part partAt(POINT p) const {
        if (p.x < 0 || p.y < 0 || p.x >= width || p.y >= height) return Part::None;
        if (p.x >= px(219)) return Part::Close;
        const auto mic = micButton();
        return PtInRect(&mic, p) ? Part::Microphone : Part::Body;
    }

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
        SetTextColor(dc, RGB(255, 255, 255));
        drawGlass();
        filled = -1;
        return true;
    }

    void release() {
        if (dc) DeleteDC(dc);
        if (bitmap) DeleteObject(bitmap);
        dc = nullptr;
        bitmap = nullptr;
    }

    void show(HWND window, Reading next, MicUsage usage, Part hover, BYTE opacity) {
        if (!dc) return;
        const bool showDot = usage == MicUsage::InUse;
        if (filled < 0 || status != next.status || hovered != hover || dotVisible != showDot) {
            status = next.status;
            hovered = hover;
            dotVisible = showDot;
            drawBase();
            filled = -1;
        } else if (next.bars == filled && opacity == alpha) {
            return;
        }

        for (int i = 0; i < Meter::Segments; ++i) {
            if (filled >= 0 && (i < filled) == (i < next.bars)) continue;
            const int x = 84 + i * 6;
            const DWORD color = i >= next.bars ? 0x34475f : status == Status::Weak ? 0x358f8a : segmentColor(i);
            box(x, 11, x + 4, 23, 2, color, i >= next.bars ? .22f : 1);
        }
        filled = next.bars;
        POINT source = {};
        SIZE size = {width, height};
        alpha = opacity;
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(window, nullptr, nullptr, &size, dc, &source, 0, &blend, ULW_ALPHA)) filled = -1;
    }

private:
    static DWORD accent(Status state) {
        switch (state) {
            case Status::Active: return 0x19232f;
            case Status::Connecting:
            case Status::Silent:
            case Status::Weak: return 0x435264;
            default: return 0xba3045;
        }
    }

    static DWORD segmentColor(int i) {
        if (i == Meter::Segments - 1) return 0xd63842;
        if (i >= Meter::Segments - 3) return 0xbf8300;
        return 0x00897d;
    }

    static DWORD mix(DWORD first, DWORD second, DWORD weight) {
        const DWORD rb = ((first & 0xff00ff) * weight + (second & 0xff00ff) * (256 - weight)) >> 8;
        const DWORD ag = ((first >> 8 & 0xff00ff) * weight + (second >> 8 & 0xff00ff) * (256 - weight));
        return (rb & 0xff00ff) | (ag & 0xff00ff00);
    }

    void drawGlass() {
        glass.resize(static_cast<size_t>(width) * height);
        const float radius = height * 0.5f;
        const float scale = dpi / 96.0f;
        for (int y = 0; y < height; ++y) {
            const float dy = y + 0.5f - radius;
            const auto row = static_cast<DWORD>(y * 256 / (height - 1));
            const DWORD tint = mix(0xffe1edfc, 0xffffffff, row);
            const DWORD frosted = mix(tint, 0, 182 + static_cast<DWORD>(fabsf(dy) / radius * 31));
            for (int x = 0; x < width; ++x) {
                const float dx = fmaxf(0, radius - fminf(x + 0.5f, width - x - 0.5f));
                const float inset = radius - sqrtf(dx * dx + dy * dy);
                const float edge = fmaxf(0, 1 - inset / (5 * scale));
                const DWORD shine = mix(0xffffffff, frosted, static_cast<DWORD>(edge * edge * 128));
                const DWORD rim = mix(0xe0c2ccdd, 0xffffffff, row);
                const DWORD pixel = mix(rim, shine, coverage(0.5f + 0.85f * scale - inset));
                glass[y * width + x] = mix(pixel, 0, coverage(inset + 0.5f));
            }
        }
    }

    static DWORD coverage(float value) {
        return static_cast<DWORD>(fminf(1, fmaxf(0, value)) * 256);
    }

    static DWORD blend(DWORD ink, DWORD base, float amount) {
        return mix(0xff000000 | ink, base, coverage(amount));
    }

    void box(int left, int top, int right, int bottom, float radius, DWORD color, float opacity = 1) {
        const int x1 = px(left), y1 = px(top), x2 = px(right), y2 = px(bottom);
        const float r = radius * static_cast<float>(dpi) / 96;
        for (int y = y1; y < y2; ++y) {
            const float dy = fmaxf(0, r - fminf(y - y1 + 0.5f, y2 - y - 0.5f));
            for (int x = x1; x < x2; ++x) {
                const float dx = fmaxf(0, r - fminf(x - x1 + 0.5f, x2 - x - 0.5f));
                const int index = y * width + x;
                const float fill = fminf(1, r + 0.5f - sqrtf(dx * dx + dy * dy));
                pixels[index] = blend(color, glass[index], opacity * fill);
            }
        }
    }

    void drawMicrophone(DWORD ink) {
        const float scale = dpi / 96.0f;
        const bool hover = hovered == Part::Microphone;
        if (hover) box(6, 4, 32, 30, 13, 0xffffff, .7f);
        box(16, 8, 22, 20, 3, ink);
        for (int y = px(5); y < px(27); ++y) {
            const float dy = (y + 0.5f) / scale - 17;
            for (int x = px(10); x < px(35); ++x) {
                const float dx = (x + 0.5f) / scale - 19;
                const int index = y * width + x;
                DWORD& p = pixels[index];
                const float bowl = dy < 0 ? hypotf(fabsf(dx) - 5.5f, dy) : fabsf(hypotf(dx, dy) - 5.5f);
                const float stem = hypotf(dx, fmaxf(0, fabsf(dy - 7) - 1.5f));
                p = blend(ink, p, 0.5f + (0.8f - fminf(bowl, stem)) * scale);
                if (status == Status::Muted) {
                    const float slash = hypotf(dx - dy, fmaxf(0, fabsf(dx + dy) - 13)) * 0.707107f;
                    const DWORD surface = hover ? 0xffffffff : glass[index];
                    p = mix(surface, p, coverage(0.5f + (2.1f - slash) * scale));
                    p = blend(ink, p, 0.5f + (0.85f - slash) * scale);
                }
                if (dotVisible) {
                    const float distance = hypotf(dx - 11, dy + 7);
                    p = blend(0xffffff, p, 0.5f + (4.5f - distance) * scale);
                    p = blend(0xff9500, p, 0.5f + (3.5f - distance) * scale);
                }
            }
        }
    }

    void drawLabel(DWORD ink) {
        const auto* face = localized(L"Segoe UI", L"Microsoft YaHei UI");
        HFONT font = CreateFontW(-px(12), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
        const auto previous = SelectObject(dc, font);
        RECT rect = {px(35), px(6), px(81), px(28)};
        FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        DrawTextW(dc, label(status), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(font);
        GdiFlush();
        for (int y = rect.top; y < rect.bottom; ++y) {
            for (int x = rect.left; x < rect.right; ++x) {
                const int i = y * width + x;
                pixels[i] = blend(ink, glass[i], (pixels[i] & 255) / 255.0f);
            }
        }
    }

    void drawBase() {
        CopyMemory(pixels, glass.data(), glass.size() * sizeof(DWORD));
        const DWORD color = accent(status);
        drawMicrophone(color);
        drawLabel(color);
        box(220, 6, 242, 28, 11, 0xffffff, hovered == Part::Close ? .95f : .55f);
        const float scale = dpi / 96.0f;
        for (int y = px(11); y < px(23); ++y) {
            for (int x = px(225); x < px(237); ++x) {
                const float dx = fabsf((x + 0.5f) / scale - 231);
                const float dy = fabsf((y + 0.5f) / scale - 17);
                const float cross = hypotf(dx - dy, fmaxf(0, dx + dy - 7)) * 0.707107f;
                DWORD& p = pixels[y * width + x];
                p = blend(0x435264, p, 0.5f + (0.8f - cross) * scale);
            }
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
    std::vector<DWORD> glass;
    Part hovered = Part::None;
    bool dotVisible = false;
    Status status = Status::Connecting;
};
