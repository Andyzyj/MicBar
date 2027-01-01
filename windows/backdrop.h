#pragma once

#include <windows.h>

class Backdrop {
public:
    void configure() {
        close();
        HIGHCONTRASTW contrast = {sizeof(contrast)};
        if (GetSystemMetrics(SM_REMOTESESSION) ||
            (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
             (contrast.dwFlags & HCF_HIGHCONTRASTON))) return;
        DWORD enabled = 1, bytes = sizeof(enabled);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &enabled, &bytes);
        if (!enabled) return;

        struct Accent { int state; DWORD flags, tint; int animation; };
        struct Attribute { int id; void* value; SIZE_T size; };
        using SetAttribute = BOOL(WINAPI*)(HWND, Attribute*);
        const auto address = GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
        if (!address) return;
        const auto apply = reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(address));
        constexpr int AccentPolicy = 19, BlurBehind = 3;
        Accent blur{BlurBehind, 0, 0, 0};
        Attribute attribute{AccentPolicy, &blur, sizeof(blur)};
        layer = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
                                L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (layer && !apply(layer, &attribute)) close();
    }

    void close() {
        if (layer) DestroyWindow(layer);
        layer = nullptr;
        size = {};
    }

    void updateVisibilityForBarOpacity(HWND bar, BYTE alpha) {
        const bool next = alpha >= 128;
        if (next == visible) return;
        visible = next;
        place(bar);
    }

    void place(HWND bar) {
        if (!layer) return;
        if (!visible || !IsWindowVisible(bar)) {
            ShowWindow(layer, SW_HIDE);
            return;
        }
        RECT bounds;
        if (!GetWindowRect(bar, &bounds)) return;
        const int height = bounds.bottom - bounds.top;
        const int inset = (height + 1) / 2;
        const SIZE next{bounds.right - bounds.left - inset * 2, height - 2};
        if ((size.cx != next.cx || size.cy != next.cy) && !resize(next)) {
            close();
            return;
        }
        SetWindowPos(layer, bar, bounds.left + inset, bounds.top + 1, 0, 0,
                     SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOACTIVATE);
    }

private:
    bool resize(SIZE next) {
        if (next.cx <= 0 || next.cy <= 0) return false;
        HDC dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = next.cx;
        info.bmiHeader.biHeight = -next.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* pixels = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        BOOL updated = FALSE;
        if (bitmap) {
            ZeroMemory(pixels, static_cast<size_t>(next.cx) * next.cy * sizeof(DWORD));
            const auto previous = SelectObject(dc, bitmap);
            POINT origin = {};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            updated = UpdateLayeredWindow(layer, nullptr, nullptr, &next, dc, &origin, 0, &blend, ULW_ALPHA);
            SelectObject(dc, previous);
            DeleteObject(bitmap);
        }
        DeleteDC(dc);
        if (updated) size = next;
        return updated != FALSE;
    }

    HWND layer = nullptr;
    SIZE size{};
    bool visible = true;
};
