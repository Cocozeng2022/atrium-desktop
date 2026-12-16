// Pure taskbar window filtering and icon visual comparison rules.
#pragma once

#include "icon_image.h"
#include "shell/messengers.h"

#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace atrium {

// True when the set of minimized windows changed between two snapshots.
inline bool IconicSetChanged(std::vector<HWND> prev, std::vector<HWND> next)
{
    std::ranges::sort(prev);
    std::ranges::sort(next);
    return prev != next;
}

// A window still minimized when Atrium's restore timed out: it restores itself when it reads the
// command, and is brought to front only then (#84).
struct PendingRestore {
    HWND window = nullptr;
    ULONGLONG deadlineMs = 0;
};

// Settling: no longer minimized, but still where Windows keeps minimized windows (-32000, -32000), its
// placement reading the minimized size there too, for the moment until it is back in its place. The
// off-screen restore must not take it then: it would put the window where that small size centres it
// (and the app's minimum size grow it from there), a square in a corner of the screen (#269).
enum class WindowShow { Gone, Minimized, Settling, Shown };

inline bool AtMinimizedSpot(const RECT& r) { return r.left <= -32000 && r.top <= -32000; }

inline WindowShow ClassifyWindowShow(bool isWindow, bool isVisible, bool isIconic, bool atMinimizedSpot = false)
{
    if (!isWindow)
        return WindowShow::Gone;
    if (!isVisible || isIconic)
        return WindowShow::Minimized;
    return atMinimizedSpot ? WindowShow::Settling : WindowShow::Shown;
}

// The windows that came back meanwhile; those gone, hidden or past their time are dropped. One still
// settling at its time is brought up all the same: left at the minimized spot, it is an app's that stays
// there, which the off-screen restore puts back (#176).
template<class ShowOf> std::vector<HWND> TakeRestored(std::vector<PendingRestore>& pending, ULONGLONG nowMs, ShowOf showOf)
{
    std::vector<HWND> restored;
    std::erase_if(pending, [&](const PendingRestore& p) {
        const WindowShow show = showOf(p.window);
        const bool late = nowMs >= p.deadlineMs;
        if (show == WindowShow::Shown || (show == WindowShow::Settling && late))
            restored.push_back(p.window);
        return show == WindowShow::Gone || show == WindowShow::Shown || late;
    });
    return restored;
}

enum class WindowRestoreMethod { None, SysCommand, AsyncRestore, AsyncShowMaximized };

inline WindowRestoreMethod DecideWindowRestoreMethod(bool iconic, bool enabled, bool hung, bool restoreToMaximized)
{
    if (!iconic)
        return WindowRestoreMethod::None;
    if (!enabled)
        return restoreToMaximized ? WindowRestoreMethod::AsyncShowMaximized : WindowRestoreMethod::AsyncRestore;
    if (hung)
        return WindowRestoreMethod::AsyncRestore;
    return WindowRestoreMethod::SysCommand;
}

struct ActivationCandidate {
    HWND hwnd = nullptr;
    bool visible = false;
    bool enabled = false;
};

inline HWND SelectActivationTarget(HWND owner, bool ownerEnabled, ActivationCandidate enabledPopup, ActivationCandidate lastActivePopup)
{
    auto usable = [owner](const ActivationCandidate& c) { return c.hwnd && c.hwnd != owner && c.visible && c.enabled; };
    if (!ownerEnabled && usable(enabledPopup))
        return enabledPopup.hwnd;
    if (usable(lastActivePopup))
        return lastActivePopup.hwnd;
    return owner;
}

inline bool IsSystemHelperWindowClass(std::wstring_view className)
{
    // Qt chat apps (WeChat/Weixin) keep a hidden tray-message helper window with a real caption
    // and full-frame size (e.g. Qt51514WxTrayIconMessageWindowClass), larger than the real main
    // window. It must never be picked as the app's hidden main window and shown as a blank window.
    return className == L"IME" || className == L"MSCTFIME UI" || className == L"GDI+ Window" ||
           className.find(L"TrayIconMessageWindow") != std::wstring_view::npos;
}

inline bool HasAppFrameStyle(DWORD style, DWORD exStyle)
{
    return (style & WS_CAPTION) == WS_CAPTION || (style & (WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) != 0 || (exStyle & WS_EX_APPWINDOW) != 0;
}

inline bool HasHiddenMainWindowStyles(DWORD style, DWORD exStyle)
{
    if ((style & WS_CHILD) != 0)
        return false;
    if ((exStyle & (WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)) != 0)
        return false;
    if ((exStyle & (WS_EX_TRANSPARENT | WS_EX_LAYERED)) == (WS_EX_TRANSPARENT | WS_EX_LAYERED))
        return false;
    return HasAppFrameStyle(style, exStyle);
}

inline bool IsVisibleAppWindowCandidate(DWORD style, DWORD exStyle, bool owned, bool cloaked, LONG width, LONG height)
{
    if (cloaked || (style & WS_CHILD) != 0 || width < 100 || height < 60)
        return false;
    if ((exStyle & (WS_EX_TRANSPARENT | WS_EX_LAYERED)) == (WS_EX_TRANSPARENT | WS_EX_LAYERED))
        return false;
    if ((exStyle & WS_EX_TOOLWINDOW) != 0 && (exStyle & WS_EX_NOACTIVATE) != 0)
        return false;
    if ((exStyle & WS_EX_APPWINDOW) == 0 && (owned || (exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0))
        return false;
    if ((exStyle & WS_EX_TOPMOST) != 0 && !HasAppFrameStyle(style, exStyle))
        return false;
    return true;
}

inline bool IsHiddenMainWindowCandidate(bool visible, bool owned, DWORD style, DWORD exStyle, bool enabled, bool cloaked, std::wstring_view title,
                                        std::wstring_view className)
{
    return !visible && !owned && HasHiddenMainWindowStyles(style, exStyle) && enabled && !cloaked && !title.empty() && !IsSystemHelperWindowClass(className);
}

struct HiddenWindow {
    RECT rect{};
    DWORD style = 0, exStyle = 0;
    bool owned = false;
    bool enabled = true;
    bool cloaked = false;
    bool hasTitle = true;
    bool systemHelper = false;
};

// The main window of an app that shows none, restored as a last resort (#147): an unowned enabled
// uncloaked titled non-helper window of a window's size, captioned before uncaptioned, then the largest.
// -1 when none is one.
inline int PickHiddenMainWindow(const std::vector<HiddenWindow>& windows)
{
    int best = -1;
    bool bestCaptioned = false;
    int64_t bestArea = 0;
    for (int i = 0; i < int(windows.size()); ++i) {
        const HiddenWindow& w = windows[size_t(i)];
        const int64_t width = int64_t{w.rect.right} - w.rect.left, height = int64_t{w.rect.bottom} - w.rect.top;
        if (w.owned || !HasHiddenMainWindowStyles(w.style, w.exStyle) || !w.enabled || w.cloaked || !w.hasTitle || w.systemHelper || width < 200 ||
            height < 150)
            continue;
        const bool captioned = (w.style & WS_CAPTION) == WS_CAPTION;
        if (best < 0 || captioned > bestCaptioned || (captioned == bestCaptioned && width * height > bestArea)) {
            best = i;
            bestCaptioned = captioned;
            bestArea = width * height;
        }
    }
    return best;
}

inline std::wstring Lower(std::wstring s)
{
    if (!s.empty())
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

inline std::wstring FileStem(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0)
        name.resize(dot);
    return name;
}

// A browser's web app (an installed site in its own window) is its own app, not the browser.
inline bool IsWebApp(const std::wstring& aumid, const std::wstring& command)
{
    const std::wstring id = Lower(aumid), cmd = Lower(command);
    return id.find(L"_crx_") != std::wstring::npos || cmd.find(L"--app-id=") != std::wstring::npos || cmd.find(L"--app=") != std::wstring::npos;
}

// An installed browser PWA (Chrome/Edge _crx_* or --app-id=), unlike a transient --app=<url> site window.
inline bool IsInstalledWebApp(const std::wstring& aumid, const std::wstring& command = {})
{
    const std::wstring id = Lower(aumid), cmd = Lower(command);
    return id.find(L"_crx_") != std::wstring::npos || cmd.find(L"--app-id=") != std::wstring::npos;
}

inline size_t TaskKeyPidSuffixPos(std::wstring_view key, uint32_t* pidOut = nullptr)
{
    const size_t pos = key.rfind(L"#pid:");
    if (pos == std::wstring_view::npos)
        return std::wstring_view::npos;
    const std::wstring_view tail = key.substr(pos + 5);
    if (tail.empty())
        return std::wstring_view::npos;
    uint64_t val = 0;
    for (wchar_t ch : tail) {
        if (ch < L'0' || ch > L'9')
            return std::wstring_view::npos;
        val = val * 10 + static_cast<uint64_t>(ch - L'0');
        if (val > UINT32_MAX)
            return std::wstring_view::npos;
    }
    if (pidOut)
        *pidOut = static_cast<uint32_t>(val);
    return pos;
}

inline std::wstring BaseTaskKey(std::wstring_view key)
{
    const size_t pos = TaskKeyPidSuffixPos(key);
    return std::wstring(pos == std::wstring_view::npos ? key : key.substr(0, pos));
}

inline uint32_t TaskKeyPid(std::wstring_view key)
{
    uint32_t pid = 0;
    return TaskKeyPidSuffixPos(key, &pid) != std::wstring_view::npos ? pid : 0;
}

inline std::wstring InstanceTaskKey(std::wstring_view baseKey, uint32_t pid)
{
    std::wstring base = BaseTaskKey(baseKey);
    if (pid != 0 && IsMultiInstanceMessenger(base))
        return base + L"#pid:" + std::to_wstring(pid);
    return base;
}

struct PinBindCandidate {
    int pinIndex = -1;
    uint32_t pid = 0;
    uint64_t created = 0;
};

namespace task_rules_detail {

template<class AliveFn> inline void PreserveLiveBoundPinSlots(const std::vector<bool>& isMultiPin, const std::vector<PinBindCandidate>& candidates,
                                                              std::vector<uint32_t>& boundPid, std::vector<uint64_t>& boundCreated, std::vector<bool>& claimed,
                                                              AliveFn&& isAlive)
{
    for (size_t i = 0; i < isMultiPin.size(); ++i) {
        if (!isMultiPin[i] || boundPid[i] == 0) {
            boundPid[i] = 0;
            boundCreated[i] = 0;
            continue;
        }
        bool inScan = false;
        bool createdMismatch = false;
        for (const auto& c : candidates) {
            if (c.pinIndex == static_cast<int>(i) && c.pid == boundPid[i]) {
                if (boundCreated[i] != 0 && c.created != 0 && c.created != boundCreated[i]) {
                    createdMismatch = true;
                    break;
                }
                inScan = true;
                if (boundCreated[i] == 0 && c.created != 0)
                    boundCreated[i] = c.created;
                break;
            }
        }
        if (createdMismatch || (!inScan && !isAlive(i, boundPid[i], boundCreated[i]))) {
            boundPid[i] = 0;
            boundCreated[i] = 0;
        } else {
            claimed[i] = true;
        }
    }
}

inline bool TryAssignUnboundPinSlot(int pinIndex, const std::vector<PinBindCandidate>& candidates, const std::vector<uint32_t>& boundPid,
                                    const std::vector<bool>& claimed, uint32_t& outPid, uint64_t& outCreated)
{
    auto pidTaken = [&](uint32_t pid) {
        for (size_t j = 0; j < claimed.size(); ++j)
            if (claimed[j] && boundPid[j] == pid)
                return true;
        return false;
    };
    bool found = false;
    uint32_t bestPid = 0;
    uint64_t bestCreated = 0;
    for (const auto& c : candidates) {
        if (c.pinIndex != pinIndex || c.pid == 0 || pidTaken(c.pid))
            continue;
        const uint64_t cOrder = c.created != 0 ? c.created : UINT64_MAX;
        const uint64_t bOrder = bestCreated != 0 ? bestCreated : UINT64_MAX;
        if (!found || cOrder < bOrder || (cOrder == bOrder && c.pid < bestPid)) {
            found = true;
            bestPid = c.pid;
            bestCreated = c.created;
        }
    }
    if (!found)
        return false;
    outPid = bestPid;
    outCreated = bestCreated;
    return true;
}

} // namespace task_rules_detail

// Pre-pass for multi-instance messengers (WeChat / QQ): preserves live bound PIDs (even when
// hidden in the tray), clears dead ones, and deterministically assigns unbound pinned slots
// to remaining running instances by (created, pid).
template<class AliveFn> inline void AssignMultiInstancePinSlots(const std::vector<bool>& isMultiPin, const std::vector<PinBindCandidate>& candidates,
                                                                std::vector<uint32_t>& boundPid, std::vector<uint64_t>& boundCreated, AliveFn&& isAlive)
{
    const size_t n = isMultiPin.size();
    boundPid.resize(n, 0);
    boundCreated.resize(n, 0);
    std::vector<bool> claimed(n, false);
    task_rules_detail::PreserveLiveBoundPinSlots(isMultiPin, candidates, boundPid, boundCreated, claimed, std::forward<AliveFn>(isAlive));
    for (size_t i = 0; i < n; ++i) {
        if (isMultiPin[i] && boundPid[i] == 0 &&
            task_rules_detail::TryAssignUnboundPinSlot(static_cast<int>(i), candidates, boundPid, claimed, boundPid[i], boundCreated[i]))
            claimed[i] = true;
    }
}

inline std::wstring TrimWs(std::wstring_view s)
{
    size_t start = 0;
    while (start < s.size() && (s[start] == L' ' || s[start] == L'\t' || s[start] == L'\r' || s[start] == L'\n'))
        ++start;
    size_t end = s.size();
    while (end > start && (s[end - 1] == L' ' || s[end - 1] == L'\t' || s[end - 1] == L'\r' || s[end - 1] == L'\n'))
        --end;
    return std::wstring(s.substr(start, end - start));
}

inline bool SplitCommandLine(const std::wstring& command, std::wstring& exe, std::wstring& args)
{
    exe.clear();
    args.clear();
    const std::wstring trimmed = TrimWs(command);
    if (trimmed.empty())
        return false;
    if (trimmed.front() == L'"') {
        const size_t close = trimmed.find(L'"', 1);
        if (close == std::wstring::npos) {
            exe = TrimWs(std::wstring_view(trimmed).substr(1));
            return !exe.empty();
        }
        exe = TrimWs(std::wstring_view(trimmed).substr(1, close - 1));
        args = TrimWs(std::wstring_view(trimmed).substr(close + 1));
        return !exe.empty();
    }
    const size_t space = trimmed.find_first_of(L" \t");
    if (space == std::wstring::npos) {
        exe = trimmed;
        return !exe.empty();
    }
    exe = trimmed.substr(0, space);
    args = TrimWs(std::wstring_view(trimmed).substr(space + 1));
    return !exe.empty();
}

inline bool ParseIconResource(const std::wstring& resource, std::wstring& path, int& index)
{
    path.clear();
    index = 0;
    std::wstring trimmed = TrimWs(resource);
    if (trimmed.empty())
        return false;
    auto stripQuotes = [](std::wstring s) {
        s = TrimWs(s);
        if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"')
            s = TrimWs(std::wstring_view(s).substr(1, s.size() - 2));
        return s;
    };
    const size_t comma = trimmed.rfind(L',');
    if (comma != std::wstring::npos && comma + 1 < trimmed.size()) {
        const std::wstring tail = TrimWs(std::wstring_view(trimmed).substr(comma + 1));
        if (!tail.empty()) {
            size_t pos = (tail.front() == L'-') ? 1 : 0;
            bool numeric = pos < tail.size();
            for (; pos < tail.size(); ++pos) {
                if (tail[pos] < L'0' || tail[pos] > L'9') {
                    numeric = false;
                    break;
                }
            }
            if (numeric) {
                long long parsed = 0;
                const bool neg = tail.front() == L'-';
                for (size_t i = neg ? 1 : 0; i < tail.size(); ++i)
                    parsed = parsed * 10 + (tail[i] - L'0');
                index = static_cast<int>(neg ? -parsed : parsed);
                trimmed.resize(comma);
            }
        }
    }
    path = stripQuotes(std::move(trimmed));
    return !path.empty();
}

// A browser window opened with --app=<url> (a site, not an installed web app) names the browser or its
// profile picture as its relaunch icon; its own icon is the page's, set on the window once it loads.
inline bool IsHostRelaunchIcon(const std::wstring& relaunchIcon)
{
    std::wstring path;
    int index = 0;
    if (!ParseIconResource(relaunchIcon, path, index))
        return true;
    const size_t slash = path.find_last_of(L"\\/");
    const std::wstring file = Lower(slash == std::wstring::npos ? path : path.substr(slash + 1));
    return file.ends_with(L".exe") || file.ends_with(L"profile.ico");
}

// True only for transient --app=<url> browser site windows (not installed _crx_ / --app-id= PWAs)
// whose relaunch icon still names the browser host or profile icon.
inline bool ShouldUseSiteWindowLiveIcon(bool webApp, const std::wstring& aumid, const std::wstring& relaunchIcon, const std::wstring& relaunchCommand = {},
                                        bool installedWebApp = false)
{
    return webApp && !installedWebApp && !IsInstalledWebApp(aumid, relaunchCommand) && IsHostRelaunchIcon(relaunchIcon);
}

inline std::wstring NormalizePathLower(std::wstring s)
{
    for (wchar_t& ch : s) {
        if (ch == L'/')
            ch = L'\\';
    }
    return Lower(std::move(s));
}

inline size_t PathComponentCount(std::wstring_view lowerPath)
{
    size_t components = 0;
    for (size_t i = 0; i < lowerPath.size();) {
        while (i < lowerPath.size() && lowerPath[i] == L'\\')
            ++i;
        if (i >= lowerPath.size())
            break;
        ++components;
        while (i < lowerPath.size() && lowerPath[i] != L'\\')
            ++i;
    }
    return components;
}

inline std::wstring WpsVersionRoot(const std::wstring& lowerPath, const std::wstring& stem)
{
    if (stem != L"wps" && stem != L"wpsoffice")
        return {};
    const size_t officePos = lowerPath.find(L"\\office6\\");
    if (officePos == std::wstring::npos || officePos == 0)
        return {};
    const size_t verSlash = lowerPath.rfind(L'\\', officePos - 1);
    if (verSlash == std::wstring::npos || verSlash == 0)
        return {};
    const std::wstring root = lowerPath.substr(0, verSlash);
    return PathComponentCount(root) >= 2 ? root : std::wstring{};
}

inline bool IsLauncherWrapperStem(std::wstring_view stem)
{
    constexpr std::array<const wchar_t*, 8> kExact = {L"launcher", L"start", L"startup", L"update", L"updater", L"bootstrap", L"boot", L"loader"};
    if (std::ranges::any_of(kExact, [&](const wchar_t* exact) { return stem == exact; }))
        return true;
    constexpr std::array<const wchar_t*, 3> kSuffixes = {L"_launcher", L"-launcher", L"launcher"};
    return std::ranges::any_of(kSuffixes, [&](const wchar_t* suffix) {
        const std::wstring_view sv(suffix);
        return stem.size() > sv.size() + 1 && stem.ends_with(sv);
    });
}

inline bool IsAuxiliaryProcessStem(std::wstring_view stem)
{
    constexpr std::array<const wchar_t*, 9> kTokens = {L"crash", L"uninst", L"update", L"helper", L"daemon", L"service", L"cloudsvr", L"installer", L"setup"};
    return std::ranges::any_of(kTokens, [&](const wchar_t* token) { return stem.find(token) != std::wstring_view::npos; });
}

inline bool IsInSubdirectory(std::wstring_view parentExeLower, std::wstring_view childExeLower)
{
    const size_t parentSlash = parentExeLower.find_last_of(L'\\');
    if (parentSlash == std::wstring_view::npos)
        return false;
    const std::wstring_view parentDir = parentExeLower.substr(0, parentSlash + 1);
    return childExeLower.starts_with(parentDir) && childExeLower.find(L'\\', parentDir.size()) != std::wstring_view::npos;
}

inline bool StemsSharePrefix(std::wstring_view stemA, std::wstring_view stemB, size_t minPrefixLen = 4)
{
    return (stemA.size() >= minPrefixLen && stemB.starts_with(stemA)) || (stemB.size() >= minPrefixLen && stemA.starts_with(stemB));
}

inline bool PinMatchesSubdirLauncherExe(const std::wstring& pinExePath, const std::wstring& winExePath)
{
    if (pinExePath.empty() || winExePath.empty())
        return false;
    const std::wstring pinLower = NormalizePathLower(pinExePath);
    const std::wstring winLower = NormalizePathLower(winExePath);
    const std::wstring pinStem = FileStem(pinLower);
    const std::wstring winStem = FileStem(winLower);
    const size_t pinSlash = pinLower.find_last_of(L'\\');
    const size_t winSlash = winLower.find_last_of(L'\\');
    if (pinSlash != std::wstring::npos && winSlash != std::wstring::npos) {
        const std::wstring_view pinDir(pinLower.data(), pinSlash + 1);
        const std::wstring_view winDir(winLower.data(), winSlash + 1);
        if (IsInSubdirectory(pinLower, winLower)) {
            if (pinStem == L"ksolaunch" && (winStem == L"wps" || winStem == L"wpsoffice" || winStem == L"et" || winStem == L"wpp" || winStem == L"wpspdf"))
                return true;
            if (StemsSharePrefix(pinStem, winStem))
                return true;
            if (PathComponentCount(pinDir) >= 3 && IsLauncherWrapperStem(pinStem) && !IsAuxiliaryProcessStem(winStem))
                return true;
        }
        if (pinDir == winDir && PathComponentCount(pinDir) >= 3 && winStem.size() >= 4 && pinStem.starts_with(winStem)) {
            const std::wstring_view suffix(pinStem.data() + winStem.size(), pinStem.size() - winStem.size());
            constexpr std::array<const wchar_t*, 6> kAllowed = {L"launcher", L"_launcher", L"-launcher", L"start", L"loader", L"updater"};
            if (std::ranges::any_of(kAllowed, [&](const wchar_t* allowed) { return suffix == allowed; }))
                return true;
        }
    }
    const std::wstring pinRoot = WpsVersionRoot(pinLower, pinStem);
    const std::wstring winRoot = WpsVersionRoot(winLower, winStem);
    return !pinRoot.empty() && pinRoot == winRoot;
}

// Win+D can cloak a full-screen player without minimizing it. Never admit a prelaunched app or a window from another desktop.
inline bool KeepCloakedTask(DWORD cloak, bool knownWindow, bool iconic, bool currentDesktop)
{
    return cloak == DWM_CLOAKED_SHELL && (knownWindow || iconic) && currentDesktop;
}

inline bool IsTaskbarWindowCandidate(LONG_PTR style, LONG_PTR exStyle, bool hasOwner, bool iconic, LONG width, LONG height)
{
    if ((exStyle & WS_EX_TRANSPARENT) && (exStyle & WS_EX_LAYERED))
        return false;
    if ((exStyle & WS_EX_TOOLWINDOW) && (exStyle & WS_EX_NOACTIVATE))
        return false;
    const bool appWindow = (exStyle & WS_EX_APPWINDOW) != 0;
    if (!appWindow && ((exStyle & WS_EX_TOOLWINDOW) != 0 || hasOwner || (exStyle & WS_EX_NOACTIVATE) != 0))
        return false;
    if (!iconic && (width <= 0 || height <= 0))
        return false;
    // Floating desktop mini-widgets (e.g. Thunder accelerator ball) have WS_POPUP without frame chrome.
    const bool popupOnly = (style & WS_POPUP) != 0 && (style & (WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) == 0;
    const bool floatingEx = (exStyle & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0;
    const bool miniRect = (width <= 280 && height <= 160) || (width <= 160 && height <= 280);
    return iconic || !popupOnly || !floatingEx || !miniRect;
}

inline bool IsValidIconImage(const IconImage& img)
{
    return img.width > 0 && img.height > 0 && img.ByteSize() >= static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4;
}

inline bool HasVisibleIconPixels(const IconImage& img)
{
    if (!IsValidIconImage(img))
        return false;
    const uint8_t* data = img.Data();
    const size_t totalBytes = static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4;
    for (size_t i = 3; i < totalBytes; i += 4) {
        if (data[i] != 0)
            return true;
    }
    return false;
}

inline std::array<double, 4> SampleIconCell(const IconImage& img, int gx, int gy, int grid)
{
    const int x0 = static_cast<int>((static_cast<int64_t>(gx) * img.width) / grid);
    const int x1 = std::min(img.width, std::max(x0 + 1, static_cast<int>((static_cast<int64_t>(gx + 1) * img.width) / grid)));
    const int y0 = static_cast<int>((static_cast<int64_t>(gy) * img.height) / grid);
    const int y1 = std::min(img.height, std::max(y0 + 1, static_cast<int>((static_cast<int64_t>(gy + 1) * img.height) / grid)));
    const uint8_t* data = img.Data();
    std::array<double, 4> sum{};
    int count = 0;
    for (int y = y0; y < y1; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(img.width);
        for (int x = x0; x < x1; ++x) {
            const size_t off = (row + static_cast<size_t>(x)) * 4;
            for (size_t c = 0; c < 4; ++c)
                sum[c] += static_cast<double>(data[off + c]);
            ++count;
        }
    }
    const double scale = count > 0 ? 1.0 / (255.0 * static_cast<double>(count)) : 0.0;
    for (double& v : sum)
        v *= scale;
    return sum;
}

inline bool ImagesVisuallyDifferent(const IconImage& a, const IconImage& b)
{
    const bool validA = IsValidIconImage(a);
    const bool validB = IsValidIconImage(b);
    if (!validA || !validB)
        return validA != validB;
    constexpr int kGrid = 16;
    constexpr double kThreshold = 0.045;
    double diffSum = 0.0;
    for (int gy = 0; gy < kGrid; ++gy) {
        for (int gx = 0; gx < kGrid; ++gx) {
            const auto ca = SampleIconCell(a, gx, gy, kGrid);
            const auto cb = SampleIconCell(b, gx, gy, kGrid);
            for (size_t c = 0; c < 4; ++c)
                diffSum += std::abs(ca[c] - cb[c]);
        }
    }
    const double avgDiff = diffSum / static_cast<double>(kGrid * kGrid * 4);
    return avgDiff > kThreshold;
}

// Browser web apps and mail/chat clients that put a leading "(N) " or "(99+) " unread count in their window title.
inline bool IsBadgeTitleApp(bool webApp, const std::wstring& exePath, const std::wstring& aumid)
{
    if (webApp)
        return true;
    const std::wstring stem = Lower(FileStem(exePath));
    for (const wchar_t* name :
         {L"discord", L"slack", L"telegram", L"thunderbird", L"outlook", L"olk", L"teams", L"ms-teams", L"element", L"signal", L"whatsapp"})
        if (stem == name)
            return true;
    const std::wstring id = Lower(aumid);
    if (!id.empty()) {
        for (const wchar_t* pkg : {L"discord", L"slack", L"telegram", L"thunderbird", L"outlook", L"msteams", L"element", L"signal", L"whatsapp"})
            if (id.find(pkg) != std::wstring::npos)
                return true;
    }
    return false;
}

inline int ParseTitleBadge(const std::wstring& title, bool webApp, const std::wstring& exePath, const std::wstring& aumid)
{
    if (!IsBadgeTitleApp(webApp, exePath, aumid) || title.size() < 4 || title[0] != L'(')
        return 0;
    const size_t close = title.find(L')', 1);
    if (close == std::wstring::npos || close + 1 >= title.size() || title[close + 1] != L' ')
        return 0;
    const std::wstring inner = title.substr(1, close - 1);
    if (inner == L"99+")
        return 100;
    if (inner.empty() || inner.size() > 3 || inner[0] == L'0')
        return 0;
    int value = 0;
    for (wchar_t c : inner) {
        if (c < L'0' || c > L'9')
            return 0;
        value = value * 10 + (c - L'0');
    }
    return value;
}

struct MonitorBounds {
    RECT monitor{};
    RECT work{};
};

inline bool RectIntersectsAnyMonitor(const RECT& r, const std::vector<MonitorBounds>& monitors)
{
    return std::ranges::any_of(monitors, [&](const MonitorBounds& m) {
        return std::min(r.right, m.monitor.right) > std::max(r.left, m.monitor.left) && std::min(r.bottom, m.monitor.bottom) > std::max(r.top, m.monitor.top);
    });
}

struct OffscreenRestorePlan {
    bool shouldRestore = false;
    RECT workspaceRect{};
    UINT showCmd = SW_SHOWNORMAL;
};

// Restores an off-screen non-iconic window (e.g. parked at -32000) to its last valid monitor
// placement, or centers it in the primary work area when rcNormalPosition is also off-screen (#176).
inline OffscreenRestorePlan ComputeOffscreenRestorePlan(const RECT& windowRect, const RECT& normalWorkspaceRect, UINT wpFlags,
                                                        const std::vector<MonitorBounds>& monitors, const MonitorBounds& primary)
{
    if (monitors.empty() || RectIntersectsAnyMonitor(windowRect, monitors))
        return {false, {}, SW_SHOWNORMAL};
    const UINT showCmd = (wpFlags & WPF_RESTORETOMAXIMIZED) != 0 ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    const LONG offX = primary.work.left - primary.monitor.left;
    const LONG offY = primary.work.top - primary.monitor.top;
    const RECT normalScreen{normalWorkspaceRect.left + offX, normalWorkspaceRect.top + offY, normalWorkspaceRect.right + offX,
                            normalWorkspaceRect.bottom + offY};
    const bool validNormal = normalScreen.right > normalScreen.left && normalScreen.bottom > normalScreen.top;
    const bool normalVisible = validNormal && std::ranges::any_of(monitors, [&](const MonitorBounds& m) {
                                   const LONG ow = std::min(normalScreen.right, m.monitor.right) - std::max(normalScreen.left, m.monitor.left);
                                   const LONG oh = std::min(normalScreen.bottom, m.monitor.bottom) - std::max(normalScreen.top, m.monitor.top);
                                   return ow >= 64 && oh >= 40;
                               });
    if (normalVisible)
        return {true, normalWorkspaceRect, showCmd};
    LONG w = normalWorkspaceRect.right - normalWorkspaceRect.left;
    LONG h = normalWorkspaceRect.bottom - normalWorkspaceRect.top;
    if (w <= 0)
        w = windowRect.right - windowRect.left;
    if (h <= 0)
        h = windowRect.bottom - windowRect.top;
    if (w <= 0)
        w = 960;
    if (h <= 0)
        h = 640;
    const LONG primaryWorkW = std::max<LONG>(1, primary.work.right - primary.work.left);
    const LONG primaryWorkH = std::max<LONG>(1, primary.work.bottom - primary.work.top);
    w = std::clamp<LONG>(w, 1, primaryWorkW);
    h = std::clamp<LONG>(h, 1, primaryWorkH);
    const LONG left = primary.work.left + (primaryWorkW - w) / 2;
    const LONG top = primary.work.top + (primaryWorkH - h) / 2;
    return {true, RECT{left - offX, top - offY, left + w - offX, top + h - offY}, showCmd};
}

inline bool OffscreenBelongsToMonitor(HMONITOR windowNearestMonitor, HMONITOR normalNearestMonitor, HMONITOR targetMonitor, HMONITOR primaryMonitor)
{
    if (targetMonitor == nullptr)
        return true;
    if (windowNearestMonitor != nullptr)
        return windowNearestMonitor == targetMonitor;
    return (normalNearestMonitor ? normalNearestMonitor : primaryMonitor) == targetMonitor;
}

// A left click on an app's taskbar button: with several windows it presents their picker, so the user
// chooses the window there (as the Windows taskbar does), instead of one being brought forward in turn.
inline bool ClickOpensWindowPicker(size_t windowCount) { return windowCount > 1; }

inline void FilterWindowsToMonitor(std::vector<HWND>& windows, HMONITOR targetMonitor)
{
    if (!targetMonitor)
        return;
    const HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    std::erase_if(windows, [&](HWND h) {
        if (MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != nullptr)
            return !OffscreenBelongsToMonitor(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), nullptr, targetMonitor, primary);
        HMONITOR normalMon = nullptr;
        WINDOWPLACEMENT wp{sizeof(wp)};
        MONITORINFO mi{sizeof(mi)};
        if (GetWindowPlacement(h, &wp) && GetMonitorInfoW(primary, &mi)) {
            const LONG ox = mi.rcWork.left - mi.rcMonitor.left, oy = mi.rcWork.top - mi.rcMonitor.top;
            const RECT sr{wp.rcNormalPosition.left + ox, wp.rcNormalPosition.top + oy, wp.rcNormalPosition.right + ox, wp.rcNormalPosition.bottom + oy};
            if (sr.right > sr.left && sr.bottom > sr.top && MonitorFromRect(&sr, MONITOR_DEFAULTTONULL) != nullptr)
                normalMon = MonitorFromRect(&sr, MONITOR_DEFAULTTONEAREST);
        }
        return !OffscreenBelongsToMonitor(nullptr, normalMon, targetMonitor, primary);
    });
}

inline bool IsManifestAsciiWs(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }

inline std::string LowerManifestAscii(std::string_view s)
{
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch + ('a' - 'A'));
    }
    return out;
}

inline std::string NormalizeManifestRelPath(std::string_view s)
{
    std::string out = LowerManifestAscii(s);
    for (char& ch : out) {
        if (ch == '/')
            ch = '\\';
    }
    size_t start = 0;
    while (start + 1 < out.size() && out[start] == '.' && out[start + 1] == '\\')
        start += 2;
    return start == 0 ? out : out.substr(start);
}

inline std::string ManifestXmlAttr(std::string_view tag, std::string_view ltag, std::string_view name)
{
    for (size_t a = ltag.find(name); a != std::string_view::npos; a = ltag.find(name, a + 1)) {
        if (!a || !IsManifestAsciiWs(ltag[a - 1]))
            continue;
        size_t v = a + name.size();
        while (v < ltag.size() && IsManifestAsciiWs(ltag[v]))
            ++v;
        if (v >= ltag.size() || ltag[v] != '=')
            continue;
        ++v;
        while (v < ltag.size() && IsManifestAsciiWs(ltag[v]))
            ++v;
        if (v < ltag.size() && (ltag[v] == '"' || ltag[v] == '\'')) {
            const size_t q = tag.find(ltag[v], v + 1);
            return q == std::string_view::npos ? std::string() : std::string(tag.substr(v + 1, q - v - 1));
        }
    }
    return {};
}

inline bool IsVisualElementsTagName(std::string_view tagName)
{
    return tagName == "visualelements" || (!tagName.empty() && tagName.front() != '/' && tagName.ends_with(":visualelements"));
}

inline bool ManifestBodyHiddenFromAppList(std::string_view body, std::string_view lbody)
{
    for (size_t lt = lbody.find('<'); lt != std::string_view::npos; lt = lbody.find('<', lt + 1)) {
        const size_t close = lbody.find('>', lt + 1);
        if (close == std::string_view::npos)
            break;
        size_t nameEnd = lt + 1;
        while (nameEnd < close && !IsManifestAsciiWs(lbody[nameEnd]))
            ++nameEnd;
        if (nameEnd >= close)
            continue;
        if (!IsVisualElementsTagName(lbody.substr(lt + 1, nameEnd - (lt + 1))))
            continue;
        if (LowerManifestAscii(ManifestXmlAttr(body.substr(lt, close - lt), lbody.substr(lt, close - lt), "applistentry")) == "none")
            return true;
    }
    return false;
}

inline size_t FindNextManifestApplicationTag(std::string_view lxml, size_t from)
{
    for (size_t p = lxml.find("<application", from); p != std::string_view::npos; p = lxml.find("<application", p + 12)) {
        if (p + 12 < lxml.size() && IsManifestAsciiWs(lxml[p + 12]))
            return p;
    }
    return std::string_view::npos;
}

// Selects the primary non-hidden Packaged App Id from AppxManifest.xml, preferring visible entries matching relativeExe.
inline std::string SelectPackagedAppIdFromManifest(std::string_view xml, std::string_view relativeExe)
{
    const std::string lxml = LowerManifestAscii(xml);
    const std::string targetRel = NormalizeManifestRelPath(relativeExe);
    std::string bestMatchVisible, bestVisible, bestMatchAny, bestAny;
    for (size_t p = FindNextManifestApplicationTag(lxml, 0); p != std::string_view::npos;) {
        const size_t close = lxml.find('>', p + 12);
        if (close == std::string_view::npos)
            break;
        const bool selfClosing = close > p && lxml[close - 1] == '/';
        const size_t bodyStart = close + 1;
        const size_t bodyEnd =
            selfClosing ? bodyStart : std::min({xml.size(), lxml.find("</application>", bodyStart), FindNextManifestApplicationTag(lxml, bodyStart)});
        const std::string_view openTag = xml.substr(p, close - p), lOpenTag = std::string_view(lxml).substr(p, close - p);
        const std::string id = ManifestXmlAttr(openTag, lOpenTag, "id");
        const std::string exe = NormalizeManifestRelPath(ManifestXmlAttr(openTag, lOpenTag, "executable"));
        const std::string_view body = selfClosing ? std::string_view{} : xml.substr(bodyStart, bodyEnd - bodyStart);
        const std::string_view lBody = selfClosing ? std::string_view{} : std::string_view(lxml).substr(bodyStart, bodyEnd - bodyStart);
        p = FindNextManifestApplicationTag(lxml, bodyEnd);
        if (id.empty())
            continue;
        const bool exeMatches = !targetRel.empty() && exe == targetRel;
        const bool hidden = ManifestBodyHiddenFromAppList(body, lBody);
        if (exeMatches && !hidden && bestMatchVisible.empty())
            bestMatchVisible = id;
        if (!hidden && bestVisible.empty())
            bestVisible = id;
        if (exeMatches && bestMatchAny.empty())
            bestMatchAny = id;
        if (bestAny.empty())
            bestAny = id;
    }
    if (!bestMatchVisible.empty())
        return bestMatchVisible;
    if (!bestVisible.empty())
        return bestVisible;
    if (!bestMatchAny.empty())
        return bestMatchAny;
    return bestAny;
}

// Explorer can show its first folder behind the window that was active at the click.
// Consume the request once, and never follow the user to another foreground window.
struct ExplorerLaunchFocus {
    HWND previous = nullptr;
    ULONGLONG deadline = 0;

    bool Take(HWND foreground, HWND folder, ULONGLONG now)
    {
        if (foreground != previous || now >= deadline)
            previous = nullptr;
        if (!previous || !folder)
            return false;
        previous = nullptr;
        return true;
    }
};

// Bounded exponential backoff for re-identifying live top-level windows whose
// initial process/app-id lookup returned empty (startup race / transient block).
struct TaskReidentifyPolicy {
    static constexpr int kMaxRetries = 5;
    static constexpr std::array<ULONGLONG, kMaxRetries> kBackoffMs = {250, 500, 1000, 2000, 4000};

    int retries = 0;
    ULONGLONG nextRetryMs = 0;
    bool exhausted = false;

    void ScheduleInitial(ULONGLONG nowMs)
    {
        retries = 0;
        nextRetryMs = nowMs + kBackoffMs[0];
        exhausted = false;
    }

    bool Due(ULONGLONG nowMs) const { return !exhausted && retries < kMaxRetries && nowMs >= nextRetryMs; }

    void RecordRetryFailure(ULONGLONG nowMs)
    {
        if (exhausted || retries >= kMaxRetries) {
            exhausted = true;
            return;
        }
        ++retries;
        if (retries >= kMaxRetries)
            exhausted = true;
        else
            nextRetryMs = nowMs + kBackoffMs[static_cast<size_t>(retries)];
    }
};

inline bool NeedsTaskReidentify(bool hasAumid, bool hasExePath) { return !hasAumid && !hasExePath; }

// When WM_SYSCOMMAND(SC_MINIMIZE) times out or is ignored by a custom-frame app (e.g. ChatGPT/Codex),
// fall back to ShowWindowAsync(SW_MINIMIZE) unless the window already minimized, hid to tray, or is
// blocked by a modal dialog.
inline bool ShouldFallbackMinimizeAfterSysCommand(bool sent, bool validWindow, bool visible, bool iconic, bool enabled, bool sameActivePopup)
{
    if (!validWindow || !visible || iconic)
        return false;
    if (!sent)
        return true;
    return enabled && sameActivePopup;
}

} // namespace atrium
