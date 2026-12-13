// Async local file search client backed by AtriumIndexer service or in-process user-folder fallback.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace atrium::filesearch {

struct Result {
    std::wstring path;
    bool folder = false;
    uint64_t size = 0;
    FILETIME modified{};
};

enum class Source { None, Service, UserFolders };

struct Status {
    bool serviceInstalled = false;
    bool serviceRunning = false;
    bool indexing = false;
    uint64_t files = 0;
    Source source = Source::None;
    uint32_t serviceBuild = 0;
    bool serviceOutdated = false;
};

struct Options {
    std::wstring pipeName;              // empty => default \\.\pipe\AtriumIndexer
    std::wstring bundledIndexerExePath; // empty => AtriumIndexer.exe next to current executable
    bool requireSystemServer = true;    // false only for isolated non-SYSTEM loopback tests
    std::vector<std::wstring> fallbackRootsOverride; // empty => standard UserFolders discovery
};

class FileSearch {
public:
    FileSearch(HWND notify, UINT message, Options options = {});
    ~FileSearch();

    FileSearch(const FileSearch&) = delete;
    FileSearch& operator=(const FileSearch&) = delete;

    void Start();
    void Stop();
    uint32_t Query(std::wstring text, size_t maxResults, bool sortNewestFirst = false);
    bool Take(uint32_t requestId, std::vector<Result>& out, uint64_t* totalMatchesOut = nullptr);
    void NoteOpened(const std::wstring& path);
    Status GetStatus() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

bool ServiceInstalled();
bool SetServiceInstalled(HWND owner, bool install);

} // namespace atrium::filesearch
