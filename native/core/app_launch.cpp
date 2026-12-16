#include "app_launch.h"

#include "guard_process.h"
#include "host_messages.h"
#include "lifecycle_server.h"
#include "localization.h"
#include "log.h"
#include "settings.h"
#include "shell/app_registration.h"
#include "shell/desktop_agent_host.h"
#include "shell/logon_task.h"
#include "shell/process_integrity.h"
#include "shell/shell_launch.h"
#include "win32_path.h"

#include <shellapi.h>

#include <chrono>
#include <thread>
#include <vector>

namespace atrium {

namespace {

struct AtriumWindowInfo {
    DWORD pid = 0;
    std::wstring imagePath;
};

AtriumWindowInfo VerifiedAtriumWindowInfo(HWND window)
{
    if (!window)
        return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid)
        return {};
    const std::wstring image = ProcessImagePath(pid);
    const size_t slash = image.find_last_of(L"\\/");
    const std::wstring base = slash == std::wstring::npos ? image : image.substr(slash + 1);
    if (!image.empty() && FoldCase(base) == L"atrium.exe")
        return {pid, image};
    return {};
}

bool AdvanceGenerationOrRelease(HANDLE mutex, int& exitCode, const wchar_t* reason)
{
    if (AdvanceInstanceGeneration())
        return true;
    Log(L"core: could not advance instance generation (%s); exiting", reason);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    exitCode = 1;
    return false;
}

bool SignalOtherOpenSettings(HWND other)
{
    if (other && PostMessageW(other, WM_OPEN_SETTINGS, 0, 0) != 0)
        return true;
    const DWORD err = other ? GetLastError() : ERROR_ACCESS_DENIED;
    if (other && err != ERROR_ACCESS_DENIED)
        return false;
    const std::wstring selfExe = ModulePath();
    const bool sameOrUnknown = !other || SameExecutableWindow(other, selfExe);
    const AtriumWindowInfo otherInfo = VerifiedAtriumWindowInfo(other);
    if (!sameOrUnknown && otherInfo.imagePath.empty())
        return false;
    LifecycleReply reply;
    return SendLifecycleCommand(L"open-settings", {}, &reply, {}, 2000, otherInfo.pid, sameOrUnknown ? selfExe : otherInfo.imagePath) && reply.ok;
}

bool QuitOtherInstance(HWND other, DWORD timeoutMs, const std::wstring& expectedExePath = {})
{
    const AtriumWindowInfo otherInfo = VerifiedAtriumWindowInfo(other);
    DWORD pid = otherInfo.pid;
    if (!pid) {
        LifecycleReply ping;
        if (SendLifecycleCommand(L"ping", {}, &ping, {}, 2000, 0, expectedExePath) && ping.ok)
            pid = ping.pid;
    }
    HANDLE process = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    bool sent = other && PostMessageW(other, WM_CLOSE, 0, 0) != 0;
    if (!sent) {
        const DWORD err = other ? GetLastError() : ERROR_ACCESS_DENIED;
        if (!other || err == ERROR_ACCESS_DENIED) {
            LifecycleReply reply;
            sent = SendLifecycleCommand(L"quit", {}, &reply, {}, 2000, pid, expectedExePath) && reply.ok;
        }
    }
    if (!sent) {
        if (process)
            CloseHandle(process);
        return false;
    }
    bool exited = false;
    if (process) {
        exited = WaitForSingleObject(process, timeoutMs) == WAIT_OBJECT_0;
        CloseHandle(process);
    } else {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        while (GetTickCount64() < deadline) {
            LifecycleReply ping;
            if (!SendLifecycleCommand(L"ping", {}, &ping, {}, 250, pid, expectedExePath) || !ping.ok) {
                exited = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    WaitForGuard();
    return exited;
}

void OpenSettingsImpl(const wchar_t* page, bool showErrorUi)
{
    const std::wstring dir = ExeDir();
    std::vector<std::wstring> candidates = {dir + L"\\Settings\\Atrium.Settings.exe", dir + L"\\Atrium.Settings.exe"};
    // A development build (native\build\win-x64\Release): the packaged settings app of the same repository.
    for (std::wstring up = dir; IsDevelopmentBuild(); candidates.push_back(up + L"\\dist\\Development\\Atrium\\Settings\\Atrium.Settings.exe")) {
        const size_t pos = up.find_last_of(L'\\');
        if (pos == std::wstring::npos || pos <= 2)
            break;
        up.resize(pos);
    }
    const std::wstring args = FormatSettingsLaunchArgs(page, DataDirectoryArgs());
    for (const std::wstring& exe : candidates) {
        if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES)
            continue;
        // The settings app keeps a single instance itself and activates it; fail closed if delegation fails.
        LaunchRequest req;
        req.target = exe;
        req.parameters = args;
        req.kind = LaunchTargetKind::Executable;
        req.privilege = LaunchPrivilege::ShellDefault;
        req.show = SW_SHOWNORMAL;
        const LaunchResult result = ShellLaunch(req);
        if (result.outcome == LaunchOutcome::Succeeded)
            return;
        Log(L"settings: could not launch %s (outcome=%d, err=%lu)", exe.c_str(), int(result.outcome), result.error);
        return;
    }
    Log(L"settings: Atrium.Settings.exe not found next to %s", dir.c_str());
    if (showErrorUi) {
        MessageBoxW(nullptr, Tr(L"Atrium.Settings.exe was not found. Make sure the Settings folder in the installation directory is complete."), L"Atrium",
                    MB_ICONWARNING);
    }
}

} // namespace

std::wstring ExeDir() { return ParentDirectoryPath(ModulePath()); }

// page: the settings app opens on it ("widgets"); an open window just comes to the front.
void OpenSettings(const wchar_t* page) { OpenSettingsImpl(page, true); }

void OpenSettingsQuiet(const wchar_t* page) { OpenSettingsImpl(page, false); }

std::thread StartLogonUpdate(const Settings& settings)
{
    if (!ShouldSyncStartupOnLaunch(IsDevelopmentBuild(), IsRegisteredApplication(ExeDir()), settings.startOnLogin,
                                   ParseStartupMode(settings.startupMode) == StartupMode::Run && StartupTurnedOff()))
        return {};
    return std::thread([mode = settings.startupMode] {
        if (!UpdateLogonTask(true, mode))
            Log(L"startup: could not update the Windows logon entry");
    });
}

// Runs only inside the runas helper child: write the modern Windows 11 Energy
// Saver state (1 = on, 2 = off). This is the value the shell's own quick-setting
// tile toggles; writing it under elevation is what actually switches the mode.
bool ApplyElevatedEnergySaver(bool on)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Power", 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return false;
    const DWORD state = on ? 1u : 2u;
    const LSTATUS rc = RegSetValueExW(key, L"EnergySaverState", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&state), sizeof(state));
    RegCloseKey(key);
    if (rc == ERROR_SUCCESS)
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Power"), SMTO_ABORTIFHUNG, 2000, nullptr);
    return rc == ERROR_SUCCESS;
}

std::optional<int> HandleLaunchCommand(const CoreLaunchOptions& launch, HINSTANCE instance)
{
    if (launch.applyEnergySaver.has_value())
        return ApplyElevatedEnergySaver(*launch.applyEnergySaver) ? 0 : 1;
    if (launch.uninstall) {
        if (MessageBoxW(nullptr, Tr(L"Uninstall Atrium? Your personal settings and desktop widget layout will be kept."), L"Atrium",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND) != IDYES)
            return 0;
        wchar_t system[MAX_PATH]{};
        GetSystemDirectoryW(system, MAX_PATH);
        const std::wstring powershell = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
        const std::wstring arguments = L"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + ExeDir() + L"\\Uninstall.ps1\" -Confirmed";
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", powershell.c_str(), arguments.c_str(), nullptr, SW_HIDE)) > 32 ? 0 : 1;
    }
    if (launch.desktopAgent)
        return launch.desktopAgentCorePid ?
                   RunDesktopAgent(launch.desktopAgentCorePid, launch.desktopAgentGeneration, instance ? instance : GetModuleHandleW(nullptr)) :
                   1;
    if (launch.guard)
        return launch.guardPid ? RunGuard(launch.guardPid, kHostClass, launch.guardGeneration) : 1;
    if (!launch.exitRequested)
        return std::nullopt;
    const std::wstring selfExe = ModulePath();
    HWND other = FindWindowForExecutable(kHostClass, selfExe);
    if (!other)
        return 0;
    return QuitOtherInstance(other, 10000, selfExe) ? 0 : 1;
}

bool ReplaceOtherInstanceIfConfirmed(HWND other, bool same, const std::wstring& selfExe)
{
    if (!same && other &&
        MessageBoxW(nullptr, Tr(L"Atrium is running from another location. Quit it and use the version in this folder?"), L"Atrium",
                    MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) != IDYES) {
        return false;
    }
    if (same || !other)
        return QuitOtherInstance(other, 15000, selfExe);
    const AtriumWindowInfo otherInfo = VerifiedAtriumWindowInfo(other);
    if (!otherInfo.imagePath.empty())
        return QuitOtherInstance(other, 15000, otherInfo.imagePath);
    Log(L"core: refusing to replace other instance because its executable path could not be verified");
    return false;
}

HANDLE AcquireInstanceMutex(int& exitCode, bool replace)
{
    KernelObjectSecurity security = KernelObjectSecurity::CreateSameUserMutex();
    if (!security.Valid()) {
        Log(L"core: could not build security descriptor for instance mutex (%lu)", GetLastError());
        exitCode = 1;
        return nullptr;
    }
    HANDLE mutex = CreateMutexExW(security.Get(), kInstanceMutex, CREATE_MUTEX_INITIAL_OWNER, MUTEX_ALL_ACCESS);
    const DWORD err = GetLastError();
    if (!mutex && err != ERROR_ACCESS_DENIED) {
        exitCode = 1;
        return nullptr;
    }
    if (mutex && err != ERROR_ALREADY_EXISTS) {
        if (!AdvanceGenerationOrRelease(mutex, exitCode, L"initial"))
            return nullptr;
        return mutex;
    }
    const std::wstring selfExe = ModulePath();
    HWND other = FindWindowW(kHostClass, nullptr);
    const bool same = other && SameExecutableWindow(other, selfExe);
    if ((same || !other) && !replace) {
        SignalOtherOpenSettings(other);
        if (mutex)
            CloseHandle(mutex);
        exitCode = 0;
        return nullptr;
    }
    const bool replaced = (other || replace || err == ERROR_ACCESS_DENIED) && ReplaceOtherInstanceIfConfirmed(other, same, selfExe);
    if (!replaced && replace && mutex && err == ERROR_ALREADY_EXISTS) {
        const DWORD wait = WaitForSingleObject(mutex, 15000);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
            WaitForGuard();
            if (!AdvanceGenerationOrRelease(mutex, exitCode, L"exiting takeover"))
                return nullptr;
            Log(L"core: took over from an exiting instance");
            return mutex;
        }
    }
    if (mutex)
        CloseHandle(mutex);
    if (!replaced) {
        exitCode = 0;
        return nullptr;
    }
    mutex = CreateMutexExW(security.Get(), kInstanceMutex, CREATE_MUTEX_INITIAL_OWNER, MUTEX_ALL_ACCESS);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex)
            CloseHandle(mutex);
        exitCode = 0;
        return nullptr;
    }
    if (!AdvanceGenerationOrRelease(mutex, exitCode, L"replacement takeover"))
        return nullptr;
    Log(L"core: took over from %s", same ? L"an existing instance" : L"the copy at another location");
    return mutex;
}

} // namespace atrium
