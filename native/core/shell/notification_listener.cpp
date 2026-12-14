#include "shell/notification_listener.h"

#include "log.h"
#include "shell/messengers.h"
#include "shell/task_model.h"
#include "../posted.h"
#include "../win32_path.h"

#include <knownfolders.h>
#include <shlobj.h>
#include <winsqlite/winsqlite3.h>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cwctype>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace atrium {

namespace wun = winrt::Windows::UI::Notifications;
namespace wunm = winrt::Windows::UI::Notifications::Management;

namespace {

const wchar_t* AccessName(wunm::UserNotificationListenerAccessStatus s)
{
    switch (s) {
    case wunm::UserNotificationListenerAccessStatus::Allowed: return L"Allowed";
    case wunm::UserNotificationListenerAccessStatus::Denied: return L"Denied";
    default: return L"Unspecified";
    }
}

wun::NotificationBinding FindBinding(const wun::NotificationVisual& visual)
{
    if (auto generic = visual.GetBinding(wun::KnownNotificationBindings::ToastGeneric()))
        return generic;
    auto bindings = visual.Bindings();
    return bindings.Size() > 0 ? bindings.GetAt(0) : nullptr;
}

// A toast's lines (title, then the body), each poll: senders update a toast in place. Reading its
// app (AppInfo, DisplayInfo: the app's resources) costs far more, so only a toast to post does.
std::wstring TextOf(const wun::UserNotification& un)
{
    try {
        std::wstring all;
        if (auto binding = FindBinding(un.Notification().Visual()))
            for (const auto& text : binding.GetTextElements())
                all += std::wstring(text.Text()) + L"\x1f";
        return all;
    } catch (const winrt::hresult_error&) {
        return {}; // dismissed or malformed while reading
    }
}

Notice ToNotice(const wun::UserNotification& un)
{
    Notice n;
    n.source = L"windows";
    n.externalId = un.Id();
    try {
        auto info = un.AppInfo();
        n.appId = std::wstring(info.AppUserModelId());
        n.app = StripInvisibleUiChars(info.DisplayInfo().DisplayName());
    } catch (const winrt::hresult_error&) {
        n.app.clear(); // unpackaged senders have no AppInfo
    }
    if (!n.appId.empty())
        n.action = L"app:" + n.appId;
    const bool isAutoPlay = FoldCase(n.appId).find(L"autoplay") != std::wstring::npos;
    try {
        if (auto binding = FindBinding(un.Notification().Visual())) {
            for (const auto& text : binding.GetTextElements()) {
                std::wstring s = StripInvisibleUiChars(text.Text());
                if (std::ranges::all_of(s, [](wchar_t c) { return std::iswspace(static_cast<wint_t>(c)) != 0; }))
                    continue;
                const bool hasDriveTag = s.size() >= 5 && s[s.size() - 4] == L'(' && iswalpha(s[s.size() - 3]) && s[s.size() - 2] == L':' && s.back() == L')';
                if (isAutoPlay || hasDriveTag)
                    s = SanitizeAutoPlayText(s);
                if (n.title.empty())
                    n.title = std::move(s);
                else
                    n.body += (n.body.empty() ? L"" : L"\n") + s;
            }
        }
    } catch (const winrt::hresult_error&) {
        return n; // dismissed mid-read: keep whatever text and metadata arrived
    }
    return n;
}

struct ForegroundApp {
    std::wstring exe, aumid;
    ULONGLONG tick = 0;
};

void RecordForegroundApp(std::vector<ForegroundApp>& recent, ULONGLONG nowTick)
{
    std::erase_if(recent, [nowTick](const ForegroundApp& f) { return nowTick - f.tick > 5000; });
    auto exeOf = [](HWND w) -> std::wstring {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        HANDLE proc = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
        std::wstring exe = proc ? FoldCase(detail::TaskProcessImagePath(proc)) : L"";
        if (proc)
            CloseHandle(proc);
        return exe;
    };
    const HWND fg = GetForegroundWindow();
    std::wstring exe = fg ? exeOf(fg) : L"";
    if (exe.ends_with(L"\\applicationframehost.exe")) {
        if (HWND core = FindWindowExW(fg, nullptr, L"Windows.UI.Core.CoreWindow", nullptr))
            if (std::wstring coreExe = exeOf(core); !coreExe.empty())
                exe = std::move(coreExe);
    }
    if (exe.empty())
        return;
    const std::wstring aumid = FoldCase(detail::PackagedAumidForExe(exe));
    if (auto it = std::ranges::find_if(recent, [&](const ForegroundApp& f) { return f.exe == exe && f.aumid == aumid; }); it != recent.end())
        it->tick = nowTick;
    else
        recent.push_back({std::move(exe), aumid, nowTick});
}

bool SenderInFront(const SeenToast& toast, const std::vector<ForegroundApp>& recent)
{
    const Messenger m = MessengerOfNotice(L"windows", toast.app, toast.appId);
    const std::wstring appId = FoldCase(toast.appId), app = FoldCase(toast.app);
    return std::ranges::any_of(recent, [&](const ForegroundApp& fg) {
        const std::wstring file = fg.exe.substr(fg.exe.find_last_of(L"\\/") + 1);
        const std::wstring stem = (file.size() > 4 && file.ends_with(L".exe")) ? file.substr(0, file.size() - 4) : file;
        return (m != Messenger::None && MessengerOfProgram(fg.exe) == m) || (!fg.aumid.empty() && fg.aumid == appId) || (!appId.empty() && fg.exe == appId) ||
               (stem.size() >= 2 && (appId == stem || (!app.empty() && app == stem)));
    });
}

struct PollOutcome {
    bool hasActiveToast = false;
    bool accessLost = false;
    wunm::UserNotificationListenerAccessStatus accessStatus = wunm::UserNotificationListenerAccessStatus::Allowed;
};

PollOutcome PollOnce(const wunm::UserNotificationListener& listener, HWND notify, UINT msg, std::map<uint32_t, SeenToast>& seen, bool first, bool notifyAlways,
                     std::vector<ForegroundApp>& recentForeground, int& posted)
{
    if (notifyAlways) // only kept cards need to know who was in front
        RecordForegroundApp(recentForeground, GetTickCount64());
    auto list = listener.GetNotificationsAsync(wun::NotificationKinds::Toast).get();
    if (list.Size() == 0) {
        const auto nowAccess = listener.GetAccessStatus();
        if (nowAccess != wunm::UserNotificationListenerAccessStatus::Allowed)
            return {false, true, nowAccess};
    }
    std::map<uint32_t, SeenToast> now;
    const auto clock = winrt::clock::now();
    for (const auto& un : list) {
        // Reading a toast's text parses its XML; only a toast that is new or recent
        // is hashed here because senders update live toasts in place soon after creation.
        auto old = seen.find(un.Id());
        const bool recent = clock - un.CreationTime() < std::chrono::minutes(2);
        if (old != seen.end() && !recent) {
            now[un.Id()] = old->second;
            continue;
        }
        const size_t hash = first && !recent ? 0 : std::hash<std::wstring>{}(TextOf(un));
        SeenToast& entry = now[un.Id()];
        entry = {hash, old != seen.end() && old->second.posted, old != seen.end() ? old->second.app : L"", old != seen.end() ? old->second.appId : L""};
        if (first || (old != seen.end() && old->second.hash == hash))
            continue;
        Notice n = ToNotice(un);
        if (n.title.empty() && n.body.empty())
            continue;
        entry.app = n.app;
        entry.appId = n.appId;
        std::wstring app = n.app; // the UI thread owns the notice once posted
        if (!PostOwned(notify, msg, 0, std::make_unique<Notice>(std::move(n))))
            continue;
        entry.posted = true;
        ++posted;
        if (posted <= 3 || posted % 50 == 0)
            Log(L"listener: %s toast from %s (%d so far)", old == seen.end() ? L"new" : L"updated", app.c_str(), posted);
    }
    for (Notice& gone : DiffGoneToasts(seen, now, first, notifyAlways, [&](const SeenToast& t) { return SenderInFront(t, recentForeground); }))
        PostOwned(notify, msg, 0, std::make_unique<Notice>(std::move(gone)));
    const bool hasActive = std::ranges::any_of(now, [](const auto& kv) { return kv.second.posted; });
    seen = std::move(now);
    return {hasActive};
}

std::wstring WpnNotificationsDir()
{
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &localAppData)) || !localAppData) {
        CoTaskMemFree(localAppData);
        return {};
    }
    std::wstring dir(localAppData);
    CoTaskMemFree(localAppData);
    return dir + L"\\Microsoft\\Windows\\Notifications";
}

bool BufferHasWpnDbChange(const std::vector<BYTE>& buf, DWORD bytes)
{
    if (bytes == 0)
        return false;
    size_t offset = 0;
    while (offset + offsetof(FILE_NOTIFY_INFORMATION, FileName) <= bytes) {
        const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buf.data() + offset);
        const size_t nameBytes = info->FileNameLength;
        const size_t avail = bytes - offset - offsetof(FILE_NOTIFY_INFORMATION, FileName);
        if (nameBytes > avail)
            break;
        if (IsWpnDatabaseFile(std::wstring_view(info->FileName, nameBytes / sizeof(wchar_t))))
            return true;
        if (info->NextEntryOffset == 0 || info->NextEntryOffset > bytes - offset)
            break;
        offset += info->NextEntryOffset;
    }
    return false;
}

enum class WatchEvent { None, DbChanged, Overflow };

class WpnDirWatcher {
public:
    WpnDirWatcher() : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~WpnDirWatcher()
    {
        Close();
        if (event_)
            CloseHandle(event_);
    }
    WpnDirWatcher(const WpnDirWatcher&) = delete;
    WpnDirWatcher& operator=(const WpnDirWatcher&) = delete;

    bool Active() const { return dir_ != INVALID_HANDLE_VALUE && pending_; }
    HANDLE Event() const { return event_; }

    bool Open()
    {
        Close();
        if (!event_)
            return false;
        const std::wstring dirPath = WpnNotificationsDir();
        if (dirPath.empty())
            return false;
        // Follow junctions without FILE_FLAG_OPEN_REPARSE_POINT (users may place Notifications on a RAM disk).
        dir_ = CreateFileW(dirPath.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (dir_ == INVALID_HANDLE_VALUE)
            return false;
        if (!Reissue()) {
            Close();
            return false;
        }
        return true;
    }

    void Close()
    {
        if (dir_ != INVALID_HANDLE_VALUE && pending_) {
            CancelIoEx(dir_, &ov_);
            DWORD ignored = 0;
            GetOverlappedResult(dir_, &ov_, &ignored, TRUE);
            pending_ = false;
        }
        if (dir_ != INVALID_HANDLE_VALUE) {
            CloseHandle(dir_);
            dir_ = INVALID_HANDLE_VALUE;
        }
        if (event_)
            ResetEvent(event_);
    }

    WatchEvent ConsumeChanged()
    {
        if (!Active())
            return WatchEvent::None;
        DWORD bytes = 0;
        if (!GetOverlappedResult(dir_, &ov_, &bytes, FALSE)) {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_INCOMPLETE)
                return WatchEvent::None;
            pending_ = false;
            if (err == ERROR_NOTIFY_ENUM_DIR) {
                if (!Reissue())
                    Close();
                return WatchEvent::Overflow;
            }
            Close();
            return WatchEvent::None;
        }
        pending_ = false;
        const WatchEvent out = bytes == 0 ? WatchEvent::Overflow : (BufferHasWpnDbChange(buf_, bytes) ? WatchEvent::DbChanged : WatchEvent::None);
        if (!Reissue())
            Close();
        return out;
    }

private:
    bool Reissue()
    {
        if (dir_ == INVALID_HANDLE_VALUE || !event_)
            return false;
        ResetEvent(event_);
        ov_ = {};
        ov_.hEvent = event_;
        constexpr DWORD kMask = FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_FILE_NAME;
        const BOOL ok = ReadDirectoryChangesW(dir_, buf_.data(), DWORD(buf_.size()), FALSE, kMask, nullptr, &ov_, nullptr);
        if (!ok && GetLastError() != ERROR_IO_PENDING)
            return false;
        pending_ = true;
        return true;
    }

    HANDLE event_ = nullptr;
    HANDLE dir_ = INVALID_HANDLE_VALUE;
    OVERLAPPED ov_{};
    std::vector<BYTE> buf_ = std::vector<BYTE>(65536);
    bool pending_ = false;
};

class ListenerRunner {
public:
    ListenerRunner(wunm::UserNotificationListener listener, HWND notify, UINT msg, UINT accessMsg, HANDLE wake, std::atomic<bool>& accessAllowed,
                   const std::atomic<bool>& stop, const std::atomic<bool>& always)
        : listener_(std::move(listener)),
          notify_(notify),
          msg_(msg),
          accessMsg_(accessMsg),
          wake_(wake),
          accessAllowed_(accessAllowed),
          stop_(stop),
          always_(always),
          access_(listener_.GetAccessStatus())
    {
        PublishAccess(access_ == wunm::UserNotificationListenerAccessStatus::Allowed);
        const bool initialWatch = access_ == wunm::UserNotificationListenerAccessStatus::Allowed && watcher_.Open();
        if (access_ != wunm::UserNotificationListenerAccessStatus::Allowed)
            Log(L"listener: access %s, not mirroring Windows notifications", AccessName(access_));
        else if (initialWatch)
            Log(L"listener: mirroring Windows notifications (watching WPN store)");
        else
            Log(L"listener: mirroring Windows notifications (WPN store watch unavailable, fallback polling)");
        if (const std::wstring dir = WpnNotificationsDir(); !dir.empty()) {
            dbPath_ = dir + L"\\wpndatabase.db";
            shmPath_ = dbPath_ + L"-shm";
        }
    }

    void Run()
    {
        while (!stop_)
            Step();
    }

private:
    void Step()
    {
        const ULONGLONG nowTick = GetTickCount64();
        if (access_ != wunm::UserNotificationListenerAccessStatus::Allowed) {
            HandleDeniedAccess(nowTick);
            return;
        }
        if (!watcher_.Active() && nowTick - lastWatchRetryAt_ >= kWpnWatchRetryMs) {
            lastWatchRetryAt_ = nowTick;
            if (watcher_.Open())
                Log(L"listener: WPN store watch restored");
        }
        const ULONGLONG fallbackMs = !watcher_.Active() ? kWpnNoWatchPollMs : (hasActiveToast_ ? kWpnRecentFallbackMs : kWpnIdleFallbackMs);
        const ULONGLONG backoffMs = WpnFailureBackoffMs(failures_), sinceRead = nowTick - lastPollAt_;
        if (sinceRead < backoffMs) {
            WaitStep(DWORD(backoffMs - sinceRead));
            return;
        }
        CheckShmHeader(nowTick);
        const bool dueFallback = first_ || (nowTick - lastPollAt_ >= fallbackMs);
        const bool dueDir = pendingPollAt_ != 0 && nowTick >= pendingPollAt_;
        if (dueFallback || dueDir) {
            ExecutePoll(dueDir && !dueFallback);
            return;
        }
        DWORD waitMs = NextWpnWaitMs(nowTick, watcher_.Active(), pendingPollAt_ != 0, pendingPollAt_, lastPollAt_, hasActiveToast_);
        if (watcher_.Active() && pendingPollAt_ == 0 && !shmPath_.empty()) {
            const ULONGLONG shmDue = lastShmCheckAt_ + kWpnShmCheckMs;
            const DWORD shmWait = shmDue > nowTick ? DWORD(std::min<ULONGLONG>(shmDue - nowTick, INFINITE - 1)) : 0;
            waitMs = std::min(waitMs, shmWait);
        }
        WaitStep(waitMs);
    }

    void CheckShmHeader(ULONGLONG nowTick)
    {
        if (!watcher_.Active() || first_ || pendingPollAt_ != 0 || shmPath_.empty())
            return;
        if (nowTick - lastShmCheckAt_ < kWpnShmCheckMs)
            return;
        lastShmCheckAt_ = nowTick;
        if (ignoreEcho_ && nowTick < suppressDirUntil_)
            return;
        const auto cur = ReadWpnShmStamp(shmPath_);
        if (cur && (!lastShmStamp_ || *cur != *lastShmStamp_))
            pendingPollAt_ = WpnChangeDeadline(nowTick, suppressDirUntil_, pendingPollAt_);
    }

    void HandleDeniedAccess(ULONGLONG nowTick)
    {
        if (nowTick - lastAccessCheckAt_ >= kWpnDeniedRetryMs) {
            lastAccessCheckAt_ = nowTick;
            try {
                access_ = listener_.GetAccessStatus();
            } catch (const winrt::hresult_error&) {
            }
            if (access_ == wunm::UserNotificationListenerAccessStatus::Allowed) {
                Log(L"listener: access Allowed");
                PublishAccess(true);
                first_ = true;
                lastPollAt_ = 0;
                if (watcher_.Open())
                    Log(L"listener: mirroring Windows notifications (watching WPN store)");
                return;
            }
        }
        WaitForSingleObject(wake_, kWpnDeniedRetryMs);
    }

    void HandleAccessLost(wunm::UserNotificationListenerAccessStatus nowAccess)
    {
        Log(L"listener: access %s", AccessName(nowAccess));
        access_ = nowAccess;
        PublishAccess(false);
        lastAccessCheckAt_ = GetTickCount64();
        watcher_.Close();
        seen_.clear();
        recentForeground_.clear();
        hasActiveToast_ = false;
        pendingPollAt_ = 0;
        lastToastSig_.reset();
        lastShmStamp_.reset();
        first_ = true;
    }

    void ExecutePoll(bool triggeredByDir)
    {
        pendingPollAt_ = 0;
        try {
            const auto preShm = ReadWpnShmStamp(shmPath_);
            const auto preSig = ReadWpnToastSignature(dbPath_);
            if (!first_ && preSig && lastToastSig_ && *preSig == *lastToastSig_) {
                if (always_.load(std::memory_order_relaxed))
                    RecordForegroundApp(recentForeground_, GetTickCount64());
                const ULONGLONG nowTick = GetTickCount64();
                if (!triggeredByDir && nowTick - lastAccessCheckAt_ >= kWpnIdleFallbackMs) {
                    lastAccessCheckAt_ = nowTick;
                    if (const auto nowAccess = listener_.GetAccessStatus(); nowAccess != wunm::UserNotificationListenerAccessStatus::Allowed) {
                        HandleAccessLost(nowAccess);
                        return;
                    }
                }
                if (preShm)
                    lastShmStamp_ = preShm;
                lastShmCheckAt_ = nowTick;
                lastPollAt_ = nowTick;
                failures_ = 0;
                return;
            }
            if (const auto nowAccess = listener_.GetAccessStatus(); nowAccess != wunm::UserNotificationListenerAccessStatus::Allowed) {
                HandleAccessLost(nowAccess);
                return;
            }
            const int before = posted_;
            const PollOutcome outcome = PollOnce(listener_, notify_, msg_, seen_, first_, always_.load(std::memory_order_relaxed), recentForeground_, posted_);
            if (outcome.accessLost) {
                HandleAccessLost(outcome.accessStatus);
                return;
            }
            // Leave changes during the read queued. The signature check filters our own writes
            // without losing a toast that arrived after GetNotificationsAsync took its snapshot.
            first_ = false;
            failures_ = 0;
            hasActiveToast_ = outcome.hasActiveToast;
            lastToastSig_ = preSig;
            if (preShm)
                lastShmStamp_ = preShm;
            // When the database cannot be read, stop self-triggered reads after one check with no new cards.
            ignoreEcho_ = !preSig && triggeredByDir && posted_ == before;
            const ULONGLONG afterPoll = GetTickCount64();
            lastPollAt_ = afterPoll;
            lastShmCheckAt_ = afterPoll;
            lastAccessCheckAt_ = afterPoll;
            suppressDirUntil_ = afterPoll + kWpnSelfEchoMs;
        } catch (const winrt::hresult_error& e) {
            if (ShouldLogWpnFailure(++failures_))
                Log(L"listener: read failed 0x%08X (%d in a row)", unsigned(e.code()), failures_);
            lastPollAt_ = GetTickCount64();
            RecheckAccessAfterFailure();
        }
    }

    void RecheckAccessAfterFailure()
    {
        try {
            const auto nowAccess = listener_.GetAccessStatus();
            if (nowAccess == access_)
                return;
            Log(L"listener: access %s", AccessName(nowAccess));
            access_ = nowAccess;
            PublishAccess(access_ == wunm::UserNotificationListenerAccessStatus::Allowed);
            lastAccessCheckAt_ = lastPollAt_;
            if (access_ != wunm::UserNotificationListenerAccessStatus::Allowed)
                HandleAccessLost(nowAccess);
        } catch (const winrt::hresult_error&) {
        }
    }

    void WaitStep(DWORD waitMs)
    {
        if (!watcher_.Active() || !watcher_.Event()) {
            WaitForSingleObject(wake_, waitMs);
            return;
        }
        HANDLE handles[2] = {wake_, watcher_.Event()};
        if (WaitForMultipleObjects(2, handles, FALSE, waitMs) != WAIT_OBJECT_0 + 1)
            return;
        const WatchEvent ev = watcher_.ConsumeChanged();
        const ULONGLONG now = GetTickCount64();
        if (ev == WatchEvent::None)
            return;
        if (ignoreEcho_ && now < suppressDirUntil_)
            return;
        pendingPollAt_ = WpnChangeDeadline(now, suppressDirUntil_, pendingPollAt_);
    }

    void PublishAccess(bool allowed)
    {
        accessAllowed_.store(allowed, std::memory_order_release);
        if (accessMsg_ && notify_)
            PostMessageW(notify_, accessMsg_, allowed ? 1 : 0, 0);
    }

    wunm::UserNotificationListener listener_;
    HWND notify_;
    UINT msg_;
    UINT accessMsg_;
    HANDLE wake_;
    std::atomic<bool>& accessAllowed_;
    const std::atomic<bool>& stop_;
    const std::atomic<bool>& always_;
    wunm::UserNotificationListenerAccessStatus access_;
    WpnDirWatcher watcher_;
    std::wstring dbPath_;
    std::wstring shmPath_;
    std::optional<WpnToastSignature> lastToastSig_;
    std::optional<WpnShmStamp> lastShmStamp_;
    std::map<uint32_t, SeenToast> seen_;
    std::vector<ForegroundApp> recentForeground_;
    bool first_ = true;
    bool hasActiveToast_ = false;
    ULONGLONG pendingPollAt_ = 0;
    int posted_ = 0;
    int failures_ = 0; // reads failed in a row: the next waits WpnFailureBackoffMs
    ULONGLONG lastPollAt_ = 0;
    ULONGLONG lastShmCheckAt_ = 0;
    ULONGLONG suppressDirUntil_ = 0;
    bool ignoreEcho_ = false;
    ULONGLONG lastAccessCheckAt_ = GetTickCount64();
    ULONGLONG lastWatchRetryAt_ = lastAccessCheckAt_;
};

} // namespace

std::optional<WpnToastSignature> ReadWpnToastSignature(const std::wstring& dbPath)
{
    if (dbPath.empty())
        return std::nullopt;
    const int needed = WideCharToMultiByte(CP_UTF8, 0, dbPath.data(), int(dbPath.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
        return std::nullopt;
    std::string utf8(size_t(needed), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, dbPath.data(), int(dbPath.size()), utf8.data(), needed, nullptr, nullptr) <= 0)
        return std::nullopt;

    sqlite3* rawDb = nullptr;
    const int openRc = sqlite3_open_v2(utf8.c_str(), &rawDb, SQLITE_OPEN_READONLY, nullptr);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db(rawDb, &sqlite3_close_v2);
    if (openRc != SQLITE_OK || !db)
        return std::nullopt;
    sqlite3_busy_timeout(db.get(), 20);
    if (sqlite3_exec(db.get(), "PRAGMA query_only=ON;", nullptr, nullptr, nullptr) != SQLITE_OK)
        return std::nullopt;

    sqlite3_stmt* rawStmt = nullptr;
    static constexpr const char* kSql = "SELECT Id, [Order], DataVersion, ArrivalTime, Payload FROM Notification WHERE Type LIKE 'toast%' ORDER BY Id";
    const int prepRc = sqlite3_prepare_v2(db.get(), kSql, -1, &rawStmt, nullptr);
    const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(rawStmt, &sqlite3_finalize);
    if (prepRc != SQLITE_OK || !stmt)
        return std::nullopt;

    WpnToastSignature sig{.hash = 14695981039346656037ULL, .count = 0};
    auto mixByte = [&](uint8_t b) {
        sig.hash ^= b;
        sig.hash *= 1099511628211ULL;
    };
    auto mixU64 = [&](uint64_t v) {
        for (int i = 0; i < 8; ++i)
            mixByte(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
    };

    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        ++sig.count;
        for (int col = 0; col < 4; ++col)
            mixU64(static_cast<uint64_t>(sqlite3_column_int64(stmt.get(), col)));
        const int blobBytes = sqlite3_column_bytes(stmt.get(), 4);
        mixU64(static_cast<uint64_t>(blobBytes));
        if (blobBytes > 0) {
            if (const void* blob = sqlite3_column_blob(stmt.get(), 4)) {
                for (const uint8_t b : std::span<const uint8_t>(static_cast<const uint8_t*>(blob), size_t(blobBytes)))
                    mixByte(b);
            }
        }
    }
    if (rc != SQLITE_DONE)
        return std::nullopt;
    return sig;
}

std::optional<WpnShmStamp> ReadWpnShmStamp(const std::wstring& shmPath)
{
    if (shmPath.empty())
        return std::nullopt;
    const HANDLE h = CreateFileW(shmPath.c_str(), FILE_READ_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return std::nullopt;
    std::array<uint8_t, 96> buf{};
    DWORD got = 0;
    const BOOL ok = ReadFile(h, buf.data(), DWORD(buf.size()), &got, nullptr);
    CloseHandle(h);
    if (!ok || got != buf.size() || std::memcmp(buf.data(), buf.data() + 48, 48) != 0)
        return std::nullopt;
    WpnShmStamp stamp;
    std::memcpy(stamp.header.data(), buf.data(), stamp.header.size());
    return stamp;
}

std::vector<Notice> DiffGoneToasts(const std::map<uint32_t, SeenToast>& seen, const std::map<uint32_t, SeenToast>& now, bool first, bool notifyAlways,
                                   const std::function<bool(const SeenToast&)>& senderInFront)
{
    std::vector<Notice> out;
    if (first)
        return out;
    for (const auto& [id, toast] : seen)
        if (toast.posted && !now.contains(id) && (!notifyAlways || (senderInFront && senderInFront(toast))))
            out.push_back(Notice{.source = L"windows", .externalId = id, .unread = false});
    return out;
}

NotificationListener::NotificationListener(HWND notify, UINT msg, UINT accessMsg)
    : notify_(notify),
      msg_(msg),
      accessMsg_(accessMsg),
      wake_(CreateEventW(nullptr, TRUE, FALSE, nullptr))
{
    thread_ = std::thread([this] { Run(); });
}

NotificationListener::~NotificationListener()
{
    stop_ = true;
    SetEvent(wake_);
    thread_.join();
    CloseHandle(wake_);
}

void NotificationListener::Run()
{
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    try {
        ListenerRunner(wunm::UserNotificationListener::Current(), notify_, msg_, accessMsg_, wake_, accessAllowed_, stop_, always_).Run();
    } catch (const winrt::hresult_error& e) {
        Log(L"listener: unavailable 0x%08X", unsigned(e.code()));
    }
    winrt::uninit_apartment();
}

} // namespace atrium
