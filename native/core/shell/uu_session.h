// Recognize UU Remote window pairs and debounce capture mode transitions.
#pragma once

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <string_view>
#include <vector>

namespace atrium {

// Observed with UU Remote 4.48.4.6020. A rendering hint, not a connection API.
struct UuWindows {
    std::vector<DWORD> hosts, tools;

    static bool HiddenTool(std::wstring_view cls, bool visible)
    {
        if (visible || !cls.starts_with(L"Qt"))
            return false;
        cls.remove_prefix(2);
        const auto n = cls.find_first_not_of(L"0123456789");
        return n != 0 && n != std::wstring_view::npos && cls.substr(n) == L"QWindowToolSaveBits";
    }

    static BOOL CALLBACK Collect(HWND hwnd, LPARAM param)
    {
        wchar_t name[128];
        const int len = GetClassNameW(hwnd, name, 128);
        if (!len)
            return TRUE;
        const std::wstring_view cls(name, size_t(len));
        const bool host = cls.starts_with(L"UURemoteClass_");
        if (!host && (!cls.starts_with(L"Qt") || !HiddenTool(cls, IsWindowVisible(hwnd) != FALSE)))
            return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        auto& candidates = *reinterpret_cast<UuWindows*>(param);
        if (pid)
            (host ? candidates.hosts : candidates.tools).push_back(pid);
        return TRUE;
    }

    // The server may run elevated. Match both owners by PID without opening the processes.
    bool MatchOwners() const
    {
        if (hosts.empty() || tools.empty())
            return false;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return false;
        bool host = false, tool = false;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
            if (!_wcsicmp(entry.szExeFile, L"GameViewerServer.exe"))
                host |= std::ranges::find(hosts, entry.th32ProcessID) != hosts.end();
            else if (!_wcsicmp(entry.szExeFile, L"GameViewer.exe"))
                tool |= std::ranges::find(tools, entry.th32ProcessID) != tools.end();
            if (host && tool)
                break;
        }
        CloseHandle(snap);
        return host && tool;
    }

    static bool Present()
    {
        UuWindows candidates;
        return EnumWindows(Collect, reinterpret_cast<LPARAM>(&candidates)) && candidates.MatchOwners();
    }
};

struct UuSession {
    bool active = false, raw = false;
    uint64_t since = 0, last = 0;

    bool Update(bool present, uint64_t now)
    {
        // A sleep or a long gap is not evidence of continuous presence.
        if (raw != present || now < last || now - last > 2500) {
            raw = present;
            since = now;
        }
        last = now;
        if (active != raw && now - since >= (raw ? 2000u : 5000u))
            active = raw;
        return active;
    }
};

} // namespace atrium
