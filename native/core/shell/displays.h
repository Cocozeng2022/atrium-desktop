// Physical displays use device-interface IDs so a saved choice survives reconnection.
#pragma once

#include <windows.h>
#include "bar_edge.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace atrium {

struct TaskItem;

struct DisplayInfo {
    HMONITOR monitor;
    std::wstring id;
    RECT bounds, work;
    bool primary;
};

std::vector<DisplayInfo> ConnectedDisplays();
// Empty or disconnected ID temporarily uses the primary display; the saved ID is retained.
HMONITOR ResolveDisplay(const std::vector<DisplayInfo>& displays, const std::wstring& id);
// No decision for other screens or empty frames; the first app on this screen decides.
std::optional<bool> WindowCoverOnMonitor(HMONITOR windowMonitor, const RECT& frame, bool maximized, HMONITOR monitor, const RECT& bounds);
// Windows snapped side by side (halves, thirds, quarters) fill a screen together as one maximized
// window does. A tile lies in the work area and reaches at least two of its edges; tiles fill it
// when no point is left uncovered, seams of up to `slack` pixels allowed.
bool IsTile(const RECT& frame, const RECT& work, int slack);
bool TilesFill(const std::vector<RECT>& tiles, const RECT& work, int slack);
bool AtDisplayEdge(BarEdge edge, POINT pointer, const RECT& bounds); // 2 px strip on `edge`, strictly inside this display
bool AtDisplayEdge(BarEdge edge, POINT pointer, const RECT& bounds, LONG margin);
inline LONG FollowEdgeMargin(bool armed, bool remote = false, float scale = 1.f)
{
    const LONG base = armed ? 16 : 4;
    if (!remote)
        return base;
    const LONG scaled = armed ? LONG(std::lround(12.f * scale)) : std::max<LONG>(LONG(std::lround(6.f * scale)), 6);
    return std::max(base, scaled);
}
// Pure predicate: whether a window covers `monitorRect` as a fullscreen app rather than a normal captioned maximized window.
inline bool IsFullscreenWindowBounds(const RECT& windowRect, const RECT& extendedFrame, const RECT& monitorRect, const RECT& workRect, DWORD style, bool zoomed)
{
    auto covers = [&](const RECT& r, LONG slack = 0) {
        return r.left <= monitorRect.left + slack && r.top <= monitorRect.top + slack && r.right >= monitorRect.right - slack &&
               r.bottom >= monitorRect.bottom - slack;
    };
    if (!covers(windowRect))
        return false;
    const bool hasAppChrome = (style & WS_CAPTION) == WS_CAPTION || (style & (WS_THICKFRAME | WS_MAXIMIZEBOX)) == (WS_THICKFRAME | WS_MAXIMIZEBOX);
    if (!zoomed || !hasAppChrome)
        return true;
    // Allow a 1 px Win10 DWM extended-frame inset on fullscreen Chromium/Electron apps (#452)
    // while still requiring the frame to extend outside workRect.
    return !EqualRect(&workRect, &monitorRect) && covers(extendedFrame, 1) && !EqualRect(&extendedFrame, &workRect);
}

// The app in front on `monitor` fills the whole screen (a game, a video, F11), not just its work
// area, or a game holds the screen exclusively: as with Windows' taskbar, the pointer at the
// screen's edges brings nothing up over it (a full-screen game losing the top drops to the desktop).
bool IsShellChromeWindow(HWND w);
bool FullScreenInFront(HMONITOR monitor);
// True when an auto-hidden bar or menu bar must stay hidden at the monitor's edge (an exclusive
// or fullscreen game, or a topmost capture/screenshot overlay covering the monitor).
bool BlocksEdgeReveal(HMONITOR monitor);

inline constexpr ULONGLONG kFullscreenEdgeDwellMs = 200;

enum class EdgeSummonVerdict { Blocked, Immediate, Dwell };

struct EdgeSummonInput {
    bool cursorShowing = true;
    bool cursorConfined = false;
    bool buttonDownOrCaptured = false;
    bool exclusiveD3d = false;
    bool topmostNonAllowlistedCover = false;
    bool hasFullscreenWindow = false;
    bool fullscreenIsGame = false;
    bool fullscreenAllowlisted = false;
};

struct EdgeDwellState {
    bool active = false;
    ULONGLONG sinceMs = 0;
    void Reset()
    {
        active = false;
        sinceMs = 0;
    }
};

// #342: remote-control mode uses a 6 px edge strip so synthesized pointer edges remain reachable.
inline int EdgeSummonThicknessPx(bool remoteVisible, float scale)
{
    const float clamped = std::max(scale, 0.5f);
    return remoteVisible ? std::max(int(std::lround(6.f * clamped)), 6) : std::max(int(std::lround(2.f * clamped)), 2);
}

inline bool IsCursorRectConfined(const RECT& clip, const RECT& virtualScreen, const RECT& monitorBounds)
{
    if (clip.right <= clip.left || clip.bottom <= clip.top)
        return true;
    const RECT& bound = (virtualScreen.right > virtualScreen.left && virtualScreen.bottom > virtualScreen.top) ? virtualScreen : monitorBounds;
    if (bound.right <= bound.left || bound.bottom <= bound.top)
        return false;
    return clip.left > bound.left || clip.top > bound.top || clip.right < bound.right || clip.bottom < bound.bottom;
}

inline EdgeSummonVerdict EvaluateMouseEdgeSummon(const EdgeSummonInput& in)
{
    // Layer 0: hard pointer/cursor blocks.
    if (!in.cursorShowing || in.cursorConfined || in.buttonDownOrCaptured)
        return EdgeSummonVerdict::Blocked;
    // Layer 1: exclusive D3D, non-allowlisted topmost cover, or fullscreen app policy.
    if (in.exclusiveD3d || in.topmostNonAllowlistedCover)
        return EdgeSummonVerdict::Blocked;
    if (!in.hasFullscreenWindow)
        return EdgeSummonVerdict::Immediate;
    if (in.fullscreenIsGame || !in.fullscreenAllowlisted)
        return EdgeSummonVerdict::Blocked;
    return EdgeSummonVerdict::Dwell;
}

inline bool EdgeDwellSatisfied(EdgeSummonVerdict verdict, EdgeDwellState& state, ULONGLONG nowMs, ULONGLONG dwellMs = kFullscreenEdgeDwellMs)
{
    if (verdict == EdgeSummonVerdict::Blocked) {
        state.Reset();
        return false;
    }
    if (verdict == EdgeSummonVerdict::Immediate) {
        state.Reset();
        return true;
    }
    if (!state.active) {
        state.active = true;
        state.sinceMs = nowMs;
        return false;
    }
    return nowMs >= state.sinceMs && (nowMs - state.sinceMs) >= dwellMs;
}

// True when `exePathOrStem` is in the fullscreen mouse-edge-summon allowlist (browsers + ChatGPT).
bool IsEdgeSummonAllowlistedExe(std::wstring_view exePathOrStem);
// True when `cls` is an interactive remote-desktop top connection bar (`BBarWindowClass`).
bool IsRemoteDesktopConnectionBarClass(std::wstring_view cls);
// True when `cls` identifies a Remote Desktop client container or floating top bar.
bool IsRemoteDesktopClass(std::wstring_view cls);
// True when `exePathOrStem` identifies a Windows Remote Desktop client (`mstsc`, `msrdc`, `msrdcw`).
bool IsRemoteDesktopExe(std::wstring_view exePathOrStem);
// True when `window` is a non-game window owned by an allowlisted fullscreen edge-summon executable.
bool IsEdgeSummonAllowlistedWindow(HWND window);
// Entry gate for mouse edge hover summon (Layers 0 + 1). Sets `*requireDwell = true` when
// an allowlisted fullscreen window is active on `monitor` (Layer 2).
bool AllowsMouseEdgeSummon(HMONITOR monitor, bool* requireDwell = nullptr);
// True when an extended window style marks a click-through layered overlay.
constexpr bool IsClickThroughLayered(LONG_PTR ex) { return (ex & WS_EX_TRANSPARENT) != 0 && (ex & WS_EX_LAYERED) != 0; }
// True when DWM reports the window as cloaked (e.g. on another virtual desktop).
bool IsCloakedWindow(HWND window);
// True when `r` covers the entire monitor containing `window`.
bool CoversMonitor(HWND window, const RECT& r);
// True when a foreign topmost window is a menu, tooltip, shell surface, or click-through overlay
// that Atrium's bars stay behind.
bool ShouldIgnoreTopmostOverlayWindow(std::wstring_view cls, LONG_PTR style, LONG_PTR exStyle, bool isForeground, bool ownerIsForeground,
                                      bool coversMonitor = false);
// This window fills its whole screen (a game, a video, F11; maximized fills only the work area).
bool FillsScreen(HWND window);
bool FilterTasksOnDisplay(const std::wstring& mode, bool primary);
std::vector<TaskItem> TaskItemsForDisplay(const std::vector<TaskItem>& items, const std::wstring& mode, bool primary, HMONITOR monitor, HWND foreground,
                                          const std::function<HMONITOR(HWND)>& monitorOf);

} // namespace atrium
