#include "displays.h"
#include "shell/games.h"
#include "shell/task_model.h"
#include "win32_path.h"

#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <array>

namespace atrium {

namespace {

std::wstring LowerExeStem(std::wstring_view exePathOrStem)
{
    if (exePathOrStem.empty())
        return {};
    const size_t slash = exePathOrStem.find_last_of(L"\\/");
    std::wstring stem(slash == std::wstring_view::npos ? exePathOrStem : exePathOrStem.substr(slash + 1));
    if (stem.empty())
        return {};
    CharLowerBuffW(stem.data(), static_cast<DWORD>(stem.size()));
    if (stem.ends_with(L".exe"))
        stem.resize(stem.size() - 4);
    return stem;
}

bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b)
{
    return std::ranges::equal(a, b, [](wchar_t ca, wchar_t cb) {
        const wchar_t la = (ca >= L'A' && ca <= L'Z') ? wchar_t(ca + (L'a' - L'A')) : ca;
        const wchar_t lb = (cb >= L'A' && cb <= L'Z') ? wchar_t(cb + (L'a' - L'A')) : cb;
        return la == lb;
    });
}

std::wstring WindowExePath(HWND w)
{
    DWORD pid = 0;
    if (!w || !GetWindowThreadProcessId(w, &pid) || pid == 0)
        return {};
    return BestEffortProcessImagePath(pid);
}

bool IsRemoteDesktopConnectionBarWindow(HWND w)
{
    if (!w)
        return false;
    wchar_t cls[64] = {};
    return GetClassNameW(w, cls, 64) > 0 && IsRemoteDesktopConnectionBarClass(cls);
}

bool IsRemoteDesktopWindow(HWND w)
{
    if (!w)
        return false;
    wchar_t cls[64] = {};
    if (GetClassNameW(w, cls, 64) > 0 && IsRemoteDesktopClass(cls))
        return true;
    return IsRemoteDesktopExe(WindowExePath(w));
}

bool IsDesktopShellWindow(HWND w)
{
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    return !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW");
}

bool FillsMonitor(HWND window, HMONITOR monitor)
{
    MONITORINFO mi{sizeof(mi)};
    RECT r{};
    if (!window || !monitor || !GetMonitorInfoW(monitor, &mi) || !GetWindowRect(window, &r))
        return false;
    RECT ext = r;
    DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &ext, sizeof(ext));
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    return IsFullscreenWindowBounds(r, ext, mi.rcMonitor, mi.rcWork, style, IsZoomed(window) != FALSE);
}

bool IsExclusiveD3dOnMonitor(HMONITOR monitor)
{
    QUERY_USER_NOTIFICATION_STATE state{};
    if (SHQueryUserNotificationState(&state) != S_OK || state != QUNS_RUNNING_D3D_FULL_SCREEN)
        return false;
    HWND fg = GetForegroundWindow();
    if (!fg)
        return true;
    HWND root = GetAncestor(fg, GA_ROOT);
    return root && MonitorFromWindow(root, MONITOR_DEFAULTTONULL) == monitor;
}

bool IsDesktopHostForMonitor(HWND w, HWND desktopFgRoot, HMONITOR monitor, const RECT* monitorRect)
{
    if (!IsDesktopShellWindow(w))
        return false;
    wchar_t cls[32] = {};
    GetClassNameW(w, cls, 32);
    const bool host = w == desktopFgRoot || wcscmp(cls, L"Progman") == 0 || FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
    if (!host)
        return false;
    RECT wr{}, overlap{};
    return monitorRect ? (GetWindowRect(w, &wr) && IntersectRect(&overlap, &wr, monitorRect) != FALSE) : MonitorFromWindow(w, MONITOR_DEFAULTTONULL) == monitor;
}

bool IsVisibleForegroundCandidate(HWND root, HMONITOR monitor)
{
    if (IsRemoteDesktopConnectionBarWindow(root))
        return false;
    const LONG_PTR ex = GetWindowLongPtrW(root, GWL_EXSTYLE);
    const bool hiddenStyle = !(ex & WS_EX_APPWINDOW) && (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE));
    return IsWindowVisible(root) && !IsIconic(root) && !hiddenStyle && !IsClickThroughLayered(ex) && !IsCloakedWindow(root) &&
           (MonitorFromWindow(root, MONITOR_DEFAULTTONULL) == monitor || FillsMonitor(root, monitor));
}

HWND ResolveForegroundAppRoot(HMONITOR monitor, HWND& desktopFgRoot, bool& shellChromeForeground)
{
    HWND fg = GetForegroundWindow();
    HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
    if (!root)
        return nullptr;
    // #370-3a: Check shell chrome BEFORE clearing WS_EX_TOOLWINDOW so WorkerW during Show Desktop
    // does not slip through to the top-window fallback scan.
    if (IsShellChromeWindow(root)) {
        if (!IsDesktopShellWindow(root)) {
            if (MonitorFromWindow(root, MONITOR_DEFAULTTONULL) == monitor)
                shellChromeForeground = true;
        } else {
            // Focusing the bare desktop on one monitor leaves higher Z-order windows on another
            // monitor above Progman/WorkerW, so scan this monitor down to its desktop host.
            desktopFgRoot = root;
        }
        return nullptr;
    }
    if (IsRemoteDesktopConnectionBarWindow(root)) {
        // #394: Moving the pointer to the top edge activates mstsc's floating BBarWindowClass;
        // keep resolving to its owning TscShellContainerClass so MenuBar stays stepped aside.
        HWND owner = GetAncestor(root, GA_ROOTOWNER);
        return (owner && owner != root && IsVisibleForegroundCandidate(owner, monitor)) ? owner : nullptr;
    }
    return IsVisibleForegroundCandidate(root, monitor) ? root : nullptr;
}

HWND FrontAppWindowOnMonitor(HMONITOR monitor, bool& shellChromeForeground)
{
    shellChromeForeground = false;
    HWND desktopFgRoot = nullptr;
    if (HWND root = ResolveForegroundAppRoot(monitor, desktopFgRoot, shellChromeForeground); root || shellChromeForeground)
        return root;
    MONITORINFO mi{sizeof(mi)};
    const RECT* monRect = GetMonitorInfoW(monitor, &mi) ? &mi.rcMonitor : nullptr;
    const DWORD selfPid = GetCurrentProcessId();
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!IsWindowVisible(w) || IsIconic(w))
            continue;
        const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (IsClickThroughLayered(ex) || IsCloakedWindow(w) || IsRemoteDesktopConnectionBarWindow(w))
            continue;
        if (IsShellChromeWindow(w)) {
            if (IsDesktopHostForMonitor(w, desktopFgRoot, monitor, monRect)) {
                if (desktopFgRoot != nullptr)
                    shellChromeForeground = true;
                break;
            }
            continue;
        }
        DWORD owner = 0;
        GetWindowThreadProcessId(w, &owner);
        const bool nonAppOwned = GetWindow(w, GW_OWNER) != nullptr && !(ex & WS_EX_APPWINDOW);
        const bool nonAppTool = !(ex & WS_EX_APPWINDOW) && (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE));
        if (owner != selfPid && !nonAppOwned && !nonAppTool && (MonitorFromWindow(w, MONITOR_DEFAULTTONULL) == monitor || FillsMonitor(w, monitor)))
            return w;
    }
    return nullptr;
}

bool HasTopmostCover(HMONITOR monitor, bool allowlistedExempt)
{
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(monitor, &mi))
        return false;
    const DWORD selfPid = GetCurrentProcessId();
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (!(ex & WS_EX_TOPMOST))
            break;
        if (!IsWindowVisible(w) || IsIconic(w))
            continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == selfPid || IsClickThroughLayered(ex) || IsCloakedWindow(w) || IsShellChromeWindow(w))
            continue;
        RECT r{};
        if (GetWindowRect(w, &r) && r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right &&
            r.bottom >= mi.rcMonitor.bottom) {
            if (allowlistedExempt && IsEdgeSummonAllowlistedWindow(w))
                continue;
            return true;
        }
    }
    return false;
}

bool IsFullscreenGameWindow(HWND w, HMONITOR monitor)
{
    if (!w || !IsGameWindow(w))
        return false;
    MONITORINFO mi{sizeof(mi)};
    RECT r{};
    if (!GetMonitorInfoW(monitor, &mi) || !GetWindowRect(w, &r))
        return false;
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(w, GWL_STYLE));
    return IsFullscreenGameBounds(r, mi.rcMonitor, style, IsZoomed(w) != FALSE) || FillsMonitor(w, monitor);
}

} // namespace

bool IsShellChromeWindow(HWND w)
{
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    return !wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd");
}

bool IsCloakedWindow(HWND window)
{
    BOOL cloaked = FALSE;
    return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != FALSE;
}

bool CoversMonitor(HWND window, const RECT& r)
{
    MONITORINFO mi{sizeof(mi)};
    return GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi) && r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top &&
           r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
}

std::vector<DisplayInfo> ConnectedDisplays()
{
    std::vector<DisplayInfo> displays;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (!GetMonitorInfoW(monitor, &info))
                return TRUE;
            std::wstring id = info.szDevice;
            std::wstring fallback;
            DISPLAY_DEVICEW device{};
            device.cb = sizeof(device);
            for (DWORD i = 0; EnumDisplayDevicesW(info.szDevice, i, &device, EDD_GET_DEVICE_INTERFACE_NAME); ++i) {
                if (i == 0 && device.DeviceID[0])
                    fallback = device.DeviceID;
                if ((device.StateFlags & DISPLAY_DEVICE_ACTIVE) && device.DeviceID[0]) {
                    id = device.DeviceID;
                    fallback.clear();
                    break;
                }
                device = {};
                device.cb = sizeof(device);
            }
            if (!fallback.empty())
                id = std::move(fallback);
            auto& list = *reinterpret_cast<std::vector<DisplayInfo>*>(data);
            list.push_back({monitor, std::move(id), info.rcMonitor, info.rcWork, (info.dwFlags & MONITORINFOF_PRIMARY) != 0});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&displays));
    return displays;
}

HMONITOR ResolveDisplay(const std::vector<DisplayInfo>& displays, const std::wstring& id)
{
    auto selected = std::ranges::find_if(displays, [&](const DisplayInfo& d) { return !id.empty() && d.id == id; });
    if (selected != displays.end())
        return selected->monitor;
    return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

bool FilterTasksOnDisplay(const std::wstring& mode, bool primary) { return mode == L"window" || (mode == L"primaryAndWindow" && !primary); }

std::optional<bool> WindowCoverOnMonitor(HMONITOR windowMonitor, const RECT& frame, bool maximized, HMONITOR monitor, const RECT& bounds)
{
    if (windowMonitor != monitor || IsRectEmpty(&frame))
        return std::nullopt;
    return maximized || (frame.left <= bounds.left && frame.top <= bounds.top && frame.right >= bounds.right && frame.bottom >= bounds.bottom);
}

bool IsTile(const RECT& frame, const RECT& work, int slack)
{
    if (IsRectEmpty(&frame) || frame.left < work.left - slack || frame.top < work.top - slack || frame.right > work.right + slack ||
        frame.bottom > work.bottom + slack)
        return false;
    const int edges =
        (frame.left <= work.left + slack) + (frame.top <= work.top + slack) + (frame.right >= work.right - slack) + (frame.bottom >= work.bottom - slack);
    return edges >= 2;
}

bool TilesFill(const std::vector<RECT>& tiles, const RECT& work, int slack)
{
    if (tiles.empty() || IsRectEmpty(&work))
        return false;
    // The work area cut along every tile edge: each cell is inside a tile or not at all.
    std::vector<RECT> grown;
    std::vector<LONG> xs{work.left, work.right}, ys{work.top, work.bottom};
    for (RECT t : tiles) {
        InflateRect(&t, slack, slack);
        grown.push_back(t);
        for (LONG x : {t.left, t.right})
            if (x > work.left && x < work.right)
                xs.push_back(x);
        for (LONG y : {t.top, t.bottom})
            if (y > work.top && y < work.bottom)
                ys.push_back(y);
    }
    std::ranges::sort(xs);
    std::ranges::sort(ys);
    for (size_t i = 0; i + 1 < xs.size(); ++i)
        for (size_t j = 0; j + 1 < ys.size(); ++j) {
            if (xs[i] == xs[i + 1] || ys[j] == ys[j + 1])
                continue;
            const POINT pt{xs[i], ys[j]};
            if (std::ranges::none_of(grown, [&](const RECT& t) { return PtInRect(&t, pt) != FALSE; }))
                return false;
        }
    return true;
}

bool AtDisplayEdge(BarEdge edge, POINT pointer, const RECT& bounds, LONG margin)
{
    if (margin <= 0 || !PtInRect(&bounds, pointer))
        return false;
    switch (edge) {
    case BarEdge::Top: return pointer.y < bounds.top + margin;
    case BarEdge::Left: return pointer.x < bounds.left + margin;
    case BarEdge::Right: return pointer.x >= bounds.right - margin;
    default: return pointer.y >= bounds.bottom - margin;
    }
}

bool AtDisplayEdge(BarEdge edge, POINT pointer, const RECT& bounds) { return AtDisplayEdge(edge, pointer, bounds, 2); }

bool FullScreenInFront(HMONITOR monitor)
{
    if (!monitor)
        return false;
    if (GameInFront(monitor)) // a game maximized or borderless counts as full screen
        return true;
    if (!GetForegroundWindow() && IsExclusiveD3dOnMonitor(monitor))
        return true;
    bool shellChromeFg = false;
    HWND root = FrontAppWindowOnMonitor(monitor, shellChromeFg);
    if (shellChromeFg || !root)
        return false;
    DWORD pid = 0;
    if (IsIconic(root) || !GetWindowThreadProcessId(root, &pid) || pid == GetCurrentProcessId())
        return false;
    const bool fills = FillsMonitor(root, monitor);
    if (!fills && MonitorFromWindow(root, MONITOR_DEFAULTTONULL) != monitor)
        return false;
    return IsFullscreenGameWindow(root, monitor) || fills;
}

bool BlocksEdgeReveal(HMONITOR monitor)
{
    if (!monitor)
        return false;
    if (GameInFront(monitor) || IsExclusiveD3dOnMonitor(monitor))
        return true;
    if (HasTopmostCover(monitor, true))
        return true;
    bool shellChromeFg = false;
    HWND front = FrontAppWindowOnMonitor(monitor, shellChromeFg);
    return !shellChromeFg && front && (IsFullscreenGameWindow(front, monitor) || (IsRemoteDesktopWindow(front) && FillsMonitor(front, monitor)));
}

bool IsEdgeSummonAllowlistedWindow(HWND window) { return window && !IsGameWindow(window) && IsEdgeSummonAllowlistedExe(WindowExePath(window)); }

bool IsEdgeSummonAllowlistedExe(std::wstring_view exePathOrStem)
{
    const std::wstring stem = LowerExeStem(exePathOrStem);
    if (stem.empty())
        return false;
    static constexpr std::array<std::wstring_view, 21> kAllowlisted = {
        L"chrome",    L"msedge", L"brave",     L"vivaldi",     L"opera",   L"chromium", L"chrome_proxy", L"msedge_proxy", L"firefox", L"arc",    L"zen",
        L"360chrome", L"360se",  L"qqbrowser", L"centbrowser", L"thorium", L"waterfox", L"librewolf",    L"floorp",       L"safari",  L"chatgpt"};
    return std::ranges::find(kAllowlisted, std::wstring_view(stem)) != kAllowlisted.end();
}

bool IsRemoteDesktopConnectionBarClass(std::wstring_view cls) { return EqualsIgnoreCase(cls, L"BBarWindowClass"); }

bool IsRemoteDesktopClass(std::wstring_view cls) { return EqualsIgnoreCase(cls, L"TscShellContainerClass") || IsRemoteDesktopConnectionBarClass(cls); }

bool IsRemoteDesktopExe(std::wstring_view exePathOrStem)
{
    const std::wstring stem = LowerExeStem(exePathOrStem);
    if (stem.empty())
        return false;
    static constexpr std::array<std::wstring_view, 3> kRemoteDesktop = {L"mstsc", L"msrdc", L"msrdcw"};
    return std::ranges::find(kRemoteDesktop, std::wstring_view(stem)) != kRemoteDesktop.end();
}

bool AllowsMouseEdgeSummon(HMONITOR monitor, bool* requireDwell)
{
    if (requireDwell)
        *requireDwell = false;
    if (!monitor)
        return false;
    // Layer 0: hard pointer/cursor blocks.
    EdgeSummonInput in;
    CURSORINFO ci{sizeof(ci)};
    if (GetCursorInfo(&ci))
        in.cursorShowing = (ci.flags & CURSOR_SHOWING) != 0;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(monitor, &mi);
    RECT clip{};
    if (GetClipCursor(&clip)) {
        const RECT virt{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                        GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                        GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
        in.cursorConfined = IsCursorRectConfined(clip, virt, mi.rcMonitor);
    }
    in.buttonDownOrCaptured = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 || (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
                              (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0 || GetCapture() != nullptr;
    if (!in.buttonDownOrCaptured) {
        if (HWND fg = GetForegroundWindow()) {
            GUITHREADINFO gti{sizeof(gti)};
            if (GetGUIThreadInfo(GetWindowThreadProcessId(fg, nullptr), &gti) && gti.hwndCapture != nullptr)
                in.buttonDownOrCaptured = true;
        }
    }
    if (EvaluateMouseEdgeSummon(in) == EdgeSummonVerdict::Blocked)
        return false;

    // Layer 1: foreground + multi-monitor fullscreen policy.
    in.exclusiveD3d = IsExclusiveD3dOnMonitor(monitor);
    in.topmostNonAllowlistedCover = HasTopmostCover(monitor, true);
    bool shellChromeFg = false;
    if (HWND front = FrontAppWindowOnMonitor(monitor, shellChromeFg); !shellChromeFg && front) {
        const bool isGame = IsFullscreenGameWindow(front, monitor);
        const bool fills = isGame || FillsMonitor(front, monitor);
        if (fills) {
            in.hasFullscreenWindow = true;
            in.fullscreenIsGame = isGame;
            in.fullscreenAllowlisted = !isGame && IsEdgeSummonAllowlistedExe(WindowExePath(front));
        }
    }
    const EdgeSummonVerdict verdict = EvaluateMouseEdgeSummon(in);
    if (verdict == EdgeSummonVerdict::Blocked)
        return false;
    if (requireDwell)
        *requireDwell = verdict == EdgeSummonVerdict::Dwell;
    return true;
}

bool ShouldIgnoreTopmostOverlayWindow(std::wstring_view cls, LONG_PTR style, LONG_PTR exStyle, bool isForeground, bool ownerIsForeground, bool coversMonitor)
{
    static const wchar_t* const kClasses[] = {L"#32768",
                                              L"tooltips_class32",
                                              L"Shell_SecondaryTrayWnd",
                                              L"NotifyIconOverflowWindow",
                                              L"TopLevelWindowForOverflowXamlIsland",
                                              L"Xaml_WindowedPopupClass",
                                              L"XamlExplorerHostIslandWindow",
                                              L"Windows.UI.Core.CoreWindow",
                                              L"SysShadow",
                                              L"IME",
                                              L"MSCTFIME UI",
                                              L"ForegroundStaging",
                                              L"MultitaskingViewFrame",
                                              L"Shell_InputSwitchTopLevelWindow",
                                              L"Progman",
                                              L"WorkerW"};
    for (const wchar_t* c : kClasses)
        if (cls == c)
            return true;
    if (IsClickThroughLayered(exStyle))
        return true; // click-through overlays
    // Menus apps draw themselves are not always WS_POPUP (#359): WeChat 4's Qt menu is a bare
    // overlapped window, QQ NT's Electron one keeps the caption bits without a system menu.
    // Neither has a frame to resize or a title bar to show.
    const bool popupShape = (style & WS_POPUP) && (style & WS_CAPTION) != WS_CAPTION;
    const bool frameless = !(style & (WS_CHILD | WS_THICKFRAME)) && ((style & WS_CAPTION) != WS_CAPTION || !(style & WS_SYSMENU));
    const bool menuShaped = !coversMonitor && (popupShape || frameless) && !(exStyle & WS_EX_APPWINDOW);
    return menuShaped && ((exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) || isForeground || ownerIsForeground);
}

bool FillsScreen(HWND window)
{
    MONITORINFO mi{sizeof(mi)};
    RECT r{};
    if (!IsWindowVisible(window) || IsIconic(window) || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi) ||
        !GetWindowRect(window, &r))
        return false;
    RECT ext = r;
    DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &ext, sizeof(ext));
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    return IsFullscreenWindowBounds(r, ext, mi.rcMonitor, mi.rcWork, style, IsZoomed(window) != FALSE);
}

std::vector<TaskItem> TaskItemsForDisplay(const std::vector<TaskItem>& items, const std::wstring& mode, bool primary, HMONITOR monitor, HWND foreground,
                                          const std::function<HMONITOR(HWND)>& monitorOf)
{
    auto result = items;
    if (!FilterTasksOnDisplay(mode, primary))
        return result;
    // Keep pins, but restrict running dots, previews and active state to this display.
    for (TaskItem& item : result) {
        const bool hadWindows = !item.windows.empty();
        std::erase_if(item.windows, [&](HWND window) { return monitorOf(window) != monitor; });
        item.active = std::ranges::find(item.windows, foreground) != item.windows.end();
        if (hadWindows && item.windows.empty())
            item.attention = false;
    }
    std::erase_if(result, [](const TaskItem& item) { return !item.pinned && item.windows.empty(); });
    return result;
}

} // namespace atrium
