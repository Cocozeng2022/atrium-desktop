#include "shell/file_search.h"

#include "log.h"
#include "win32_path.h"

#include "dir_walker.h"
#include "frecency_store.h"
#include "index_protocol.h"
#include "query.h"

#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>
#include <userenv.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <thread>
#include <utility>

namespace atrium::filesearch {

namespace {

constexpr DWORD kPipeConnectTimeoutMs = 2500;
constexpr DWORD kPipeQueryTimeoutMs = 5000;
constexpr DWORD kServiceProbeIntervalMs = 3000;
constexpr std::array<DWORD, 4> kMonitorBackoffMs = {3000, 15000, 30000, 60000};
constexpr DWORD kServiceInstallWaitMs = 60000;

struct ScopedWinHandle {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit ScopedWinHandle(HANDLE h = INVALID_HANDLE_VALUE) : handle(h) {}
    ~ScopedWinHandle() { Reset(); }
    ScopedWinHandle(const ScopedWinHandle&) = delete;
    ScopedWinHandle& operator=(const ScopedWinHandle&) = delete;
    bool Valid() const { return handle != INVALID_HANDLE_VALUE && handle != nullptr; }
    void Reset(HANDLE next = INVALID_HANDLE_VALUE)
    {
        if (Valid())
            CloseHandle(handle);
        handle = next;
    }
};

struct ScopedScHandle {
    SC_HANDLE handle = nullptr;
    explicit ScopedScHandle(SC_HANDLE h) : handle(h) {}
    ~ScopedScHandle()
    {
        if (handle != nullptr)
            CloseServiceHandle(handle);
    }
    ScopedScHandle(const ScopedScHandle&) = delete;
    ScopedScHandle& operator=(const ScopedScHandle&) = delete;
};

FILETIME UnpackFileTime(uint64_t packed)
{
    FILETIME ft{};
    ft.dwLowDateTime = static_cast<DWORD>(packed & 0xFFFFFFFFULL);
    ft.dwHighDateTime = static_cast<DWORD>(packed >> 32);
    return ft;
}

std::wstring KnownFolderString(REFKNOWNFOLDERID id)
{
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) || raw == nullptr)
        return {};
    std::wstring path(raw);
    CoTaskMemFree(raw);
    return atrium::index::NormalizeVolumeRoot(path);
}

std::wstring EnvFolderString(const wchar_t* name)
{
    const DWORD len = GetEnvironmentVariableW(name, nullptr, 0);
    if (len == 0 || len > 32768)
        return {};
    std::wstring value(len, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), len);
    if (written == 0 || written >= len)
        return {};
    value.resize(written);
    return atrium::index::NormalizeVolumeRoot(value);
}

std::wstring CurrentUserProfileDir()
{
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken))
        return {};
    const ScopedWinHandle token(rawToken);
    DWORD len = 0;
    GetUserProfileDirectoryW(token.handle, nullptr, &len);
    if (len == 0)
        return {};
    std::wstring dir(len, L'\0');
    if (!GetUserProfileDirectoryW(token.handle, dir.data(), &len))
        return {};
    while (!dir.empty() && dir.back() == L'\0')
        dir.pop_back();
    return atrium::index::NormalizeVolumeRoot(dir);
}

bool DirectoryExists(const std::wstring& path)
{
    if (path.empty())
        return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsSubdirectoryOrSame(std::wstring_view childFolded, std::wstring_view parentFolded)
{
    if (!childFolded.starts_with(parentFolded))
        return false;
    return childFolded.size() == parentFolded.size() || childFolded[parentFolded.size()] == L'\\';
}

std::vector<std::wstring> DiscoverFallbackRoots()
{
    const std::array<KNOWNFOLDERID, 7> knownIds = {
        FOLDERID_Desktop, FOLDERID_Documents, FOLDERID_Downloads, FOLDERID_Pictures, FOLDERID_Music, FOLDERID_Videos, FOLDERID_PublicDesktop,
    };

    std::vector<std::wstring> candidates;
    for (const KNOWNFOLDERID& id : knownIds) {
        std::wstring p = KnownFolderString(id);
        if (DirectoryExists(p))
            candidates.push_back(std::move(p));
    }
    for (const wchar_t* envName : {L"OneDrive", L"OneDriveConsumer", L"OneDriveCommercial"}) {
        std::wstring p = EnvFolderString(envName);
        if (DirectoryExists(p))
            candidates.push_back(std::move(p));
    }

    // Sort shortest first so outer roots (e.g. OneDrive) subsume redirected inner roots (e.g. OneDrive\Desktop).
    std::ranges::sort(candidates, [](const std::wstring& a, const std::wstring& b) { return a.size() < b.size(); });

    std::vector<std::wstring> result;
    std::vector<std::wstring> foldedResult;
    for (std::wstring& cand : candidates) {
        const std::wstring folded = atrium::index::FoldString(cand);
        const bool covered = std::ranges::any_of(foldedResult, [&folded](const std::wstring& existing) { return IsSubdirectoryOrSame(folded, existing); });
        if (!covered) {
            foldedResult.push_back(folded);
            result.push_back(std::move(cand));
        }
    }
    return result;
}

std::wstring DefaultBundledIndexerPath()
{
    std::wstring exeDir = ParentDirectoryPath(ModulePath());
    if (exeDir.empty())
        return {};
    if (exeDir.back() != L'\\')
        exeDir.push_back(L'\\');
    exeDir += L"AtriumIndexer.exe";
    return exeDir;
}

HANDLE ConnectServicePipe(const std::wstring& pipeName, bool requireSystemServer)
{
    const DWORD flags = FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 3; ++attempt) {
        pipe = CreateFileW(pipeName.c_str(), atrium::index::kIndexerPipeClientAccess, 0, nullptr, OPEN_EXISTING, flags, nullptr);
        if (pipe != INVALID_HANDLE_VALUE)
            break;
        if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(pipeName.c_str(), kPipeConnectTimeoutMs))
            return INVALID_HANDLE_VALUE;
    }
    if (pipe == INVALID_HANDLE_VALUE)
        return INVALID_HANDLE_VALUE;

    if (requireSystemServer && !atrium::index::VerifyPipeServerIsSystem(pipe)) {
        Log(L"filesearch: rejected pipe server not running as LocalSystem");
        CloseHandle(pipe);
        return INVALID_HANDLE_VALUE;
    }

    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
        CloseHandle(pipe);
        return INVALID_HANDLE_VALUE;
    }
    return pipe;
}

struct FallbackRoot {
    std::wstring rootPath;
    mutable std::shared_mutex mutex;
    atrium::index::DirectoryIndex index;
    std::atomic<bool> ready{false};
    std::atomic<uint64_t> fileCount{0};
    std::thread watcher;
};

struct PendingQuery {
    uint32_t id = 0;
    std::wstring text;
    size_t maxResults = 50;
    bool sortNewestFirst = false;
};

} // namespace

struct FileSearch::Impl {
    HWND notify = nullptr;
    UINT message = 0;
    Options options;
    std::wstring effectivePipeName;
    std::wstring effectiveBundledIndexerPath;

    std::mutex lifecycleMutex;
    bool started = false;
    ScopedWinHandle stopEvent;
    ScopedWinHandle monitorWakeEvent;
    std::atomic<bool> monitorResetBackoff{false};

    // Service pipe state (guarded by pipeMutex).
    std::mutex pipeMutex;
    ScopedWinHandle servicePipe;
    ScopedWinHandle pipeIoEvent;
    bool pipeHelloSent = false;
    uint32_t serverProtocol = atrium::index::kProtocolVersionV1;

    // Cached VERSIONINFO build for bundled AtriumIndexer.exe (accessed on monitor thread).
    uint64_t cachedExeMtime = 0;
    uint64_t cachedExeSize = 0;
    uint32_t cachedLocalBuild = 0;
    bool hasCachedLocalBuild = false;

    // Fallback user-folder index state.
    mutable std::shared_mutex fallbackListMutex;
    ScopedWinHandle fallbackStopEvent;
    std::vector<std::unique_ptr<FallbackRoot>> fallbackRoots;
    std::thread fallbackBuilderThread;
    std::atomic<bool> fallbackActive{false};
    std::atomic<bool> fallbackIndexing{false};
    std::wstring userProfileDir;

    // Status snapshot (guarded by statusMutex).
    mutable std::mutex statusMutex;
    Status status;

    // Async query dispatch & cancellation state (guarded by queryMutex).
    std::mutex queryMutex;
    std::condition_variable queryCv;
    bool queryStop = false;
    std::atomic<uint32_t> nextRequestId{0};
    std::atomic<uint32_t> latestRequestId{0};
    std::optional<PendingQuery> pendingQuery;
    std::vector<std::wstring> pendingOpened;
    uint32_t completedId = 0;
    std::vector<Result> completedResults;
    uint64_t completedTotalMatches = 0;
    bool completedTaken = true;

    // Local in-memory frecency table used when running in UserFolders fallback mode.
    mutable std::mutex frecencyMutex;
    atrium::index::FrecencyTable fallbackFrecency;

    std::thread queryThread;
    std::thread monitorThread;

    Impl(HWND notifyWnd, UINT msg, Options opts)
        : notify(notifyWnd),
          message(msg),
          options(std::move(opts)),
          effectivePipeName(options.pipeName.empty() ? std::wstring(atrium::index::kIndexerPipeName) : options.pipeName),
          effectiveBundledIndexerPath(options.bundledIndexerExePath.empty() ? DefaultBundledIndexerPath() : options.bundledIndexerExePath),
          userProfileDir(CurrentUserProfileDir())
    {
    }

    void WakeMonitor(bool resetBackoff = true)
    {
        if (resetBackoff)
            monitorResetBackoff.store(true, std::memory_order_release);
        if (monitorWakeEvent.Valid())
            SetEvent(monitorWakeEvent.handle);
    }

    void ResetPipeLocked()
    {
        servicePipe.Reset();
        pipeHelloSent = false;
        serverProtocol = atrium::index::kProtocolVersionV1;
    }

    bool EnsureConnectedWithHelloLocked()
    {
        if (!pipeIoEvent.Valid())
            pipeIoEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!pipeIoEvent.Valid())
            return false;

        if (!servicePipe.Valid()) {
            servicePipe.Reset(ConnectServicePipe(effectivePipeName, options.requireSystemServer));
            pipeHelloSent = false;
            serverProtocol = atrium::index::kProtocolVersionV1;
            if (!servicePipe.Valid())
                return false;
        }

        if (!pipeHelloSent) {
            std::vector<uint8_t> helloBytes;
            if (!atrium::index::EncodeClientHello(atrium::index::ClientHelloMsg{atrium::index::kProtocolVersion}, helloBytes)) {
                ResetPipeLocked();
                return false;
            }
            OVERLAPPED ov{};
            ov.hEvent = pipeIoEvent.handle;
            if (!atrium::index::SendPipeMessage(servicePipe.handle, ov, stopEvent.handle, kPipeConnectTimeoutMs, helloBytes)) {
                ResetPipeLocked();
                return false;
            }
            pipeHelloSent = true;
        }
        return true;
    }

    uint32_t ReadBundledIndexerBuild()
    {
        if (effectiveBundledIndexerPath.empty())
            return 0;
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        if (!GetFileAttributesExW(effectiveBundledIndexerPath.c_str(), GetFileExInfoStandard, &attrs) ||
            (attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            hasCachedLocalBuild = false;
            cachedLocalBuild = 0;
            return 0;
        }
        const uint64_t mtime = (static_cast<uint64_t>(attrs.ftLastWriteTime.dwHighDateTime) << 32) | attrs.ftLastWriteTime.dwLowDateTime;
        const uint64_t fsize = (static_cast<uint64_t>(attrs.nFileSizeHigh) << 32) | attrs.nFileSizeLow;
        if (hasCachedLocalBuild && mtime == cachedExeMtime && fsize == cachedExeSize)
            return cachedLocalBuild;
        cachedLocalBuild = atrium::index::ReadIndexerBuildFromExecutable(effectiveBundledIndexerPath);
        cachedExeMtime = mtime;
        cachedExeSize = fsize;
        hasCachedLocalBuild = true;
        return cachedLocalBuild;
    }

    bool ProbeServiceLocked(atrium::index::StatusReplyMsg& replyOut)
    {
        const bool hadExistingPipe = servicePipe.Valid();
        for (int attempt = 0; attempt < (hadExistingPipe ? 2 : 1); ++attempt) {
            if (!EnsureConnectedWithHelloLocked())
                return false;

            std::vector<uint8_t> req;
            std::vector<uint8_t> rep;
            if (!atrium::index::EncodeStatusRequest(req))
                return false;

            OVERLAPPED ov{};
            ov.hEvent = pipeIoEvent.handle;
            if (atrium::index::SendPipeMessage(servicePipe.handle, ov, stopEvent.handle, kPipeConnectTimeoutMs, req) &&
                atrium::index::ReceivePipeMessage(servicePipe.handle, ov, stopEvent.handle, kPipeConnectTimeoutMs, rep) &&
                atrium::index::DecodeStatusReply(rep.data(), rep.size(), replyOut)) {
                serverProtocol = replyOut.protocolVersion;
                return true;
            }

            ResetPipeLocked();
        }
        return false;
    }

    bool QueryService(const PendingQuery& req, std::vector<Result>& out, uint64_t& totalMatchesOut)
    {
        out.clear();
        totalMatchesOut = 0;
        std::lock_guard lock(pipeMutex);
        if (!pipeIoEvent.Valid())
            pipeIoEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!pipeIoEvent.Valid())
            return false;

        atrium::index::QueryRequestMsg wireReq;
        wireReq.requestId = req.id;
        wireReq.maxResults = static_cast<uint32_t>(std::clamp<size_t>(req.maxResults, 1, atrium::index::kMaxQueryResults));
        wireReq.flags = req.sortNewestFirst ? atrium::index::kQueryFlagSortNewest : 0u;
        wireReq.text = req.text;
        std::vector<uint8_t> reqBytes;
        if (!atrium::index::EncodeQueryRequest(wireReq, reqBytes))
            return false;

        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!EnsureConnectedWithHelloLocked())
                return false;
            OVERLAPPED ov{};
            ov.hEvent = pipeIoEvent.handle;
            std::vector<uint8_t> replyBytes;
            atrium::index::QueryReplyMsg reply;
            if (atrium::index::SendPipeMessage(servicePipe.handle, ov, stopEvent.handle, kPipeQueryTimeoutMs, reqBytes) &&
                atrium::index::ReceivePipeMessage(servicePipe.handle, ov, stopEvent.handle, kPipeQueryTimeoutMs, replyBytes) &&
                atrium::index::DecodeQueryReply(replyBytes.data(), replyBytes.size(), reply)) {
                out.reserve(reply.items.size());
                for (const atrium::index::QueryReplyItem& item : reply.items) {
                    Result r;
                    r.path = item.fullPath;
                    r.folder = (item.flags & atrium::index::kItemFlagFolder) != 0;
                    r.size = item.size;
                    r.modified = UnpackFileTime(item.lastWrite);
                    out.push_back(std::move(r));
                }
                totalMatchesOut = std::max<uint64_t>(reply.totalMatches, out.size());
                return true;
            }
            ResetPipeLocked();
            WakeMonitor();
        }
        return false;
    }

    void SendOpenedToService(const std::wstring& path)
    {
        if (path.empty())
            return;
        std::lock_guard lock(pipeMutex);
        if (!EnsureConnectedWithHelloLocked())
            return;
        if (serverProtocol < 2u)
            return;
        std::vector<uint8_t> openedBytes;
        if (!atrium::index::EncodeOpenedRequest(atrium::index::OpenedRequestMsg{path}, openedBytes))
            return;
        OVERLAPPED ov{};
        ov.hEvent = pipeIoEvent.handle;
        if (!atrium::index::SendPipeMessage(servicePipe.handle, ov, stopEvent.handle, kPipeConnectTimeoutMs, openedBytes)) {
            ResetPipeLocked();
            WakeMonitor();
        }
    }

    void QueryFallback(const PendingQuery& req, std::vector<Result>& out, uint64_t& totalMatchesOut) const
    {
        out.clear();
        totalMatchesOut = 0;
        const atrium::index::ParsedQuery parsed = atrium::index::ParseQuery(req.text);
        if (parsed.empty)
            return;

        atrium::index::QueryContext ctx;
        ctx.userProfileDir = userProfileDir;
        ctx.enforcePrivacy = false;
        ctx.maxResults = std::clamp<size_t>(req.maxResults, 1, atrium::index::kMaxQueryResults);
        ctx.sortMode = req.sortNewestFirst ? atrium::index::QuerySortMode::NewestFirst : atrium::index::QuerySortMode::Relevance;
        {
            std::lock_guard fLock(frecencyMutex);
            ctx.frecency = fallbackFrecency.Snapshot();
        }

        std::shared_lock listLock(fallbackListMutex);
        std::vector<std::shared_lock<std::shared_mutex>> locks;
        std::vector<const atrium::index::VolumeStore*> stores;
        locks.reserve(fallbackRoots.size());
        stores.reserve(fallbackRoots.size());
        for (const auto& root : fallbackRoots) {
            if (!root || !root->ready.load(std::memory_order_acquire))
                continue;
            locks.emplace_back(root->mutex);
            stores.push_back(&root->index.Store());
        }
        if (stores.empty())
            return;

        const atrium::index::SearchResult sr = atrium::index::ExecuteQuery(stores, parsed, ctx);
        totalMatchesOut = std::max<uint64_t>(sr.totalMatches, sr.items.size());
        out.reserve(sr.items.size());
        for (const atrium::index::SearchHit& hit : sr.items) {
            Result r;
            r.path = hit.path;
            r.folder = hit.folder;
            r.size = hit.size;
            r.modified = UnpackFileTime(hit.lastWrite);
            out.push_back(std::move(r));
        }
    }

    uint64_t CountFallbackFiles() const
    {
        std::shared_lock listLock(fallbackListMutex);
        uint64_t total = 0;
        for (const auto& root : fallbackRoots) {
            if (root)
                total += root->fileCount.load(std::memory_order_relaxed);
        }
        return total;
    }

    void UpdateFallbackStatus()
    {
        const uint64_t files = CountFallbackFiles();
        const bool indexing = fallbackIndexing.load(std::memory_order_acquire);
        std::lock_guard lock(statusMutex);
        if (status.source == Source::Service)
            return;
        status.serviceRunning = false;
        status.indexing = indexing;
        status.files = files;
        status.source = Source::UserFolders;
    }

    void StartFallback()
    {
        if (fallbackActive.exchange(true, std::memory_order_acq_rel))
            return;
        fallbackStopEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!fallbackStopEvent.Valid()) {
            fallbackActive.store(false, std::memory_order_release);
            return;
        }

        fallbackIndexing.store(true, std::memory_order_release);
        UpdateFallbackStatus();
        fallbackBuilderThread = std::thread([this] { BuildAndWatchFallback(); });
    }

    void StopFallback()
    {
        if (!fallbackActive.exchange(false, std::memory_order_acq_rel))
            return;
        if (fallbackStopEvent.Valid())
            SetEvent(fallbackStopEvent.handle);
        if (fallbackBuilderThread.joinable())
            fallbackBuilderThread.join();

        std::vector<std::unique_ptr<FallbackRoot>> toJoin;
        {
            std::unique_lock listLock(fallbackListMutex);
            toJoin.swap(fallbackRoots);
        }
        for (auto& root : toJoin) {
            if (root && root->watcher.joinable())
                root->watcher.join();
        }
        fallbackIndexing.store(false, std::memory_order_release);
        fallbackStopEvent.Reset();
    }

    void BuildAndWatchFallback()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        const std::vector<std::wstring> roots = options.fallbackRootsOverride.empty() ? DiscoverFallbackRoots() : options.fallbackRootsOverride;
        HANDLE stopEv = fallbackStopEvent.handle;

        for (const std::wstring& rootPath : roots) {
            if (WaitForSingleObject(stopEv, 0) != WAIT_TIMEOUT)
                break;

            auto item = std::make_unique<FallbackRoot>();
            item->rootPath = rootPath;
            atrium::index::DirWalkOptions opts;
            opts.backgroundIoPriority = true;
            opts.stopEvent = stopEv;
            if (!item->index.WalkFull(rootPath, opts))
                continue;

            const size_t count = item->index.Store().Size();
            item->fileCount.store(count, std::memory_order_release);
            item->ready.store(true, std::memory_order_release);

            FallbackRoot* raw = item.get();
            {
                std::unique_lock listLock(fallbackListMutex);
                fallbackRoots.push_back(std::move(item));
            }
            raw->watcher = std::thread([this, raw, stopEv] {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                atrium::index::RunDirectoryWatchLoop(raw->rootPath, raw->index, raw->mutex, stopEv, [this, raw] {
                    size_t count = 0;
                    {
                        std::shared_lock lock(raw->mutex);
                        count = raw->index.Store().Size();
                    }
                    raw->fileCount.store(count, std::memory_order_release);
                    UpdateFallbackStatus();
                });
            });
            UpdateFallbackStatus();
        }

        fallbackIndexing.store(false, std::memory_order_release);
        UpdateFallbackStatus();
    }

    void RunMonitorLoop()
    {
        size_t idleStreak = 0;
        while (WaitForSingleObject(stopEvent.handle, 0) == WAIT_TIMEOUT) {
            atrium::index::StatusReplyMsg svcStatus{};
            bool connected = false;
            {
                std::lock_guard lock(pipeMutex);
                connected = ProbeServiceLocked(svcStatus);
            }

            bool activeIndexing = false;
            if (connected) {
                const uint32_t localBuild = ReadBundledIndexerBuild();
                activeIndexing = (svcStatus.state == atrium::index::IndexerState::Indexing);
                {
                    std::lock_guard lock(statusMutex);
                    status.serviceInstalled = true;
                    status.serviceRunning = true;
                    status.indexing = activeIndexing;
                    status.files = svcStatus.files;
                    status.source = Source::Service;
                    status.serviceBuild = svcStatus.serviceBuild;
                    status.serviceOutdated = (localBuild > 0 && localBuild > svcStatus.serviceBuild);
                }
                StopFallback();
            } else {
                const bool installed = options.pipeName.empty() ? ServiceInstalled() : false;
                {
                    std::lock_guard lock(statusMutex);
                    status.serviceInstalled = installed;
                    status.serviceRunning = false;
                    status.serviceBuild = 0;
                    status.serviceOutdated = false;
                    if (status.source == Source::Service)
                        status.source = Source::UserFolders;
                }
                StartFallback();
                UpdateFallbackStatus();
            }

            if (activeIndexing || monitorResetBackoff.exchange(false, std::memory_order_acq_rel))
                idleStreak = 0;

            const DWORD waitMs = activeIndexing ? kServiceProbeIntervalMs : kMonitorBackoffMs[std::min(idleStreak, kMonitorBackoffMs.size() - 1)];
            if (!activeIndexing && idleStreak + 1 < kMonitorBackoffMs.size())
                ++idleStreak;

            HANDLE handles[2] = {stopEvent.handle, monitorWakeEvent.handle};
            const DWORD handleCount = monitorWakeEvent.Valid() ? 2u : 1u;
            const DWORD waited = WaitForMultipleObjects(handleCount, handles, FALSE, waitMs);
            if (waited == WAIT_OBJECT_0 || waited == WAIT_FAILED)
                break;
            if (waited == WAIT_OBJECT_0 + 1)
                idleStreak = 0;
        }
    }

    void RunQueryLoop()
    {
        for (;;) {
            std::vector<std::wstring> openedBatch;
            std::optional<PendingQuery> reqOpt;
            {
                std::unique_lock lock(queryMutex);
                queryCv.wait(lock, [this] { return queryStop || !pendingOpened.empty() || pendingQuery.has_value(); });
                if (queryStop)
                    break;
                if (!pendingOpened.empty())
                    openedBatch.swap(pendingOpened);
                if (pendingQuery.has_value()) {
                    reqOpt = std::move(*pendingQuery);
                    pendingQuery.reset();
                }
            }

            if (!openedBatch.empty()) {
                Source currentSource = Source::None;
                {
                    std::lock_guard lock(statusMutex);
                    currentSource = status.source;
                }
                if (currentSource == Source::Service) {
                    for (const std::wstring& p : openedBatch)
                        SendOpenedToService(p);
                }
            }

            if (!reqOpt.has_value())
                continue;
            const PendingQuery& req = *reqOpt;
            if (req.id != latestRequestId.load(std::memory_order_acquire))
                continue;

            std::vector<Result> results;
            uint64_t totalMatches = 0;
            if (!req.text.empty()) {
                Source currentSource = Source::None;
                {
                    std::lock_guard lock(statusMutex);
                    currentSource = status.source;
                }
                if (currentSource == Source::Service) {
                    if (!QueryService(req, results, totalMatches)) {
                        QueryFallback(req, results, totalMatches);
                    }
                } else {
                    QueryFallback(req, results, totalMatches);
                }
            }

            bool deliver = false;
            {
                std::lock_guard lock(queryMutex);
                if (!queryStop && req.id == latestRequestId.load(std::memory_order_acquire)) {
                    completedId = req.id;
                    completedResults = std::move(results);
                    completedTotalMatches = totalMatches;
                    completedTaken = false;
                    deliver = true;
                }
            }
            if (deliver && notify != nullptr && message != 0)
                PostMessageW(notify, message, static_cast<WPARAM>(req.id), 0);
        }
    }
};

FileSearch::FileSearch(HWND notify, UINT message, Options options) : impl_(std::make_unique<Impl>(notify, message, std::move(options))) {}

FileSearch::~FileSearch() { Stop(); }

void FileSearch::Start()
{
    std::lock_guard lock(impl_->lifecycleMutex);
    if (impl_->started)
        return;
    impl_->stopEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    impl_->monitorWakeEvent.Reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!impl_->stopEvent.Valid() || !impl_->monitorWakeEvent.Valid()) {
        impl_->stopEvent.Reset();
        impl_->monitorWakeEvent.Reset();
        return;
    }
    impl_->monitorResetBackoff.store(false, std::memory_order_release);
    {
        std::lock_guard qLock(impl_->queryMutex);
        impl_->queryStop = false;
    }
    impl_->queryThread = std::thread([impl = impl_.get()] { impl->RunQueryLoop(); });
    impl_->monitorThread = std::thread([impl = impl_.get()] { impl->RunMonitorLoop(); });
    impl_->started = true;
}

void FileSearch::Stop()
{
    std::lock_guard lock(impl_->lifecycleMutex);
    if (!impl_->started)
        return;
    if (impl_->stopEvent.Valid())
        SetEvent(impl_->stopEvent.handle);
    {
        std::lock_guard qLock(impl_->queryMutex);
        impl_->queryStop = true;
        impl_->pendingQuery.reset();
        impl_->pendingOpened.clear();
    }
    impl_->queryCv.notify_all();

    if (impl_->monitorThread.joinable())
        impl_->monitorThread.join();
    if (impl_->queryThread.joinable())
        impl_->queryThread.join();
    impl_->StopFallback();
    {
        std::lock_guard pLock(impl_->pipeMutex);
        impl_->ResetPipeLocked();
        impl_->pipeIoEvent.Reset();
    }
    impl_->stopEvent.Reset();
    impl_->monitorWakeEvent.Reset();
    impl_->started = false;
}

uint32_t FileSearch::Query(std::wstring text, size_t maxResults, bool sortNewestFirst)
{
    const uint32_t id = impl_->nextRequestId.fetch_add(1, std::memory_order_acq_rel) + 1;
    impl_->latestRequestId.store(id, std::memory_order_release);
    {
        std::lock_guard lock(impl_->queryMutex);
        impl_->pendingQuery = PendingQuery{id, std::move(text), maxResults, sortNewestFirst};
        impl_->completedTaken = true;
        impl_->completedResults.clear();
        impl_->completedTotalMatches = 0;
    }
    impl_->queryCv.notify_one();
    impl_->WakeMonitor();
    return id;
}

bool FileSearch::Take(uint32_t requestId, std::vector<Result>& out, uint64_t* totalMatchesOut)
{
    std::lock_guard lock(impl_->queryMutex);
    if (impl_->completedTaken || impl_->completedId != requestId || impl_->latestRequestId.load(std::memory_order_acquire) != requestId)
        return false;
    out = std::move(impl_->completedResults);
    if (totalMatchesOut != nullptr)
        *totalMatchesOut = impl_->completedTotalMatches;
    impl_->completedTaken = true;
    return true;
}

void FileSearch::NoteOpened(const std::wstring& path)
{
    if (path.empty() || path.size() > atrium::index::kMaxPathChars)
        return;
    {
        std::lock_guard fLock(impl_->frecencyMutex);
        impl_->fallbackFrecency.NoteOpened(path);
    }
    {
        std::lock_guard lock(impl_->queryMutex);
        if (impl_->pendingOpened.size() >= 64u)
            impl_->pendingOpened.erase(impl_->pendingOpened.begin());
        impl_->pendingOpened.push_back(path);
    }
    impl_->queryCv.notify_one();
}

Status FileSearch::GetStatus() const
{
    std::lock_guard lock(impl_->statusMutex);
    return impl_->status;
}

bool ServiceInstalled()
{
    const ScopedScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (scm.handle == nullptr)
        return false;
    const ScopedScHandle svc(OpenServiceW(scm.handle, atrium::index::kIndexerServiceName, SERVICE_QUERY_STATUS));
    return svc.handle != nullptr;
}

bool SetServiceInstalled(HWND owner, bool install)
{
    const std::wstring exeDir = ParentDirectoryPath(ModulePath());
    if (exeDir.empty())
        return false;
    std::wstring indexerExe = exeDir;
    if (!indexerExe.empty() && indexerExe.back() != L'\\')
        indexerExe.push_back(L'\\');
    indexerExe += L"AtriumIndexer.exe";
    if (GetFileAttributesW(indexerExe.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = indexerExe.c_str();
    sei.lpParameters = install ? L"--install" : L"--uninstall";
    sei.lpDirectory = exeDir.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei) || sei.hProcess == nullptr)
        return false;

    const ScopedWinHandle proc(sei.hProcess);
    if (WaitForSingleObject(proc.handle, kServiceInstallWaitMs) != WAIT_OBJECT_0)
        return false;
    DWORD exitCode = 1;
    return GetExitCodeProcess(proc.handle, &exitCode) && exitCode == 0;
}

} // namespace atrium::filesearch
