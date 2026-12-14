#include "notice_actions.h"

#include "desktop_helpers.h"
#include "localization.h"
#include "log.h"
#include "shell/shell_icon.h"
#include "shell/shell_launch.h"
#include "shell/task_model.h"
#include "shell/tray_model.h"
#include "shell/wechat_source.h"
#include "ui/notifications.h"
#include "win32_path.h"

#include <shlwapi.h>

#include <algorithm>
#include <array>
#include <cwctype>

namespace atrium {

namespace {

constexpr std::wstring_view kTraeCnId = L"bytedance.traecn";

std::wstring StemOf(const std::wstring& s)
{
    std::wstring v = FoldCase(s);
    if (const size_t bang = v.find(L'!'); bang != std::wstring::npos)
        v.resize(bang);
    v = v.substr(v.find_last_of(L"\\/") + 1);
    return (v.size() > 4 && v.ends_with(L".exe")) ? v.substr(0, v.size() - 4) : v;
}

std::wstring_view NoticeAumidView(const Notice& n)
{
    if (!n.appId.empty())
        return n.appId;
    if (n.action.starts_with(L"app:"))
        return std::wstring_view(n.action).substr(4);
    return {};
}

DWORD TrayIconPidOf(const TrayIcon& icon) { return icon.pid ? icon.pid : tray::RecordPid(icon.recordId); }

bool HasMultipleMatchingTrayPids(const std::vector<TrayIcon>& icons, const Notice& n)
{
    DWORD first = 0;
    for (const TrayIcon& icon : icons) {
        if (!TrayIconMatchesNotice(icon, n))
            continue;
        const DWORD pid = TrayIconPidOf(icon);
        if (pid == 0)
            continue;
        if (first == 0)
            first = pid;
        else if (pid != first)
            return true;
    }
    return false;
}

std::optional<TrayIcon> TrayIconOf(const TrayModel* tray, const Notice& n, bool allowOtherPid = true)
{
    if (!tray)
        return std::nullopt;
    const auto icons = tray->Icons();
    if (!n.trayHostKey.empty())
        for (const TrayIcon& icon : icons)
            if (icon.hostKey == n.trayHostKey)
                return icon;
    if (n.pid != 0) {
        for (const TrayIcon& icon : icons)
            if (TrayIconPidOf(icon) == n.pid && TrayIconMatchesNotice(icon, n))
                return icon;
        if (!allowOtherPid)
            return std::nullopt;
    }
    const bool multipleMatchingPids = n.pid != 0 && HasMultipleMatchingTrayPids(icons, n);
    std::optional<TrayIcon> firstMatch;
    for (const TrayIcon& icon : icons) {
        if (!TrayIconMatchesNotice(icon, n))
            continue;
        if (n.pid != 0) {
            const DWORD iconPid = TrayIconPidOf(icon);
            if (iconPid != 0 && iconPid != n.pid && multipleMatchingPids)
                continue;
        }
        if (icon.flashing)
            return icon;
        if (!firstMatch)
            firstMatch = icon;
    }
    return firstMatch;
}

bool SameAppItem(const TaskItem& t, const PinnedApp& pin, const std::wstring& key, Messenger m, const TaskModel* tasks)
{
    if (!key.empty() && (t.key == key || (!pin.aumid.empty() && FoldCase(pin.aumid) == key) || (!pin.path.empty() && FoldCase(pin.path) == key) ||
                         (tasks && t.key.find(L"_crx_") == std::wstring::npos && NoticeMatchesExecutable(key, tasks->FileLocation(t.key)))))
        return true;
    const std::wstring aumid = FoldCase(!pin.aumid.empty() ? pin.aumid : t.key);
    return m != Messenger::None && (MessengerOfProgram(pin.path) == m || MessengerOfProgram(t.key) == m || MessengerOfNotice(L"windows", t.name, aumid) == m ||
                                    (m == Messenger::QQ && (aumid.find(L"tencentqq") != std::wstring::npos || aumid.find(L".qq") != std::wstring::npos ||
                                                            aumid.find(L"qqdesktop") != std::wstring::npos || aumid.find(L"qqnt") != std::wstring::npos)));
}

bool LaunchNoticeApp(const std::wstring& aumid)
{
    AllowSetForegroundWindow(ASFW_ANY);
    const bool isDrivePath = aumid.size() > 2 && aumid[1] == L':';
    LaunchRequest req;
    req.target = aumid;
    req.verb = L"open";
    req.kind = isDrivePath ? LaunchTargetKind::Executable : LaunchTargetKind::AppUserModelId;
    req.privilege = LaunchPrivilege::ShellDefault;
    return ShellLaunch(req).outcome == LaunchOutcome::Succeeded;
}

// An app closed to its tray icon ignores a bare activation of its AUMID: show its hidden main
// window instead (#160, EffishMail).
bool ShowHiddenAppWindow(const std::wstring& exe, DWORD pid = 0)
{
    const HWND h = exe.empty() ? nullptr : detail::FindHiddenMainWindowForExe(exe, pid);
    if (!h)
        return false;
    ShowWindowAsync(h, IsIconic(h) ? SW_RESTORE : SW_SHOW);
    TaskModel::ActivateWindow(h);
    Log(L"notify: showed the hidden window of %s", PathFindFileNameW(exe.c_str()));
    return true;
}

} // namespace

bool TrayIconMatchesNotice(const TrayIcon& icon, const Notice& n)
{
    if (!n.trayHostKey.empty() && icon.hostKey == n.trayHostKey)
        return true;
    const std::wstring noticeAumid(NoticeAumidView(n));
    const std::wstring noticeFamily = ExtractPackageFamilyName(noticeAumid);
    const std::wstring iconFamily = !icon.packageFamily.empty()                 ? FoldCase(icon.packageFamily) :
                                    (icon.trustedIdentity && !icon.exe.empty()) ? ExtractPackageFamilyName(icon.exe) :
                                                                                  std::wstring{};
    if (!noticeFamily.empty() && !iconFamily.empty() && noticeFamily == iconFamily)
        return true;
    const std::wstring a = StemOf(n.app), b = StemOf(noticeAumid);
    const std::wstring stem = (icon.trustedIdentity && !icon.exe.empty()) ? StemOf(icon.exe) : std::wstring{};
    const std::wstring tip = FoldCase(TrayModel::Title(icon.tip));
    return std::ranges::any_of(std::array<const std::wstring*, 2>{&a, &b}, [&](const std::wstring* ptr) {
        const std::wstring& name = *ptr;
        return name.size() >= 2 && ((!stem.empty() && stem == name) || (tip.starts_with(name) && (tip.size() == name.size() || !iswalnum(tip[name.size()]))));
    });
}

bool ShouldOpenSystemNotificationCenter(std::wstring_view source, std::wstring_view appId)
{
    if (source != L"windows" || appId.empty())
        return false;
    const std::wstring folded = FoldCase(std::wstring(appId));
    return folded.find(L"screensketch") != std::wstring::npos || folded.find(L"screenclippinghost") != std::wstring::npos;
}

bool NoticeMatchesExecutable(std::wstring_view foldedAppId, const std::wstring& exe)
{
    if (foldedAppId.empty() || exe.empty())
        return false;
    const auto path = FoldCase(exe);
    if (path == foldedAppId)
        return true;
    const std::wstring_view file = PathFindFileNameW(path.c_str());
    // Edge / Chrome web-notification AUMIDs carry profile or MSIX suffixes; match the
    // running browser executable so clicking a toast focuses the existing window (#452).
    if (foldedAppId.find(L"_crx_") == std::wstring_view::npos) {
        if (file == L"msedge.exe" && (foldedAppId == L"msedge" || foldedAppId.starts_with(L"msedge.") || foldedAppId.starts_with(L"microsoft.microsoftedge")))
            return true;
        if (file == L"chrome.exe" && (foldedAppId == L"chrome" || foldedAppId.starts_with(L"chrome.")))
            return true;
    }
    if (foldedAppId.find_first_of(L"\\/!") != std::wstring_view::npos)
        return false;
    // Portable apps may use the executable stem (#367). TRAE CN's toast ID differs
    // from the running program and its project window may have no AppID (#305).
    if (foldedAppId == kTraeCnId && file == L"trae cn.exe")
        return true;
    return (file.ends_with(L".exe") ? file.substr(0, file.size() - 4) : file) == foldedAppId;
}

NoticeAppRoute ChooseNoticeAppRoute(const NoticeAppRouteInput& in, std::wstring_view foldedAppId)
{
    if (in.openSystemNotificationCenter)
        return NoticeAppRoute::OpenSystemNotificationCenter;
    if (in.hasMatchingTitleWindow)
        return NoticeAppRoute::ActivateTitleWindow;
    if (in.isWeChatChat)
        return NoticeAppRoute::WeChatOpenChat;
    if (in.hasAppWindow && foldedAppId == kTraeCnId)
        return NoticeAppRoute::ShowAppWindow;
    if (in.hasTrayIcon && (in.trayFlashing || !in.hasAppWindow))
        return NoticeAppRoute::ClickTrayIcon;
    return in.hasAppWindow ? NoticeAppRoute::ShowAppWindow : (in.isPackagedAumid ? NoticeAppRoute::ActivateAumid : NoticeAppRoute::ShellOpen);
}

std::pair<std::wstring, HWND> FindAppTarget(const TaskModel* tasks, const std::wstring& key, Messenger messenger, const std::wstring& title, DWORD pid = 0,
                                            bool allowPidFallback = true)
{
    if (!tasks)
        return {};
    const auto snapshot = tasks->Snapshot(true);
    auto search = [&](DWORD targetPid) -> std::pair<std::wstring, HWND> {
        std::wstring appTaskKey;
        HWND titleHwnd = nullptr;
        for (const TaskItem& t : snapshot) {
            if (t.windows.empty() || !SameAppItem(t, tasks->PinFor(t.key), key, messenger, tasks))
                continue;
            for (HWND h : t.windows) {
                DWORD winPid = 0;
                if (targetPid != 0 && (!GetWindowThreadProcessId(h, &winPid) || winPid != targetPid))
                    continue;
                if (appTaskKey.empty())
                    appTaskKey = t.key;
                wchar_t buf[512]{};
                // InternalGetWindowText never sends WM_GETTEXT, so a hung window cannot block the UI thread.
                if (!title.empty() && !titleHwnd && InternalGetWindowText(h, buf, ARRAYSIZE(buf)) > 0 && buf == title)
                    titleHwnd = h;
            }
        }
        return {appTaskKey, titleHwnd};
    };
    auto res = search(pid);
    if (res.first.empty() && pid != 0 && messenger != Messenger::None && allowPidFallback)
        res = search(0);
    return res;
}

bool ShowNoticeAppTarget(TaskModel* tasks, const std::wstring& key, DWORD pid, bool allowPidFallback = true)
{
    if (key.empty() || !tasks)
        return false;
    return tasks->Show(key, pid) || (pid != 0 && allowPidFallback && tasks->Show(key, 0));
}

void ActivateWeChatChat(const NoticeActionEnv& env, const Notice& n, const std::wstring& aumid, const std::wstring& appTaskKey, bool allowPidFallback,
                        const std::optional<TrayIcon>& trayIcon)
{
    if (!ShowNoticeAppTarget(env.tasks, appTaskKey, n.pid, allowPidFallback)) {
        if (trayIcon && env.tray) {
            AllowSetForegroundWindow(ASFW_ANY);
            env.tray->OpenIcon(*trayIcon);
        } else if (env.tray && env.tray->OpenExisting(aumid, n.pid, allowPidFallback)) {
            // Opened the matching existing tray session.
        } else if (n.pid != 0 && !allowPidFallback) {
            ShowHiddenAppWindow(aumid, n.pid);
        } else {
            LaunchNoticeApp(aumid);
        }
    }
    if (env.wechat)
        env.wechat->OpenChat(n.title, n.pid);
}

bool RunNoticeAction(const NoticeActionEnv& env, const Notice& n)
{
    if (n.action == L"settings:updates")
        return env.openSettings ? (env.openSettings(L"about"), true) : true;
    if (n.action.starts_with(L"uri:")) {
        LaunchRequest req;
        req.target = n.action.substr(4);
        req.verb = L"open";
        req.kind = LaunchTargetKind::Uri;
        req.privilege = LaunchPrivilege::ShellDefault;
        return ShellLaunch(req).outcome == LaunchOutcome::Succeeded;
    }
    if (!n.action.starts_with(L"app:"))
        return true;

    const std::wstring aumid = n.action.substr(4);
    const Messenger messenger = MessengerOfNotice(n.source, n.app, n.appId);
    const std::wstring foldedAumid = FoldCase(aumid);
    const bool wechatReadingOwnPid = n.pid != 0 && messenger == Messenger::WeChat && env.wechat && env.wechat->ReadingPid(n.pid);
    const auto exactTarget = n.pid != 0 ? FindAppTarget(env.tasks, foldedAumid, messenger, n.title, n.pid, false) : std::pair<std::wstring, HWND>{};
    const std::optional<TrayIcon> trayIcon = TrayIconOf(env.tray, n, exactTarget.first.empty() && !wechatReadingOwnPid);
    const DWORD trayIconPid = trayIcon ? (trayIcon->pid ? trayIcon->pid : tray::RecordPid(trayIcon->recordId)) : 0;
    const bool ownInstance = n.pid != 0 && ((trayIcon && trayIconPid == n.pid) || wechatReadingOwnPid);
    const bool allowPidFallback = !ownInstance;
    const auto [appTaskKey, titleHwnd] = !exactTarget.first.empty() ? exactTarget :
                                         allowPidFallback           ? FindAppTarget(env.tasks, foldedAumid, messenger, n.title, n.pid, true) :
                                                                      exactTarget;
    const bool openSystemCenter = ShouldOpenSystemNotificationCenter(n.source, n.appId.empty() ? aumid : n.appId);
    switch (ChooseNoticeAppRoute({titleHwnd != nullptr, n.source == L"wechat" && (n.title != Tr(L"New message") || !n.body.empty()), trayIcon.has_value(),
                                  trayIcon && trayIcon->flashing, !appTaskKey.empty(), aumid.find(L'!') != std::wstring::npos, openSystemCenter},
                                 foldedAumid)) {
    case NoticeAppRoute::OpenSystemNotificationCenter: SendWinShortcut('N'); return true;
    case NoticeAppRoute::ActivateTitleWindow: TaskModel::ActivateWindow(titleHwnd); return true;
    case NoticeAppRoute::WeChatOpenChat: ActivateWeChatChat(env, n, aumid, appTaskKey, allowPidFallback, trayIcon); return true;
    case NoticeAppRoute::ClickTrayIcon:
        if (trayIcon && env.tray) {
            AllowSetForegroundWindow(ASFW_ANY);
            // A non-hosted MSIX record-only icon (overflow closed, no live UIA runtimeId) cannot be
            // clicked directly without popping Explorer's overflow; activate its AUMID first instead.
            if (trayIcon->hostKey.empty() && trayIcon->runtimeId.empty() && !trayIcon->flashing && aumid.find(L'!') != std::wstring::npos &&
                (ShowHiddenAppWindow(trayIcon->exe) || LaunchNoticeApp(aumid)))
                return true;
            env.tray->OpenIcon(*trayIcon);
        }
        return true;
    case NoticeAppRoute::ShowAppWindow: ShowNoticeAppTarget(env.tasks, appTaskKey, n.pid, allowPidFallback); return true;
    case NoticeAppRoute::ActivateAumid:
    case NoticeAppRoute::ShellOpen: return (trayIcon && ShowHiddenAppWindow(trayIcon->exe)) || LaunchNoticeApp(aumid);
    }
    return true;
}

namespace {

IconImage ResolveSelfNoticeIcon(int iconPx)
{
    static IconImage selfIcon;
    static bool selfLoaded = false;
    if (!selfLoaded) {
        selfLoaded = true;
        wchar_t exe[MAX_PATH * 2]{};
        if (GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe))) > 0)
            LoadAtriumIcon(exe, iconPx, selfIcon);
    }
    return selfIcon;
}

IconImage ResolveAumidNoticeIcon(const std::wstring& aumid, int iconPx)
{
    if (aumid.empty())
        return {};
    IconImage img;
    if (aumid.size() > 2 && aumid[1] == L':' && LoadEmbeddedExeIconSafe(aumid, iconPx, img))
        return ApplySquircleMaskIfFullBleed(img);
    if (aumid.find(L'!') != std::wstring::npos && LoadUnplatedPackageIcon(aumid, iconPx, img))
        return ApplySquircleMaskIfFullBleed(img);
    return {};
}

const TaskItem* FindNoticeTaskItem(const std::vector<TaskItem>& snapshot, TaskModel& tasks, const std::wstring& foldedAumid, const std::wstring& foldedApp,
                                   Messenger messenger)
{
    const TaskItem* best = nullptr;
    for (const TaskItem& t : snapshot) {
        if (SameAppItem(t, tasks.PinFor(t.key), foldedAumid, messenger, &tasks)) {
            best = &t;
            if (!t.windows.empty())
                return best;
        }
    }
    if (best || foldedApp.empty())
        return best;
    for (const TaskItem& t : snapshot) {
        if (FoldCase(t.name) == foldedApp) {
            best = &t;
            if (!t.windows.empty())
                return best;
        }
    }
    return best;
}

IconImage ResolveTaskNoticeIcon(TaskModel& tasks, const std::wstring& foldedAumid, const std::wstring& foldedApp, Messenger messenger, int iconPx)
{
    const auto snapshot = tasks.Snapshot(true);
    const TaskItem* matched = FindNoticeTaskItem(snapshot, tasks, foldedAumid, foldedApp, messenger);
    if (!matched)
        return {};
    if (IconImage icon = tasks.Icon(matched->key, iconPx); !icon.Empty())
        return ApplySquircleMaskIfFullBleed(icon);
    if (const std::optional<PinnedApp> pin = tasks.PinFor(matched->key)) {
        if (IconImage img = ResolveAumidNoticeIcon(pin->path, iconPx); !img.Empty())
            return img;
        if (IconImage img = ResolveAumidNoticeIcon(pin->aumid, iconPx); !img.Empty())
            return img;
    }
    return {};
}

IconImage ResolveTrayNoticeIcon(const TrayModel* tray, const Notice& n, int iconPx)
{
    const std::optional<TrayIcon> trayIcon = TrayIconOf(tray, n);
    if (!trayIcon)
        return {};
    IconImage img;
    if (trayIcon->trustedIdentity && !trayIcon->exe.empty() && LoadEmbeddedExeIconSafe(trayIcon->exe, iconPx, img))
        return ApplySquircleMaskIfFullBleed(img);
    if (trayIcon->image && !trayIcon->image->Empty())
        return ApplySquircleMaskIfFullBleed(FitToSquare(*trayIcon->image, iconPx));
    return {};
}

} // namespace

IconImage ResolveNoticeIcon(const NoticeActionEnv& env, const Notice& n)
{
    constexpr int kIconPx = 96;
    if (n.source == L"atrium" || n.source == L"atrium-update" || n.source == L"test" ||
        (n.appId.empty() && !n.app.empty() && _wcsicmp(n.app.c_str(), L"Atrium") == 0))
        return ResolveSelfNoticeIcon(kIconPx);

    const std::wstring aumid(NoticeAumidView(n));
    if (env.tasks) {
        const IconImage icon = ResolveTaskNoticeIcon(*env.tasks, FoldCase(aumid), FoldCase(n.app), MessengerOfNotice(n.source, n.app, n.appId), kIconPx);
        if (!icon.Empty())
            return icon;
    }
    if (IconImage icon = ResolveTrayNoticeIcon(env.tray, n, kIconPx); !icon.Empty())
        return icon;
    return ResolveAumidNoticeIcon(aumid, kIconPx);
}

bool IsMessengerTopWindowStyle(HWND h, Messenger m, bool requireVisibleNonIconic)
{
    if (!h || m == Messenger::None || GetWindow(h, GW_OWNER) != nullptr || (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0 || !IsWindowEnabled(h))
        return false;
    if (requireVisibleNonIconic ? (!IsWindowVisible(h) || IsIconic(h)) : (!IsWindowVisible(h) && !IsIconic(h)))
        return false;
    if (m == Messenger::Feishu) {
        wchar_t cls[64]{};
        wchar_t title[2]{};
        GetClassNameW(h, cls, int(std::size(cls)));
        if (wcscmp(cls, L"Chrome_WidgetWin_1") == 0 && InternalGetWindowText(h, title, 2) == 0) {
            RECT r{};
            if (GetWindowRect(h, &r)) {
                float s = float(GetDpiForWindow(h)) / 96.f;
                if (s <= 0)
                    s = 1;
                const float w = float(r.right - r.left) / s, hh = float(r.bottom - r.top) / s;
                if (w <= 520 && hh <= 260)
                    return false;
            }
        }
    }
    return true;
}

bool IsMessengerMainWindow(HWND h, Messenger m) { return IsMessengerTopWindowStyle(h, m, true); }

namespace {

bool HasOtherTrayMessengerPid(Messenger m, DWORD pid, const TrayModel& tray)
{
    return std::ranges::any_of(tray.Icons(), [&](const TrayIcon& icon) {
        const DWORD iconPid = icon.pid ? icon.pid : tray::RecordPid(icon.recordId);
        if (iconPid == 0 || iconPid == pid)
            return false;
        const Messenger im = MessengerOfProgram(icon.exe);
        return im == m || (im == Messenger::None && MessengerOfNotice(L"windows", TrayModel::Title(icon.tip), icon.packageFamily) == m);
    });
}

bool HasOtherTaskMessengerPid(Messenger m, DWORD pid, const TaskModel& tasks)
{
    for (const TaskItem& t : tasks.Snapshot(true)) {
        if (!SameAppItem(t, tasks.PinFor(t.key), {}, m, &tasks))
            continue;
        for (HWND h : t.windows) {
            DWORD winPid = 0;
            if (GetWindowThreadProcessId(h, &winPid) && winPid != 0 && winPid != pid)
                return true;
        }
    }
    return false;
}

bool HasOtherWindowMessengerPid(Messenger m, DWORD pid)
{
    struct Ctx {
        Messenger messenger;
        DWORD pid;
        bool found = false;
    } ctx{m, pid, false};
    EnumWindows(
        [](HWND h, LPARAM l) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(l);
            DWORD winPid = 0;
            if (!GetWindowThreadProcessId(h, &winPid) || winPid == 0 || winPid == c->pid)
                return TRUE;
            if (IsMessengerTopWindowStyle(h, c->messenger, false) && MessengerOfProgram(ProgramOf(h)) == c->messenger) {
                c->found = true;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

} // namespace

bool HasOtherMessengerMainPid(Messenger m, DWORD pid, const TrayModel* tray, const TaskModel* tasks, const WeChatSource* wechat)
{
    if (m == Messenger::None || pid == 0)
        return false;
    if (m == Messenger::WeChat && wechat && wechat->HasOtherPid(pid))
        return true;
    if (tray && HasOtherTrayMessengerPid(m, pid, *tray))
        return true;
    if (tasks && HasOtherTaskMessengerPid(m, pid, *tasks))
        return true;
    if (tasks || tray || (m == Messenger::WeChat && wechat))
        return false;
    return HasOtherWindowMessengerPid(m, pid);
}

bool WithdrawForegroundMessenger(MessengerAlerts& alerts, Notifications* notes, MessengerBadgeTracker* badges, WeChatSource* wechat, const TrayModel* tray,
                                 const TaskModel* tasks)
{
    const HWND fg = GetForegroundWindow();
    const HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
    DWORD fgPid = 0;
    if (root)
        GetWindowThreadProcessId(root, &fgPid);
    bool clearedBadge = false;
    if (const Messenger m = root ? MessengerOfProgram(ProgramOf(root)) : Messenger::None; m != Messenger::None) {
        const bool isolated = HasOtherMessengerMainPid(m, fgPid, tray, tasks, wechat);
        const DWORD clearPid = isolated ? fgPid : 0;
        alerts.Cancel(m, clearPid);
        if (notes)
            notes->Post(Notice{.source = InfoOf(m).key, .title = Tr(L"New message"), .unread = false, .pid = clearPid});
        if (IsMessengerMainWindow(root, m)) {
            if (badges)
                clearedBadge = badges->ClearOnForeground(m, clearPid);
            if (notes)
                notes->MarkMessengerRead(m, clearPid);
            if (m == Messenger::WeChat && wechat)
                wechat->OnForegroundChanged();
        }
    }
    return clearedBadge;
}

Notice BuildMessengerCardNotice(Messenger m, DWORD pid, const MessengerSourceMeta& meta)
{
    const MessengerInfo& info = InfoOf(m);
    Notice n;
    n.source = info.key;
    n.app = Tr(info.name);
    n.appId = meta.program;
    n.title = Tr(L"New message");
    n.pid = pid;
    n.trayHostKey = meta.hostKey;
    if (!meta.program.empty())
        n.action = L"app:" + meta.program;
    return n;
}

} // namespace atrium
