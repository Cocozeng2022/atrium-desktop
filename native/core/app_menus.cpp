#include "app_menus.h"

#include "bar_edge.h"
#include "desktop_helpers.h"
#include "host_messages.h"
#include "localization.h"
#include "log.h"
#include "posted.h"
#include "settings.h"
#include "settings_server.h"
#include "shell/folder_stacks.h"
#include "shell/jump_list.h"
#include "shell/quick_links.h"
#include "shell/shell_icon.h"
#include "shell/shell_launch.h"
#include "shell/shell_verbs.h"
#include "ui/stage_host.h"
#include "win32_path.h"

#include <objbase.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>

namespace atrium {

namespace {

std::wstring_view StripTaskKeyPid(std::wstring_view key)
{
    const size_t pos = key.rfind(L"#pid:");
    if (pos == std::wstring_view::npos)
        return key;
    const std::wstring_view tail = key.substr(pos + 5);
    if (tail.empty())
        return key;
    for (wchar_t ch : tail)
        if (ch < L'0' || ch > L'9')
            return key;
    return key.substr(0, pos);
}

enum MenuCmd : UINT {
    CmdSettings = 100,
    CmdToggle,
    CmdExit,
    CmdNewWindow,
    CmdPin,
    CmdUnpin,
    CmdClose,
    CmdOpenLocation,
    CmdDesktop,
    CmdTaskManager,
    CmdTerminate,
    CmdTerminateConfirm,
    CmdWidgets,
    CmdStage,
    CmdWidgetsModule,
    CmdStageAdd,
    CmdRunAs,
    CmdProperties,
    CmdResumeGamePause,
};
constexpr int kCmdRecent = 2000;
constexpr int kCmdExtra = 4000;

template<class Fn> void ModifyPins(SettingsServer* server, Fn&& fn)
{
    if (!server)
        return;
    server->Modify([&](Settings& s) {
        auto pins = s.pins.value_or(std::vector<PinnedApp>{});
        if (fn(pins))
            s.pins = std::move(pins);
    });
}

std::vector<std::pair<std::wstring, std::vector<JumpItem>>> BuildFallbackJumpSections(const std::wstring& appId)
{
    if (appId.empty())
        return {};
    std::vector<JumpItem> places, workspaces, files;
    std::set<std::wstring> seen;
    const auto take = [&](std::vector<JumpItem>& into, const ShellRecent& entry, bool folder) {
        if (into.size() >= 5 || (!IsRemotePath(entry.path) && GetFileAttributesW(entry.path.c_str()) == INVALID_FILE_ATTRIBUTES))
            return;
        if (seen.insert(FoldCase(entry.path)).second)
            into.push_back({entry.name, entry.path, {}, {}, folder});
    };
    for (const ShellRecent& entry : ShellDocumentList(appId, ADLT_FREQUENT, 24))
        if (IsDirectoryPath(entry.path))
            take(places, entry, true);
    for (const ShellRecent& entry : ShellDocumentList(appId, ADLT_RECENT, 24)) {
        const bool folder = IsDirectoryPath(entry.path);
        take(folder ? places : IsWorkspaceFile(entry.path) ? workspaces : files, entry, folder);
    }
    std::vector<std::pair<std::wstring, std::vector<JumpItem>>> sections;
    for (auto [label, list] : {std::pair{L"Folders", &places}, {L"Workspaces", &workspaces}, {L"Recent", &files}})
        if (!list->empty())
            sections.emplace_back(label, std::move(*list));
    return sections;
}

std::wstring ResolveJumpAppId(const PinnedApp& pin, const std::wstring& appPath)
{
    std::wstring appId = pin.aumid;
    if (appId.empty())
        appId = ShellAppId(appPath);
    if (appId.empty())
        appId = ShellAppIdOfProcess(pin.path.empty() ? appPath : pin.path);
    if (appId.empty()) {
        const size_t slash = appPath.find_last_of(L"\\/");
        const std::wstring exe = slash == std::wstring::npos ? appPath : appPath.substr(slash + 1);
        if (_wcsicmp(exe.c_str(), L"explorer.exe") == 0)
            appId = L"Microsoft.Windows.Explorer";
    }
    return appId;
}

std::vector<std::pair<std::wstring, std::vector<JumpItem>>> LoadJumpSections(const std::wstring& appId, const std::wstring& exePath)
{
    std::vector<std::pair<std::wstring, std::vector<JumpItem>>> sections;
    if (std::shared_ptr<const JumpListData> jump = LoadJumpList(appId, exePath)) {
        if (!jump->pinned.empty())
            sections.emplace_back(L"Pinned", jump->pinned);
        for (const JumpCategory& category : jump->categories)
            sections.emplace_back(category.title, category.items);
        if (!jump->recent.empty())
            sections.emplace_back(L"Recent", jump->recent);
        return sections;
    }
    return BuildFallbackJumpSections(appId);
}

void AppendJumpEntries(std::vector<std::pair<std::wstring, std::vector<JumpItem>>>& sections, std::vector<MenuEntry>& entries, std::vector<JumpItem>& listed)
{
    size_t command = 0;
    for (auto& [title, rows] : sections) {
        if (rows.empty())
            continue;
        entries.push_back({Tr(title.c_str()), 0, false, false, true});
        int shown = 0;
        for (JumpItem& item : rows) {
            if (shown++ >= 20)
                break;
            entries.push_back({item.name, int(kCmdRecent + command++)});
            listed.push_back(std::move(item));
        }
    }
}

void LaunchJumpItem(const JumpItem& item)
{
    if (!item.program.empty()) {
        LaunchShellAsync(L"open", item.program, item.args);
    } else if (item.folder && !item.target.empty()) {
        if (const std::wstring arg = FormatExplorerFolderArg(item.target); !arg.empty())
            LaunchShellAsync(L"open", L"explorer.exe", arg);
    } else if (!item.target.empty()) {
        LaunchShellAsync(L"open", item.target);
    }
}

struct AppCommandContext {
    AppMenuEnv env;
    AppMenuTarget target;
    std::optional<PinnedApp> pinnedEntry;
    std::wstring appPath;
    std::vector<JumpItem> listed;
    std::vector<AppMenuExtra> extras;
    POINT pt{};
    MenuPlace place = MenuPlace::Above;
};

void ExecuteAppMenuCommand(const AppCommandContext& ctx, int cmd)
{
    switch (cmd) {
    case CmdNewWindow: ctx.target.launch(); break;
    case CmdStageAdd:
        if (ctx.env.stage && ctx.env.stage->Enabled())
            ctx.env.stage->OpenInCurrentGroup(ctx.target.key, ctx.target.launch, ctx.env.activeBar().Monitor());
        else if (!ctx.target.windows.empty())
            ctx.env.tasks->Activate(ctx.target.key);
        else
            ctx.target.launch();
        break;
    case CmdPin: ModifyPins(ctx.env.server, [&pin = ctx.target.pin](std::vector<PinnedApp>& pins) { return AddUniquePin(pins, pin); }); break;
    case CmdUnpin:
        ModifyPins(ctx.env.server,
                   [idx = ctx.target.pinIndex, &entry = ctx.pinnedEntry](std::vector<PinnedApp>& pins) { return UnpinMatchingPin(pins, idx, entry); });
        break;
    case CmdClose:
        for (HWND window : ctx.target.windows)
            TaskModel::CloseWindow(window);
        break;
    case CmdTerminate: {
        std::vector<MenuEntry> confirm = {{TrFormat(L"Force close “%s”? Unsaved content will be lost", ctx.target.name.c_str()), 0, false, false, true},
                                          {L"", 0},
                                          {Tr(L"Force close"), CmdTerminateConfirm},
                                          {Tr(L"Cancel"), 0}};
        ctx.env.menu->Open(std::move(confirm), ctx.pt, ctx.place, [tasks = ctx.env.tasks, key = ctx.target.key](int answer) {
            if (answer == CmdTerminateConfirm && tasks)
                tasks->Terminate(key);
        });
        break;
    }
    case CmdOpenLocation:
        if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(ctx.target.location.c_str())) {
            SHOpenFolderAndSelectItems(id, 0, nullptr, 0);
            ILFree(id);
        }
        break;
    case CmdRunAs:
        if (!ctx.appPath.empty()) {
            const bool link = IsLink(ctx.appPath);
            const std::wstring args = link ? std::wstring{} : (ctx.pinnedEntry ? ctx.pinnedEntry->args : ctx.target.pin.args);
            const std::wstring dir = link ? std::wstring{} : ParentDirectoryPath(ctx.appPath);
            LaunchShellAsync(L"runas", ctx.appPath, args, dir);
        }
        break;
    case CmdProperties: ShowShellProperties(ctx.env.host, ctx.appPath); break;
    default:
        if (cmd >= kCmdExtra && size_t(cmd - kCmdExtra) < ctx.extras.size()) {
            if (ctx.extras[size_t(cmd - kCmdExtra)].run)
                ctx.extras[size_t(cmd - kCmdExtra)].run();
        } else if (cmd >= kCmdRecent && size_t(cmd - kCmdRecent) < ctx.listed.size()) {
            LaunchJumpItem(ctx.listed[size_t(cmd - kCmdRecent)]);
        }
        break;
    }
}

using JumpSectionList = std::vector<std::pair<std::wstring, std::vector<JumpItem>>>;

struct JumpListReadyPayload {
    uint64_t requestGen = 0;
    std::wstring appId;
    JumpSectionList sections;
};

struct JumpCacheEntry {
    std::wstring appId;
    JumpSectionList sections;
    ULONGLONG fetchedAt = 0;
};

constexpr ULONGLONG kJumpCacheTtlMs = 45000;

struct JumpJob {
    uint64_t requestGen = 0;
    HWND host = nullptr;
    PinnedApp pin;
    std::wstring appPath;
    std::wstring cacheKey;
};

std::wstring MakeJumpCacheKey(const PinnedApp& pin, const std::wstring& appPath)
{
    return FoldCase(pin.aumid) + L"|" + FoldCase(pin.path) + L"|" + FoldCase(appPath);
}

class JumpWorker {
public:
    JumpWorker() = default;
    JumpWorker(const JumpWorker&) = delete;
    JumpWorker& operator=(const JumpWorker&) = delete;
    JumpWorker(JumpWorker&&) = delete;
    JumpWorker& operator=(JumpWorker&&) = delete;
    ~JumpWorker() { Stop(); }

    void Stop()
    {
        std::thread toJoin;
        {
            std::lock_guard<std::mutex> guard(mutex_);
            stop_ = true;
            pending_.reset();
            toJoin = std::move(worker_);
        }
        cv_.notify_all();
        if (toJoin.joinable())
            toJoin.join();
    }

    uint64_t NextRequestGen()
    {
        std::lock_guard<std::mutex> guard(mutex_);
        return ++nextGen_;
    }

    bool LookupFreshCache(const std::wstring& key, JumpSectionList& outSections, std::wstring& outAppId)
    {
        const ULONGLONG now = GetTickCount64();
        std::lock_guard<std::mutex> guard(mutex_);
        const auto it = cache_.find(key);
        if (it == cache_.end() || (now - it->second.fetchedAt) >= kJumpCacheTtlMs)
            return false;
        outSections = it->second.sections;
        outAppId = it->second.appId;
        return true;
    }

    void Enqueue(JumpJob job)
    {
        {
            std::lock_guard<std::mutex> guard(mutex_);
            if (stop_)
                return;
            pending_ = std::move(job);
            if (!worker_.joinable())
                worker_ = std::thread([this] { Run(); });
        }
        cv_.notify_one();
    }

private:
    void Run()
    {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            JumpJob job;
            {
                std::unique_lock<std::mutex> lk(mutex_);
                cv_.wait(lk, [&] { return stop_ || pending_.has_value(); });
                if (stop_)
                    break;
                job = std::move(*pending_);
                pending_.reset();
            }
            std::wstring appId = ResolveJumpAppId(job.pin, job.appPath);
            JumpSectionList sections = LoadJumpSections(appId, job.pin.path);
            {
                std::lock_guard<std::mutex> lk(mutex_);
                if (stop_)
                    break;
                if (cache_.size() >= 128)
                    cache_.clear();
                cache_[job.cacheKey] = {appId, sections, GetTickCount64()};
                if (pending_.has_value())
                    continue;
            }
            if (job.host) {
                auto payload = std::make_unique<JumpListReadyPayload>(JumpListReadyPayload{job.requestGen, std::move(appId), std::move(sections)});
                PostOwned(job.host, WM_JUMP_LIST_READY, 0, std::move(payload));
            }
        }
        if (SUCCEEDED(com))
            CoUninitialize();
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
    uint64_t nextGen_ = 0;
    std::optional<JumpJob> pending_;
    std::map<std::wstring, JumpCacheEntry> cache_;
    std::thread worker_;
};

JumpWorker& AppMenuJumpWorker()
{
    static JumpWorker worker;
    return worker;
}

struct PendingMenuSession {
    uint64_t requestGen = 0;
    uint64_t menuSessionGen = 0;
    std::shared_ptr<AppCommandContext> ctx;
    bool windowsEntries = true;
};

PendingMenuSession& ActivePendingMenuSession()
{
    static PendingMenuSession session;
    return session;
}

std::vector<MenuEntry> BuildAppMenuEntries(const AppMenuEnv& env, const AppMenuTarget& target, const std::wstring& appPath, bool windowsEntries,
                                           JumpSectionList sections, const std::vector<AppMenuExtra>& extras, std::vector<JumpItem>& outListed)
{
    outListed.clear();
    std::vector<MenuEntry> entries = {{target.name, 0, false, false, true}, {L"", 0}};
    entries.push_back({target.windows.empty() || !target.multipleWindows ? Tr(L"Open") : Tr(L"Open New Window"), CmdNewWindow});
    if (env.stage && !env.stage->Excluded(target.key))
        entries.push_back({Tr(L"Open / Add to Current Group"), CmdStageAdd});
    AppendJumpEntries(sections, entries, outListed);
    if (windowsEntries && !appPath.empty() && FoldCase(appPath).find(L"\\windowsapps\\") == std::wstring::npos)
        entries.push_back({Tr(L"Run as administrator"), CmdRunAs});
    if (!target.location.empty())
        entries.push_back({Tr(L"Open File Location"), CmdOpenLocation});
    entries.push_back({target.pinned ? Tr(L"Unpin from Atrium") : Tr(L"Pin to Atrium"), int(target.pinned ? CmdUnpin : CmdPin)});
    if (windowsEntries && !appPath.empty())
        entries.push_back({Tr(L"Properties"), CmdProperties});
    for (size_t i = 0; i < extras.size(); ++i) {
        if (extras[i].separatorBefore)
            entries.push_back({});
        entries.push_back({extras[i].label, kCmdExtra + int(i)});
    }
    if (!target.windows.empty())
        entries.push_back({target.windows.size() > 1 ? Tr(L"Close All Windows") : Tr(L"Close Window"), CmdClose});
    entries.push_back({Tr(L"Close Program"), CmdTerminate, false, !target.canTerminate});
    return entries;
}

AppMenuTarget MenuTargetOf(TaskModel& tasks, const TaskItem& item)
{
    AppMenuTarget t{item.key, item.name, item.pinned, item.multipleWindows, tasks.CanTerminate(item.key), item.pinIndex, item.windows};
    t.pin = tasks.PinFor(item.key);
    t.pinTarget = tasks.PinTarget(item.key);
    t.location = tasks.FileLocation(item.key);
    t.launch = [&tasks, key = item.key] { tasks.Launch(key); };
    return t;
}

} // namespace

MenuPlace BarMenuPlace(const Bar& bar, bool centered)
{
    switch (EdgeOf(bar.BarRect())) {
    case BarEdge::Top: return centered ? MenuPlace::BelowCentered : MenuPlace::Below;
    case BarEdge::Left: return centered ? MenuPlace::RightCentered : MenuPlace::Right;
    case BarEdge::Right: return centered ? MenuPlace::LeftCentered : MenuPlace::Left;
    default: return centered ? MenuPlace::AboveCentered : MenuPlace::Above;
    }
}

void LaunchShellAsync(std::wstring verb, std::wstring file, std::wstring args, std::wstring dir)
{
    LaunchRequest req;
    const bool runAs = !verb.empty() && _wcsicmp(verb.c_str(), L"runas") == 0;
    req.privilege = runAs ? LaunchPrivilege::RequestElevation : LaunchPrivilege::ShellDefault;
    if (file.starts_with(L"shell:AppsFolder\\"))
        req.kind = LaunchTargetKind::AppUserModelId;
    else if (FoldCase(file).ends_with(L".lnk"))
        req.kind = LaunchTargetKind::Shortcut;
    else
        req.kind = LaunchTargetKind::Executable;
    req.verb = std::move(verb);
    req.target = std::move(file);
    req.parameters = std::move(args);
    req.workingDirectory = std::move(dir);
    req.noAsync = true;
    req.preferExplorerShell = !req.target.empty() && (req.kind != LaunchTargetKind::AppUserModelId || req.parameters.empty());
    ShellLaunchAsync(std::move(req));
}

bool PinsEqual(const PinnedApp& a, const PinnedApp& b)
{
    return FoldCase(a.path) == FoldCase(b.path) && FoldCase(a.aumid) == FoldCase(b.aumid) && a.args == b.args;
}

bool AddUniquePin(std::vector<PinnedApp>& pins, const PinnedApp& pin)
{
    if (pins.size() >= 64 || std::ranges::any_of(pins, [&](const PinnedApp& existing) { return PinsEqual(existing, pin); }))
        return false;
    pins.push_back(pin);
    return true;
}

bool UnpinMatchingPin(std::vector<PinnedApp>& pins, int pinIndex, const std::optional<PinnedApp>& target)
{
    if (!target)
        return false;
    if (pinIndex >= 0 && size_t(pinIndex) < pins.size() && PinsEqual(pins[size_t(pinIndex)], *target)) {
        pins.erase(pins.begin() + pinIndex);
        return true;
    }
    if (auto it = std::ranges::find_if(pins, [&](const PinnedApp& p) { return PinsEqual(p, *target); }); it != pins.end()) {
        pins.erase(it);
        return true;
    }
    return false;
}

void ShowBarContextMenu(const AppMenuEnv& env, POINT pt)
{
    const bool widgetsOn = env.widgetsOn();
    const bool barOn = env.barOn();
    const bool stageOn = env.stageOn ? env.stageOn() : (env.stage && env.stage->Enabled());
    const bool gamePaused = env.pausedForGame && env.pausedForGame();
    std::vector<MenuEntry> entries;
    if (gamePaused && env.resumeFromGamePause) {
        entries.push_back({Tr(L"Resume Atrium (paused for game)"), CmdResumeGamePause});
        entries.push_back({});
    }
    entries.push_back({Tr(L"Appearance Settings…"), CmdSettings});
    entries.push_back({});
    entries.push_back({Tr(L"Show Desktop"), CmdDesktop});
    entries.push_back({Tr(L"Task Manager"), CmdTaskManager});
    if (widgetsOn)
        entries.push_back({Tr(L"Add Widgets…"), CmdWidgets});
    entries.push_back({});
    entries.push_back({Tr(L"Taskbar"), CmdToggle, barOn});
    entries.push_back({Tr(L"Desktop Widgets"), CmdWidgetsModule, widgetsOn});
    entries.push_back({Tr(L"Stage Manager"), CmdStage, stageOn});
    entries.push_back({});
    entries.push_back({Tr(L"Quit Atrium"), CmdExit});
    env.menu->Open(std::move(entries), pt, BarMenuPlace(env.activeBar(), false), [env](int cmd) {
        switch (cmd) {
        case CmdResumeGamePause:
            if (env.resumeFromGamePause)
                env.resumeFromGamePause();
            break;
        case CmdSettings: env.openSettings(nullptr); break;
        case CmdWidgets: env.openSettings(L"widgets"); break;
        case CmdToggle: env.setBar(!env.barOn()); break;
        case CmdWidgetsModule: env.setWidgets(!env.widgetsOn()); break;
        case CmdDesktop: SendWinShortcut('D'); break;
        case CmdStage: env.setStage(!(env.stageOn ? env.stageOn() : (env.stage && env.stage->Enabled()))); break;
        case CmdTaskManager: LaunchShellAsync(L"open", L"taskmgr.exe"); break;
        case CmdExit: DestroyWindow(env.host); break;
        default: break;
        }
    });
}

void ShowStartContextMenu(const AppMenuEnv& env, POINT pt)
{
    std::vector<MenuEntry> entries;
    for (const QuickLink& link : QuickLinks())
        entries.push_back({link.text, link.id, false, false, link.header});
    env.menu->Open(std::move(entries), pt, BarMenuPlace(env.activeBar(), false), [host = env.host](int id) { RunQuickLink(id, host, WM_NOTICE); });
}

void ShowAppMenu(const AppMenuEnv& env, const AppMenuTarget& target, POINT pt, MenuPlace place, std::function<void(bool)> done,
                 std::vector<AppMenuExtra> extras)
{
    const ULONGLONG startedAt = GetTickCount64();
    std::optional<PinnedApp> pinnedEntry;
    if (target.pinned && target.pinIndex >= 0 && env.server)
        if (const auto& pins = env.server->Current().pins; pins && size_t(target.pinIndex) < pins->size())
            pinnedEntry = (*pins)[size_t(target.pinIndex)];
    const std::wstring appPath = target.pinTarget.empty() ? target.pin.path : target.pinTarget;
    const bool windowsEntries = !env.server || env.server->Current().windowsContextMenu;
    const std::wstring cacheKey = MakeJumpCacheKey(target.pin, appPath);
    std::wstring appId;
    JumpSectionList sections;
    bool cacheHit = false;
    if (windowsEntries)
        cacheHit = AppMenuJumpWorker().LookupFreshCache(cacheKey, sections, appId);

    std::vector<JumpItem> listed;
    std::vector<MenuEntry> entries = BuildAppMenuEntries(env, target, appPath, windowsEntries, sections, extras, listed);
    std::wstring shape;
    for (const auto& [title, rows] : sections)
        shape += (shape.empty() ? L"" : L"; ") + title + L"(" + std::to_wstring(rows.size()) + L")";
    Log(L"menu: '%s' path='%s' appid='%s' items=%zu [%s]%s in %llu ms", target.name.c_str(), appPath.c_str(), appId.c_str(), listed.size(), shape.c_str(),
        windowsEntries && !cacheHit ? L" (async)" : L"", GetTickCount64() - startedAt);

    auto picked = std::make_shared<bool>(false);
    auto ctx =
        std::make_shared<AppCommandContext>(AppCommandContext{env, target, std::move(pinnedEntry), appPath, std::move(listed), std::move(extras), pt, place});
    const bool asyncPending = windowsEntries && !cacheHit && env.host != nullptr;
    const uint64_t requestGen = asyncPending ? AppMenuJumpWorker().NextRequestGen() : 0;
    ActivePendingMenuSession() = {};
    env.menu->Open(
        std::move(entries), pt, place,
        [ctx, picked](int cmd) {
            const bool keepOpen = cmd >= kCmdExtra && size_t(cmd - kCmdExtra) < ctx->extras.size() && ctx->extras[size_t(cmd - kCmdExtra)].keepOpen;
            *picked = cmd != 0 && !keepOpen;
            ExecuteAppMenuCommand(*ctx, cmd);
        },
        [done = std::move(done), picked, requestGen] {
            if (requestGen != 0 && ActivePendingMenuSession().requestGen == requestGen)
                ActivePendingMenuSession() = {};
            if (done)
                done(*picked);
        });
    if (asyncPending) {
        ActivePendingMenuSession() = {requestGen, env.menu->SessionGen(), ctx, windowsEntries};
        AppMenuJumpWorker().Enqueue({requestGen, env.host, target.pin, appPath, cacheKey});
    }
}

void ShowTaskItemMenu(const AppMenuEnv& env, const std::wstring& key, POINT pt)
{
    const std::vector<TaskItem> items = env.activeBar().Items();
    auto it = std::ranges::find_if(items, [&](const TaskItem& t) { return t.key == key; });
    if (it != items.end())
        ShowAppMenu(env, MenuTargetOf(*env.tasks, *it), pt, BarMenuPlace(env.activeBar(), true));
}

void ShowCatalogAppMenu(const AppMenuEnv& env, const CatalogApp& app, POINT pt, std::function<void(bool)> done, std::vector<AppMenuExtra> extras)
{
    const std::wstring aumid = FoldCase(app.aumid), exe = FoldCase(app.target);
    const std::vector<TaskItem> all = env.tasks->Snapshot(true);
    auto exactMatch = [&](const TaskItem& t) { return (!aumid.empty() && t.key == aumid) || (!exe.empty() && t.key == exe); };
    auto baseMatch = [&](const TaskItem& t) {
        const std::wstring_view base = StripTaskKeyPid(t.key);
        return (!aumid.empty() && base == aumid) || (!exe.empty() && base == exe);
    };
    auto it = std::ranges::find_if(all, exactMatch);
    if (it == all.end())
        it = std::ranges::find_if(all, baseMatch);
    if (it != all.end()) {
        ShowAppMenu(env, MenuTargetOf(*env.tasks, *it), pt, MenuPlace::Below, std::move(done), std::move(extras));
        return;
    }
    AppMenuTarget t;
    t.key = !aumid.empty() ? aumid : exe;
    t.name = app.name;
    t.pin = AppCatalog::PinFor(app);
    if (app.id.find(L'\\') != std::wstring::npos)
        t.pinTarget = app.id;
    t.location = AppCatalog::FileLocation(app);
    t.launch = [app] { AppCatalog::Launch(app); };
    if (env.server)
        if (const auto& pins = env.server->Current().pins)
            if (auto p = std::ranges::find_if(*pins, [&](const PinnedApp& q) { return PinsEqual(q, t.pin); }); p != pins->end())
                t.pinned = true, t.pinIndex = int(p - pins->begin());
    ShowAppMenu(env, t, pt, MenuPlace::Below, std::move(done), std::move(extras));
}

void ShowOverflowAppsMenu(const AppMenuEnv& env, const std::vector<std::wstring>& keys, RECT anchor)
{
    static ULONGLONG s_overflowClosedAt = 0;
    if (GetTickCount64() - s_overflowClosedAt < 400)
        return;
    const std::vector<TaskItem> items = env.activeBar().Items();
    std::vector<MenuEntry> entries;
    const int px = int(std::lround(16 * PopupScale(anchor)));
    for (size_t i = 0; i < keys.size(); ++i) {
        auto it = std::ranges::find_if(items, [&](const TaskItem& t) { return t.key == keys[i]; });
        std::wstring name = it != items.end() ? it->name : keys[i];
        if (it != items.end() && !it->windows.empty())
            name += it->windows.size() > 1 ? L"  \u00B7 " + std::to_wstring(it->windows.size()) : L"  \u00B7";
        entries.push_back({name, int(1000 + i), false, false, false, env.tasks->Icon(keys[i], px)});
    }
    env.menu->Open(
        std::move(entries), PopupAnchor(env.activeBar().BarRect(), anchor), BarMenuPlace(env.activeBar(), true),
        [env, keys](int cmd) {
            if (cmd >= 1000 && cmd < 1000 + int(keys.size()))
                env.tasks->Activate(keys[size_t(cmd - 1000)], env.activeBar().TaskMonitor());
        },
        [] { s_overflowClosedAt = GetTickCount64(); });
}

void ReorderBarTask(const AppMenuEnv& env, const std::wstring& key, int to)
{
    std::vector<TaskItem> items = env.activeBar().Items();
    auto it = std::ranges::find_if(items, [&](const TaskItem& t) { return t.key == key; });
    if (it == items.end())
        return;
    const bool wasPinned = it->pinned;
    const int oldPinIndex = it->pinIndex;
    items.erase(it);
    to = std::clamp(to, 0, int(items.size()));
    const int pinnedLeft = int(std::count_if(items.begin(), items.end(), [](const TaskItem& t) { return t.pinned; }));
    const int runningBeforeCount = [&] {
        const int clampedTo = std::max(to, pinnedLeft);
        const std::wstring before = clampedTo < int(items.size()) ? items[size_t(clampedTo)].key : L"";
        int running = 0;
        if (env.tasks) {
            for (const TaskItem& item : env.tasks->Snapshot()) {
                if (item.key == before)
                    break;
                if (!item.pinned && item.key != key)
                    ++running;
            }
        }
        return running;
    }();
    const TaskReorderPlan plan = PlanTaskbarReorder(wasPinned, pinnedLeft, to, runningBeforeCount);
    if (!plan.pinModify) {
        if (env.tasks)
            env.tasks->MoveRunning(key, plan.toIndex);
        Log(L"bar: %s moved to running slot %d", key.c_str(), plan.toIndex);
        return;
    }
    const int at = plan.toIndex < pinnedLeft ? items[size_t(plan.toIndex)].pinIndex : pinnedLeft ? items[size_t(pinnedLeft - 1)].pinIndex + 1 : 0;
    ModifyPins(env.server, [&](std::vector<PinnedApp>& pins) {
        if (oldPinIndex < 0 || oldPinIndex >= int(pins.size()))
            return false;
        PinnedApp pin = pins[size_t(oldPinIndex)];
        pins.erase(pins.begin() + oldPinIndex);
        int dest = at;
        if (dest > oldPinIndex)
            --dest;
        pins.insert(pins.begin() + std::clamp(dest, 0, int(pins.size())), std::move(pin));
        return true;
    });
    Log(L"bar: %s moved to %d", key.c_str(), plan.toIndex);
}

void HandleAppMenuJumpListReady(LPARAM l)
{
    const auto payload = TakePosted<JumpListReadyPayload>(l);
    if (!payload)
        return;
    auto& pending = ActivePendingMenuSession();
    if (!pending.ctx || payload->requestGen != pending.requestGen)
        return;
    const auto ctx = std::move(pending.ctx);
    const uint64_t expectedSessionGen = pending.menuSessionGen;
    const bool windowsEntries = pending.windowsEntries;
    pending = {};
    if (!ctx->env.menu || !ctx->env.menu->Visible() || ctx->env.menu->SessionGen() != expectedSessionGen || ctx->env.menu->Pressed())
        return;
    if (payload->sections.empty()) {
        Log(L"menu: '%s' jump list ready (empty) appid='%s'", ctx->target.name.c_str(), payload->appId.c_str());
        return;
    }
    std::vector<JumpItem> newListed;
    std::vector<MenuEntry> newEntries =
        BuildAppMenuEntries(ctx->env, ctx->target, ctx->appPath, windowsEntries, std::move(payload->sections), ctx->extras, newListed);
    ctx->listed = std::move(newListed);
    if (ctx->env.menu->UpdateEntries(expectedSessionGen, std::move(newEntries)))
        Log(L"menu: '%s' jump list ready appid='%s' items=%zu", ctx->target.name.c_str(), payload->appId.c_str(), ctx->listed.size());
}

void StopAppMenuJumpWorker()
{
    ActivePendingMenuSession() = {};
    AppMenuJumpWorker().Stop();
}

} // namespace atrium
