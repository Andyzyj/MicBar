#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <strsafe.h>
#include "backdrop.h"
#include "monitor.h"
#include "strip.h"
#include "transparency.h"

namespace {
constexpr wchar_t WindowClass[] = L"MicBar.Overlay";
constexpr wchar_t MicButtonClass[] = L"MicBar.Microphone";
constexpr wchar_t InstanceMutex[] = L"Local\\MicBar.Overlay";
constexpr wchar_t Name[] = L"MicBar";
constexpr wchar_t Settings[] = L"Software\\MicBar\\Overlay";
constexpr wchar_t Startup[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t StartupValue[] = L"MicBar.Overlay";
constexpr wchar_t StartupArgument[] = L"--startup";
constexpr size_t StartupCommandSize = 261;
constexpr UINT TrayEvent = WM_APP + 2;
constexpr UINT ShowBar = WM_APP + 3;
constexpr int Hotkey = 1;
constexpr UINT CheckTimer = 1;
constexpr UINT FadeTimer = 2;
enum Command { Toggle = 100, Mute, Unmute, Reset, PassThrough, AutoRun, OpenSound, Exit, TransparencyBase };
struct TransparencyChoice {
    Transparency mode;
    const wchar_t* english;
    const wchar_t* chinese;
};
constexpr TransparencyChoice transparencyChoices[] = {
    {Transparency::Automatic, L"Auto (dim after 3 s of inactivity)", L"自动（空闲 3 秒后变淡）"},
    {Transparency::Opaque, L"0% (original glass)", L"0%（原始玻璃效果）"},
    {Transparency::Quarter, L"25%", L"25%"},
    {Transparency::Half, L"50%", L"50%"},
    {Transparency::ThreeQuarters, L"75%", L"75%"}
};

Monitor monitor;
Strip strip;
Backdrop backdrop;
HWND window;
HWND micButton;
NOTIFYICONDATAW tray = {};
HICON activeIcon, inactiveIcon;
UINT taskbarCreated;
bool enabled = true;
bool monitoring, hotkey, locked, suspended, passThrough;
using Part = Strip::Part;
Part pressed = Part::None;
Part hovered = Part::None;
bool menuOpen;
bool muteOnRelease;
EndpointId displayedEndpoint, pressedEndpoint;
Transparency transparency = Transparency::Opaque;
OverlayFade fade;
bool fadeTimerArmed;
POINT dragOffset;
Reading displayed;
MicUsage usage = MicUsage::Unknown;
wchar_t device[160];

const wchar_t* usageDescription(MicUsage value) {
    switch (value) {
        case MicUsage::InUse:
            return localized(L"Another app is using a microphone", L"其他应用正在使用麦克风");
        case MicUsage::Idle:
            return localized(L"No other microphone use detected", L"未检测到其他应用使用麦克风");
        default:
            return localized(L"Other microphone use unknown", L"无法判断其他应用是否在使用麦克风");
    }
}

bool startupCommand(wchar_t (&command)[StartupCommandSize]) {
    wchar_t path[StartupCommandSize];
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return length && length < ARRAYSIZE(path) &&
           SUCCEEDED(StringCchPrintfW(command, ARRAYSIZE(command), L"\"%s\" %s", path, StartupArgument));
}

bool startupEnabled() {
    wchar_t expected[StartupCommandSize], actual[StartupCommandSize];
    DWORD size = sizeof(actual);
    return startupCommand(expected) &&
           RegGetValueW(HKEY_CURRENT_USER, Startup, StartupValue, RRF_RT_REG_SZ, nullptr, actual, &size) == ERROR_SUCCESS &&
           CompareStringOrdinal(expected, -1, actual, -1, TRUE) == CSTR_EQUAL;
}

void toggleStartup() {
    LSTATUS result;
    if (startupEnabled()) {
        result = RegDeleteKeyValueW(HKEY_CURRENT_USER, Startup, StartupValue);
    } else {
        wchar_t command[StartupCommandSize];
        result = startupCommand(command)
            ? RegSetKeyValueW(HKEY_CURRENT_USER, Startup, StartupValue, REG_SZ, command,
                              static_cast<DWORD>((wcslen(command) + 1) * sizeof(wchar_t)))
            : ERROR_BAD_PATHNAME;
    }
    if (result != ERROR_SUCCESS) {
        MessageBoxW(window, localized(L"Could not change the startup setting.", L"无法更改开机自启设置。"),
                    Name, MB_ICONWARNING);
    }
}

void updateTray(bool add) {
    tray.hIcon = enabled ? activeIcon : inactiveIcon;
    const auto tooltip = enabled
        ? localized(L"%s · On\nClick to hide. Right-click for menu.%s", L"%s · 已开启\n单击关闭，右键打开菜单%s")
        : localized(L"%s · Off\nClick to show. Right-click for menu.%s", L"%s · 已关闭\n单击开启，右键打开菜单%s");
    StringCchPrintfW(tray.szTip, ARRAYSIZE(tray.szTip), tooltip, Name,
                     hotkey ? L"\nCtrl + Alt + Shift + M" : L"");
    Shell_NotifyIconW(add ? NIM_ADD : NIM_MODIFY, &tray);
}

void placeMicButton() {
    if (!micButton) return;
    if (!passThrough || !monitoring || !IsWindowVisible(window)) {
        ShowWindow(micButton, SW_HIDE);
        return;
    }
    const auto bounds = strip.micButton();
    POINT point{bounds.left, bounds.top};
    ClientToScreen(window, &point);
    SetWindowPos(micButton, HWND_TOPMOST, point.x, point.y, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void setPassThrough(bool on) {
    passThrough = on;
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    SetWindowLongPtrW(window, GWL_EXSTYLE, on ? style | WS_EX_TRANSPARENT : style & ~WS_EX_TRANSPARENT);
    hovered = Part::None;
    placeMicButton();
}

void savePosition() {
    RECT rect;
    GetWindowRect(window, &rect);
    const POINT point = {rect.left, rect.top};
    RegSetKeyValueW(HKEY_CURRENT_USER, Settings, L"Position", REG_BINARY, &point, sizeof(point));
}

void place(POINT point, const RECT& work) {
    const int w = strip.px(Strip::Width), h = strip.px(Strip::Height);
    if (point.x > work.right - w) point.x = work.right - w;
    if (point.y > work.bottom - h) point.y = work.bottom - h;
    if (point.x < work.left) point.x = work.left;
    if (point.y < work.top) point.y = work.top;
    SetWindowPos(window, HWND_TOPMOST, point.x, point.y, w, h, SWP_NOACTIVATE);
}

void position(bool reset) {
    POINT point = {};
    DWORD size = sizeof(point);
    const bool saved = !reset && RegGetValueW(HKEY_CURRENT_USER, Settings, L"Position", RRF_RT_REG_BINARY,
                                               nullptr, &point, &size) == ERROR_SUCCESS && size == sizeof(point);
    HMONITOR screen = saved ? MonitorFromPoint(point, MONITOR_DEFAULTTONULL) : nullptr;
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(screen ? screen : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &info);
    const RECT& work = info.rcWork;
    if (!screen) {
        point.x = (work.left + work.right - strip.px(Strip::Width)) / 2;
        point.y = work.top + strip.px(8);
    }
    place(point, work);
}

void cancelFadeTimer() {
    if (fadeTimerArmed) KillTimer(window, FadeTimer);
    fadeTimerArmed = false;
}

void refresh() {
    if (!monitoring) return;
    const auto value = monitor.snapshot();
    if (displayed.status != value.reading.status || usage != value.usage || wcscmp(device, value.device)) {
        StringCchCopyW(device, ARRAYSIZE(device), value.device);
        usage = value.usage;
        wchar_t title[256];
        StringCchPrintfW(title, ARRAYSIZE(title), L"%s · %s · %s · %s", Name, label(value.reading.status),
                         *device ? device : localized(L"System default input", L"系统默认输入"), usageDescription(usage));
        SetWindowTextW(window, title);
    }
    displayed = value.reading;
    displayedEndpoint = value.endpoint;
    const auto now = GetTickCount64();
    const BYTE alpha = fade.update(transparency, displayed.status, usage, hovered != Part::None, now);
    const auto deadline = fade.deadline(now);
    if (!deadline) cancelFadeTimer();
    else if (!fadeTimerArmed)
        fadeTimerArmed = SetTimer(window, FadeTimer, static_cast<UINT>(deadline - now), nullptr) != 0;
    strip.show(window, displayed, usage, hovered, alpha);
    backdrop.updateVisibilityForBarOpacity(window, alpha);
}

void restoreTopmost() {
    if (!monitoring || menuOpen || pressed != Part::None) return;
    RECT bounds;
    if (!GetWindowRect(window, &bounds)) return;
    for (HWND above = GetWindow(window, GW_HWNDPREV); above && above != window; above = GetWindow(above, GW_HWNDPREV)) {
        if (above == micButton || !IsWindowVisible(above) || IsIconic(above)) continue;
        RECT other, overlap;
        if (!GetWindowRect(above, &other) || !IntersectRect(&overlap, &bounds, &other)) continue;
        wchar_t type[32];
        if (GetClassNameW(above, type, ARRAYSIZE(type)) && wcscmp(type, L"#32768") == 0) return;
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER);
        return;
    }
}

void synchronize() {
    const bool run = enabled && !locked && !suspended;
    if (monitoring == run) return;
    monitoring = run;
    monitor.request(run ? Monitor::Mode::On : Monitor::Mode::Off);
    if (run) {
        position(false);
        refresh();
        ShowWindow(window, SW_SHOWNOACTIVATE);
        SetTimer(window, CheckTimer, 1000, nullptr);
    } else {
        KillTimer(window, CheckTimer);
        cancelFadeTimer();
        fade = {};
        ShowWindow(window, SW_HIDE);
        if (pressed != Part::None) ReleaseCapture();
        hovered = pressed = Part::None;
        SetWindowTextW(window, Name);
        displayed = {};
        displayedEndpoint.reset();
        pressedEndpoint.reset();
        usage = MicUsage::Unknown;
        *device = 0;
    }
}

void setEnabled(bool on) {
    enabled = on;
    synchronize();
    updateTray(false);
}

bool canChangeMute() {
    switch (displayed.status) {
        case Status::Active:
        case Status::Silent:
        case Status::Weak:
        case Status::Muted:
        case Status::ZeroVolume: return monitoring;
        default: return false;
    }
}

void changeMute(const EndpointId& target, bool muted) {
    if (!monitoring) return;
    HRESULT result = E_FAIL;
    if (target && target == displayedEndpoint && canChangeMute() &&
        SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        result = setDefaultMute(target.get(), muted);
        CoUninitialize();
    }
    if (FAILED(result)) {
        MessageBoxW(window, localized(L"Could not change the default microphone's mute setting. Check system sound settings.",
                                     L"未能更改默认麦克风的静音状态，请检查系统声音设置。"), Name, MB_ICONWARNING);
    }
}

void execute(UINT command, const EndpointId& target = {}) {
    if (command >= TransparencyBase && command < TransparencyBase + ARRAYSIZE(transparencyChoices)) {
        const auto choice = transparencyChoices[command - TransparencyBase].mode;
        if (transparency == choice) return;
        transparency = choice;
        refresh();
        const DWORD value = static_cast<DWORD>(choice);
        if (RegSetKeyValueW(HKEY_CURRENT_USER, Settings, L"TransparencyMode", REG_DWORD,
                            &value, sizeof(value)) != ERROR_SUCCESS) {
            MessageBoxW(window, localized(L"Could not save transparency.", L"无法保存透明度设置。"),
                        Name, MB_ICONWARNING);
        }
        return;
    }
    switch (command) {
        case Toggle: setEnabled(!enabled); break;
        case Mute: changeMute(target, true); break;
        case Unmute: changeMute(target, false); break;
        case Reset:
            position(true);
            savePosition();
            if (!enabled) setEnabled(true);
            break;
        case PassThrough: {
            setPassThrough(!passThrough);
            const DWORD value = passThrough;
            RegSetKeyValueW(HKEY_CURRENT_USER, Settings, L"PassThrough", REG_DWORD, &value, sizeof(value));
            refresh();
            break;
        }
        case AutoRun: toggleStartup(); break;
        case OpenSound: ShellExecuteW(window, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL); break;
        case Exit: DestroyWindow(window); break;
    }
}

void addTransparencyMenu(HMENU parent) {
    HMENU choices = CreatePopupMenu();
    if (!choices) return;
    UINT selected = 0;
    for (UINT i = 0; i < ARRAYSIZE(transparencyChoices); ++i) {
        const auto& item = transparencyChoices[i];
        if (item.mode == transparency) selected = TransparencyBase + i;
        AppendMenuW(choices, MF_STRING, TransparencyBase + i, localized(item.english, item.chinese));
        if (item.mode == Transparency::Automatic) AppendMenuW(choices, MF_SEPARATOR, 0, nullptr);
    }
    CheckMenuRadioItem(choices, TransparencyBase, TransparencyBase + ARRAYSIZE(transparencyChoices) - 1,
                       selected, MF_BYCOMMAND);
    if (!AppendMenuW(parent, MF_POPUP, reinterpret_cast<UINT_PTR>(choices), localized(L"Transparency", L"透明度")))
        DestroyMenu(choices);
}

void menu(POINT point) {
    const auto target = displayedEndpoint;
    HMENU popup = CreatePopupMenu();
    if (!popup) return;
    const auto toggle = enabled ? localized(L"Hide mic bar", L"关闭输入条")
                                : localized(L"Show mic bar", L"开启输入条");
    wchar_t title[220];
    StringCchPrintfW(title, ARRAYSIZE(title), localized(L"Default input  ·  %s", L"默认输入  ·  %s"),
                     *device ? device : label(displayed.status));
    if (monitoring) {
        AppendMenuW(popup, MF_GRAYED, 0, title);
        AppendMenuW(popup, MF_GRAYED, 0, usageDescription(usage));
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        const bool muted = displayed.status == Status::Muted;
        AppendMenuW(popup, canChangeMute() ? MF_STRING : MF_GRAYED, muted ? Unmute : Mute,
                    muted ? localized(L"Unmute default microphone", L"取消默认麦克风静音")
                          : localized(L"Mute default microphone", L"将默认麦克风静音"));
    }
    StringCchPrintfW(title, ARRAYSIZE(title), L"%s%s", toggle, hotkey ? L"\tCtrl+Alt+Shift+M" : L"");
    AppendMenuW(popup, MF_STRING, Toggle, title);
    addTransparencyMenu(popup);
    AppendMenuW(popup, passThrough ? MF_CHECKED : 0, PassThrough,
                localized(L"Click-through except mic button", L"鼠标穿透（麦克风按钮除外）"));
    AppendMenuW(popup, MF_STRING, Reset, localized(L"Move to top of primary screen", L"移回主屏顶部"));
    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup, startupEnabled() ? MF_CHECKED : 0, AutoRun, localized(L"Start at sign-in", L"开机自启"));
    AppendMenuW(popup, MF_STRING, OpenSound, localized(L"System sound settings…", L"系统声音设置…"));
    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup, MF_STRING, Exit, localized(L"Exit", L"退出程序"));
    SetForegroundWindow(window);
    menuOpen = true;
    const UINT selected = static_cast<UINT>(
        TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window, nullptr));
    menuOpen = false;
    DestroyMenu(popup);
    PostMessageW(window, WM_NULL, 0, 0);
    execute(selected, target);
}

Part partAt(HWND hwnd, LPARAM mouse) {
    POINT point{GET_X_LPARAM(mouse), GET_Y_LPARAM(mouse)};
    if (hwnd == micButton) MapWindowPoints(hwnd, window, &point, 1);
    return strip.partAt(point);
}

void moveBar() {
    POINT point;
    GetCursorPos(&point);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &info);
    place({point.x - dragOffset.x, point.y - dragOffset.y}, info.rcWork);
}

LRESULT CALLBACK pointerEvents(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_LBUTTONDOWN:
            pressed = partAt(hwnd, l);
            pressedEndpoint = pressed == Part::Microphone && canChangeMute() ? displayedEndpoint : nullptr;
            muteOnRelease = displayed.status != Status::Muted;
            dragOffset = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            SetCapture(hwnd);
            return 0;
        case WM_MOUSEMOVE: {
            if (pressed == Part::Body) {
                moveBar();
                return 0;
            }
            if (hovered == Part::None) {
                TRACKMOUSEEVENT event = {sizeof(event), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&event);
            }
            const auto hover = partAt(hwnd, l);
            if (hovered != hover) {
                hovered = hover;
                refresh();
            }
            SetCursor(LoadCursorW(nullptr, hover == Part::Body ? IDC_SIZEALL : IDC_HAND));
            return 0;
        }
        case WM_MOUSELEAVE:
            hovered = Part::None;
            refresh();
            return 0;
        case WM_LBUTTONUP: {
            const auto action = pressed == partAt(hwnd, l) ? pressed : Part::None;
            const auto target = pressedEndpoint;
            if (pressed == Part::Body) savePosition();
            ReleaseCapture();
            if (action == Part::Close) setEnabled(false);
            if (action == Part::Microphone) changeMute(target, muteOnRelease);
            return 0;
        }
        case WM_CAPTURECHANGED:
            pressed = Part::None;
            pressedEndpoint.reset();
            return 0;
        case WM_RBUTTONUP: {
            POINT point;
            GetCursorPos(&point);
            menu(point);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, message, w, l);
}

LRESULT CALLBACK dispatch(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
        case WM_WINDOWPOSCHANGED: {
            const auto flags = reinterpret_cast<const WINDOWPOS*>(l)->flags;
            constexpr UINT unchanged = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER;
            if (window && ((flags & unchanged) != unchanged || (flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)))) {
                placeMicButton();
                backdrop.place(window);
            }
            break;
        }
        case WM_HOTKEY: if (w == Hotkey) execute(Toggle); return 0;
        case TrayEvent:
            if (l == WM_LBUTTONUP) execute(Toggle);
            if (l == WM_RBUTTONUP) {
                POINT point;
                GetCursorPos(&point);
                menu(point);
            }
            return 0;
        case ShowBar:
            if (!enabled) setEnabled(true);
            else position(false);
            return 0;
        case WM_TIMER:
            if (w == FadeTimer) cancelFadeTimer();
            else if (w == CheckTimer) restoreTopmost();
            refresh();
            return 0;
        case Monitor::Changed: refresh(); return 0;
        case WM_DPICHANGED: {
            const RECT& rect = *reinterpret_cast<const RECT*>(l);
            if (strip.resize(HIWORD(w))) {
                SetWindowPos(hwnd, HWND_TOPMOST, rect.left, rect.top, strip.px(Strip::Width), strip.px(Strip::Height), SWP_NOACTIVATE);
                refresh();
            }
            return 0;
        }
        case WM_DWMCOMPOSITIONCHANGED:
            backdrop.configure();
            backdrop.place(window);
            break;
        case WM_SETTINGCHANGE:
            if (w == SPI_SETHIGHCONTRAST || (l && lstrcmpW(reinterpret_cast<LPCWSTR>(l), L"ImmersiveColorSet") == 0)) {
                backdrop.configure();
                backdrop.place(window);
            }
            if (w != SPI_SETWORKAREA) break;
            [[fallthrough]];
        case WM_DISPLAYCHANGE:
            if (monitoring && pressed != Part::Body) position(false);
            break;
        case WM_WTSSESSION_CHANGE:
            if (w == WTS_SESSION_LOCK || w == WTS_SESSION_UNLOCK) {
                locked = w == WTS_SESSION_LOCK;
                synchronize();
            }
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND || w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) {
                suspended = w == PBT_APMSUSPEND;
                synchronize();
            }
            return TRUE;
        case WM_CLOSE: DestroyWindow(hwnd); return 0;
        case WM_DESTROY:
            backdrop.close();
            Shell_NotifyIconW(NIM_DELETE, &tray);
            if (hotkey) UnregisterHotKey(hwnd, Hotkey);
            WTSUnRegisterSessionNotification(hwnd);
            PostQuitMessage(0);
            return 0;
        default:
            if (taskbarCreated && message == taskbarCreated) updateTray(true);
    }
    return pointerEvents(hwnd, message, w, l);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR arguments, int) {
    HANDLE mutex = CreateMutexW(nullptr, FALSE, InstanceMutex);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        const auto existing = FindWindowW(WindowClass, nullptr);
        if (existing && wcscmp(arguments, StartupArgument) != 0) PostMessageW(existing, ShowBar, 0, 0);
        if (mutex) CloseHandle(mutex);
        return existing ? 0 : 1;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = dispatch;
    wc.hInstance = instance;
    wc.lpszClassName = WindowClass;
    if (!RegisterClassW(&wc)) return 1;
    window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                             WindowClass, Name, WS_POPUP, 0, 0, Strip::Width, Strip::Height,
                             nullptr, nullptr, instance, nullptr);
    if (!window || !strip.resize(GetDpiForWindow(window)) || !monitor.start(window)) return 1;
    backdrop.configure();
    wc.lpszClassName = MicButtonClass;
    wc.lpfnWndProc = pointerEvents;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    if (RegisterClassW(&wc)) {
        micButton = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE, MicButtonClass,
                                    localized(L"Toggle default microphone mute", L"切换默认麦克风静音"),
                                    WS_POPUP, 0, 0, 0, 0, window, nullptr, instance, nullptr);
        if (micButton) SetLayeredWindowAttributes(micButton, 0, 1, LWA_ALPHA);
    }
    DWORD pass = 0, size = sizeof(pass);
    RegGetValueW(HKEY_CURRENT_USER, Settings, L"PassThrough", RRF_RT_REG_DWORD, nullptr, &pass, &size);
    setPassThrough(pass != 0);
    DWORD saved = 0;
    size = sizeof(saved);
    if (RegGetValueW(HKEY_CURRENT_USER, Settings, L"TransparencyMode", RRF_RT_REG_DWORD,
                     nullptr, &saved, &size) == ERROR_SUCCESS && size == sizeof(saved))
        transparency = savedTransparency(saved);
    WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION);
    hotkey = RegisterHotKey(window, Hotkey, MOD_NOREPEAT | MOD_CONTROL | MOD_ALT | MOD_SHIFT, 'M') != FALSE;
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    const int iconSize = GetSystemMetrics(SM_CXSMICON);
    activeIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, iconSize, iconSize, LR_SHARED));
    inactiveIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(2), IMAGE_ICON, iconSize, iconSize, LR_SHARED));
    tray.cbSize = sizeof(tray);
    tray.hWnd = window;
    tray.uID = 1;
    tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray.uCallbackMessage = TrayEvent;
    updateTray(true);
    synchronize();
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    monitor.stop();
    strip.release();
    CloseHandle(mutex);
    return 0;
}
