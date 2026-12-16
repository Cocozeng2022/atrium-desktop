// TaskModel launch, activation, window restore, termination, and Windows pin import actions.

#include "shell/task_model_impl.h"
#include "shell/games.h"
#include "shell/messengers.h"
#include "shell/task_rules.h"

#include "log.h"

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace atrium {

namespace {

TaskModel::WindowStep g_minimizing, g_restoring; // SetWindowSteps

constexpr UINT_PTR kRestoreTimerId = 0xA702;
constexpr UINT kRestorePollMs = 50, kRestoreWaitMs = 2000;

struct ComScope {
    bool owned;
    explicit ComScope(DWORD flags = COINIT_APARTMENTTHREADED) : owned(SUCCEEDED(CoInitializeEx(nullptr, flags))) {}
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    ~ComScope()
    {
        if (owned)
            CoUninitialize();
    }
};

} // namespace

void TaskModel::Impl::Launch(const std::wstring& key)
{
    const TaskItem* task = Find(key);
    if (task && !task->multipleWindows) {
        for (HWND window : task->windows)
            if (IsWindowVisible(window)) {
                BringToFront(window);
                return;
            }
        auto m = meta.find(key);
        // A chat app closed to its tray has a live process but no visible window, so the
        // visible-window filter above left an empty list. Restore its already-hidden main
        // window before trying the tray icon: OpenExisting() reports success as soon as a
        // tray click is sent, even when the app ignores it (icon unavailable / overflow
        // hidden - the observed stateHr=0x80040201 case), and that optimistic return would
        // skip this path and leave the bar icon just bouncing. Starting the app again
        // would open another account's login window.
        if (m != meta.end() && MessengerOfProgram(m->second.source.exePath) != Messenger::None && detail::ProcessRuns(m->second.source.exePath)) {
            const std::wstring& exe = m->second.source.exePath;
            if (HWND hidden = detail::FindHiddenMainWindowForExe(exe)) {
                Log(L"tasks: %s runs in tray: restoring its hidden window", PathFindFileNameW(exe.c_str()));
                ShowWindowAsync(hidden, IsIconic(hidden) ? SW_RESTORE : SW_SHOW);
                // Activate after the window is actually visible; a direct BringToFront here
                // would be skipped by its IsWindowVisible guard during the async show.
                if (restoreMsg)
                    PostMessageW(ui, restoreMsg, 0, reinterpret_cast<LPARAM>(hidden));
                else
                    BringToFront(hidden);
                return;
            }
            Log(L"tasks: %s runs, its tray icon not reached: not started again", PathFindFileNameW(exe.c_str()));
            return;
        }
        const uint32_t targetPid = task && task->pid ? task->pid : (m != meta.end() ? m->second.pid : 0);
        const std::wstring openTarget =
            (m != meta.end() && targetPid != 0 && (IsMultiInstanceMessenger(m->second.source.exePath) || IsMultiInstanceMessenger(m->second.source.aumid))) ?
                InstanceTaskKey(m->second.source.exePath, targetPid) :
                (m != meta.end() ? m->second.source.exePath : std::wstring{});
        if (m != meta.end() && openExisting && Lower(PathFindFileNameW(m->second.source.exePath.c_str())) != L"explorer.exe" && openExisting(openTarget)) {
            // Its tray icon was clicked (an app running in the background). Most open their
            // window then; one that does not within a moment is started as its pin starts it
            // (a single-instance app then shows its window) instead of the click doing nothing (#15).
            // Never a chat app: WeChat, QQ and the like run several accounts side by side, and
            // starting one again opens another one's login window.
            if (auto plan = PlanFor(key); plan && MessengerOfProgram(m->second.source.exePath) == Messenger::None)
                fallback->Queue(std::move(plan), m->second.source.exePath);
            return;
        }
    }
    if (auto plan = PlanFor(key)) {
        auto m = meta.find(key);
        const std::wstring exe = m != meta.end() ? m->second.source.exePath : std::wstring{};
        const bool wasRunning = !exe.empty() && detail::ProcessRuns(exe);
        if (detail::ExecTaskLaunch(plan->file, plan->args, plan->dir, false) && wasRunning && MessengerOfProgram(exe) == Messenger::None)
            fallback->Queue(std::nullopt, exe);
    }
}

// How `key` is started: its pin's shortcut or program (a packaged program by its app id),
// else the running app's program or app id.
std::optional<detail::LaunchPlan> TaskModel::Impl::PlanFor(const std::wstring& key)
{
    auto pit = pinByKey.find(key);
    size_t pinIndex = pit != pinByKey.end() ? pit->second : pins.size();
    if (pinIndex == pins.size()) // duplicate pins carry a suffixed key
        for (size_t i = 0; i < pins.size(); ++i)
            if (pins[i].key == key)
                pinIndex = i;
    auto mit = meta.find(key);
    const std::wstring relaunch = mit != meta.end() ? mit->second.relaunchCommand : std::wstring{};
    if (pinIndex < pins.size())
        return detail::BuildLaunchPlan(&pins[pinIndex].app, {}, {}, key, relaunch);
    if (mit == meta.end()) {
        Log(L"tasks: launch of unknown item %s", key.c_str());
        return std::nullopt;
    }
    return detail::BuildLaunchPlan(nullptr, mit->second.source.aumid, mit->second.source.exePath, key, relaunch);
}

void TaskModel::Impl::Minimize(HWND h)
{
    if (!g_minimizing || !g_minimizing(h, [h] { detail::SendTaskSysCommand(h, SC_MINIMIZE); }))
        detail::SendTaskSysCommand(h, SC_MINIMIZE);
}

void TaskModel::Impl::BringToFront(HWND h, bool allowStep)
{
    // A closed-to-tray window must be restored by its app, not by the task switcher.
    if (!IsWindowVisible(h))
        return;
    if (allowStep && IsIconic(h) && g_restoring && g_restoring(h, [h] { Raise(h); }))
        return;
    Raise(h);
}

void TaskModel::Impl::DeferActivate(HWND h)
{
    std::erase_if(pendingRestores, [h](const PendingRestore& p) { return p.window == h; });
    pendingRestores.push_back({h, GetTickCount64() + kRestoreWaitMs});
    ProcessPendingRestores();
}

void TaskModel::Impl::ProcessPendingRestores()
{
    const auto ready = TakeRestored(pendingRestores, GetTickCount64(), [](HWND h) {
        RECT r{};
        return ClassifyWindowShow(IsWindow(h) != FALSE, IsWindowVisible(h) != FALSE, IsIconic(h) != FALSE, GetWindowRect(h, &r) && AtMinimizedSpot(r));
    });
    if (pendingRestores.empty() && restoreTimerArmed) {
        KillTimer(ui, kRestoreTimerId);
        restoreTimerArmed = false;
    } else if (!pendingRestores.empty() && !restoreTimerArmed && SetTimer(ui, kRestoreTimerId, kRestorePollMs, nullptr)) {
        restoreTimerArmed = true;
    }
    for (HWND h : ready)
        Raise(h);
}

void TaskModel::Impl::EnqueuePendingClose(HWND window, DWORD pid, bool wasVisible, bool wasIconic)
{
    std::erase_if(pendingCloses, [window](const PendingClose& p) { return p.window == window; });
    const ULONGLONG now = GetTickCount64();
    pendingCloses.push_back({window, pid, now + 240, wasVisible, wasIconic});
    ULONGLONG minDelay = 250;
    for (const PendingClose& p : pendingCloses)
        minDelay = std::min(minDelay, p.deadlineMs > now ? (p.deadlineMs - now) : 1);
    if (SetTimer(ui, kCloseFallbackTimerId, static_cast<UINT>(std::clamp<ULONGLONG>(minDelay, 1, 250)), nullptr))
        closeTimerArmed = true;
}

void TaskModel::Impl::ProcessPendingCloses()
{
    if (closeTimerArmed) {
        KillTimer(ui, kCloseFallbackTimerId);
        closeTimerArmed = false;
    }
    const ULONGLONG now = GetTickCount64();
    std::vector<PendingClose> expired;
    std::erase_if(pendingCloses, [&](const PendingClose& p) {
        if (now < p.deadlineMs)
            return false;
        expired.push_back(p);
        return true;
    });
    for (const PendingClose& p : expired) {
        if (!IsWindow(p.window))
            continue;
        DWORD currentPid = 0;
        GetWindowThreadProcessId(p.window, &currentPid);
        if (p.pid == 0 || currentPid != p.pid)
            continue;
        if ((IsWindowVisible(p.window) != FALSE) != p.wasVisible)
            continue;
        if (!IsWindowEnabled(p.window))
            continue;
        if (GetLastActivePopup(p.window) != p.window)
            continue;
        if (const HWND enabledPopup = GetWindow(p.window, GW_ENABLEDPOPUP); enabledPopup != nullptr && enabledPopup != p.window)
            continue;
        if (!p.wasIconic && IsIconic(p.window))
            continue;
        if (IsHungAppWindow(p.window))
            continue;
        const LONG_PTR style = GetWindowLongPtrW(p.window, GWL_STYLE);
        const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
        UINT scState = UINT(-1);
        if ((style & WS_SYSMENU) != 0 && hasCaption)
            if (HMENU sysMenu = GetSystemMenu(p.window, FALSE))
                scState = GetMenuState(sysMenu, SC_CLOSE, MF_BYCOMMAND);
        if (DecideCloseWindow(style, hasCaption, false, scState) == CloseAction::SkipDisabled)
            continue;
        Log(L"tasks: SC_CLOSE had no effect on %p; falling back to WM_CLOSE", p.window);
        PostMessageW(p.window, WM_CLOSE, 0, 0);
    }
    if (!pendingCloses.empty()) {
        ULONGLONG minDelay = 250;
        for (const PendingClose& p : pendingCloses)
            minDelay = std::min(minDelay, p.deadlineMs > now ? (p.deadlineMs - now) : 1);
        if (SetTimer(ui, kCloseFallbackTimerId, static_cast<UINT>(std::clamp<ULONGLONG>(minDelay, 1, 250)), nullptr))
            closeTimerArmed = true;
    }
}

void TaskModel::Impl::Raise(HWND h)
{
    Impl* self = g_self;
    detail::RaiseTaskWindow(
        h, self ? self->ui : nullptr, self ? self->restoreMsg : 0,
        [self](HWND target) {
            if (self)
                self->DeferActivate(target);
        },
        [self](HWND target) { return self && std::ranges::any_of(self->pendingRestores, [target](const PendingRestore& p) { return p.window == target; }); });
}

void TaskModel::Impl::FinishExplorerLaunch()
{
    const TaskItem* task = Find(L"microsoft.windows.explorer");
    const HWND folder = task && task->windows.size() == 1 ? task->windows.front() : nullptr;
    if (!explorerFocus.Take(ForegroundRoot(), folder, GetTickCount64()))
        return;
    wchar_t cls[64]{};
    if (GetClassNameW(folder, cls, ARRAYSIZE(cls)) && wcscmp(cls, L"CabinetWClass") == 0 && !IsIconic(folder))
        BringToFront(folder);
}

void TaskModel::Impl::Activate(const std::wstring& key, HMONITOR monitor)
{
    explorerFocus = {};
    const TaskItem* t = Find(key);
    auto windows = t ? t->windows : std::vector<HWND>{};
    std::erase_if(windows, [](HWND h) { return !IsWindowVisible(h); });
    FilterWindowsToMonitor(windows, monitor);
    if (windows.empty()) {
        // Only an ordinary click with no existing folder on any monitor (#418).
        if (t && t->pinned && t->windows.empty() && key == L"microsoft.windows.explorer" && pins[static_cast<size_t>(t->pinIndex)].plainExplorer)
            explorerFocus = {ForegroundRoot(), GetTickCount64() + kRestoreWaitMs};
        Launch(key);
        return;
    }
    HWND fg = ForegroundRoot();
    bool inGroup = fg && std::ranges::find(windows, fg) != windows.end();
    if (windows.size() == 1) {
        HWND w = windows[0];
        // A game filling its screen stays up: the bar over it (the Win key) never sends it down.
        if (inGroup && !IsIconic(w) && GameInFront(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST)))
            Log(L"tasks: %p is a game in front: not minimized", w);
        else if (inGroup && !IsIconic(w))
            Minimize(w);
        else
            BringToFront(w);
        return;
    }
    // Windows are most-recently-active first: the last one is the next in turn.
    BringToFront(inGroup ? windows.back() : windows.front());
}

std::vector<AppProcessIdentity> TaskModel::Impl::TerminationTargets(const std::wstring& key) const
{
    const auto found = meta.find(key);
    if (found == meta.end())
        return {};
    if (!found->second.processTargets.empty())
        return found->second.processTargets;
    const bool isMulti =
        IsMultiInstanceMessenger(key) || IsMultiInstanceMessenger(found->second.source.exePath) || IsMultiInstanceMessenger(found->second.source.aumid);
    if (found->second.pid == 0 && isMulti)
        return {};
    // Pinned apps can keep running in the tray after their last window closes.
    return {{found->second.source.exePath, found->second.source.aumid, found->second.pid}};
}

std::vector<AppProcessIdentity> TaskModel::AudioTargets(const std::wstring& key) const
{
    const auto found = impl_->meta.find(key);
    if (found == impl_->meta.end() || found->second.webApp)
        return {};
    auto targets = impl_->TerminationTargets(key);
    // The same shared-host exclusion applies to audio: never select all of Explorer's sessions.
    std::erase_if(targets, [](const AppProcessIdentity& target) { return !CanTerminateApp(target); });
    return targets;
}

std::wstring TaskModel::Impl::PinTarget(const std::wstring& key) const
{
    auto m = meta.find(key);
    return m == meta.end() ? std::wstring{} : m->second.source.pinPath;
}

PinnedApp TaskModel::Impl::PinFor(const std::wstring& key) const
{
    const TaskItem* t = Find(key);
    auto m = meta.find(key);
    if (!t || m == meta.end())
        return {};
    if (!m->second.relaunchCommand.empty()) {
        std::wstring path, args;
        if (SplitCommandLine(m->second.relaunchCommand, path, args))
            return PinnedApp{t->name, path, args, m->second.source.aumid};
    }
    return PinnedApp{t->name, m->second.source.exePath, {}, m->second.source.aumid};
}

// Exe that starts the item, unless it is a packaged app (those are only
// started through their AUMID).
std::wstring TaskModel::Impl::DesktopExe(const std::wstring& key) const
{
    auto m = meta.find(key);
    return (m == meta.end() || m->second.source.exePath.empty() || detail::IsPackagedPath(m->second.source.exePath)) ? std::wstring() :
                                                                                                                       m->second.source.exePath;
}

std::wstring TaskModel::Impl::Aumid(const std::wstring& key) const
{
    auto m = meta.find(key);
    return m == meta.end() ? std::wstring() : m->second.source.aumid;
}

bool TaskModel::Impl::Show(const std::wstring& key, DWORD pid)
{
    const TaskItem* t = Find(key);
    if (t && !t->windows.empty()) {
        if (pid == 0)
            return t->active ? true : (BringToFront(t->windows.front()), true);
        for (DWORD winPid = 0; HWND h : t->windows)
            if (GetWindowThreadProcessId(h, &winPid) && winPid == pid)
                return BringToFront(h), true;
    }
    if (pid != 0) {
        const std::wstring base = BaseTaskKey(key);
        for (const TaskItem& item : items) {
            if (BaseTaskKey(item.key) != base)
                continue;
            for (DWORD winPid = 0; HWND h : item.windows)
                if (GetWindowThreadProcessId(h, &winPid) && winPid == pid)
                    return BringToFront(h), true;
        }
    }
    return false;
}

void TaskModel::Impl::MoveRunning(const std::wstring& key, int to)
{
    auto it = std::ranges::find(order, key);
    if (it == order.end())
        return;
    order.erase(it);
    order.insert(order.begin() + std::clamp<std::ptrdiff_t>(to, 0, static_cast<std::ptrdiff_t>(order.size())), key);
    if (Rebuild()) {
        notify = true;
        ArmTimer();
    }
}

bool TaskModel::Impl::OpenFiles(const std::wstring& key, const std::vector<std::wstring>& files) const
{
    return detail::OpenFilesWithTaskApp(DesktopExe(key), Aumid(key), files);
}

bool AllowsMultipleWindows(const PinnedApp& app)
{
    if (app.multipleWindows)
        return *app.multipleWindows;
    if (IsWebApp(app.aumid, app.args))
        return false;
    std::wstring exe = Lower(FileStem(app.path));
    return exe == L"explorer" || Lower(app.aumid) == L"microsoft.windows.explorer" || exe == L"chrome" || exe == L"msedge" || exe == L"firefox" ||
           exe == L"brave" || exe == L"opera" || exe == L"vivaldi" || exe == L"chromium";
}

void TaskModel::ActivateWindow(HWND window)
{
    if (IsWindow(window))
        Impl::BringToFront(window);
}

void TaskModel::ActivateWindowDirect(HWND window)
{
    if (IsWindow(window))
        Impl::BringToFront(window, false);
}

void TaskModel::SetWindowSteps(WindowStep minimizing, WindowStep restoring)
{
    g_minimizing = std::move(minimizing);
    g_restoring = std::move(restoring);
}

bool TaskModel::CloseWindow(HWND window)
{
    if (!IsWindow(window)) {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return false;
    }
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    const bool hung = IsHungAppWindow(window) != FALSE;
    UINT scCloseState = UINT(-1);
    if ((style & WS_SYSMENU) != 0 && hasCaption && !hung) {
        if (HMENU sysMenu = GetSystemMenu(window, FALSE))
            scCloseState = GetMenuState(sysMenu, SC_CLOSE, MF_BYCOMMAND);
    }
    const CloseWindowDecision decision = DecideCloseWindow(style, hasCaption, hung, scCloseState);
    if (decision == CloseAction::SkipDisabled)
        return false;
    auto postClose = [&](UINT msg, WPARAM wp) {
        if (PostMessageW(window, msg, wp, 0))
            return true;
        const DWORD error = GetLastError();
        Log(L"tasks: window close request failed for %p (%lu)", window, error);
        return false;
    };
    if (decision == CloseAction::SendWmClose)
        return postClose(WM_CLOSE, 0);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    const bool wasVisible = IsWindowVisible(window) != FALSE;
    const bool wasIconic = IsIconic(window) != FALSE;
    if (!postClose(WM_SYSCOMMAND, SC_CLOSE))
        return false;
    if (Impl::g_self && Impl::g_self->ui && GetWindowThreadProcessId(Impl::g_self->ui, nullptr) == GetCurrentThreadId())
        Impl::g_self->EnqueuePendingClose(window, pid, wasVisible, wasIconic);
    return true;
}

std::vector<PinnedApp> TaskModel::ImportWindowsPins()
{
    std::vector<PinnedApp> pins;
    ComScope com;
    PWSTR base = nullptr;
    const std::wstring dir = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &base)) && base ?
                                 std::wstring(base) + L"\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar" :
                                 std::wstring{};
    CoTaskMemFree(base);
    WIN32_FIND_DATAW fd{};
    HANDLE find = !dir.empty() ? FindFirstFileW((dir + L"\\*.lnk").c_str(), &fd) : INVALID_HANDLE_VALUE;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                PinnedApp p{fd.cFileName, dir + L"\\" + fd.cFileName};
                if (p.name.size() > 4)
                    p.name.resize(p.name.size() - 4);
                std::wstring target;
                detail::ReadTaskLink(p.path, target, p.aumid);
                pins.push_back(std::move(p));
            }
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    return pins;
}

} // namespace atrium
