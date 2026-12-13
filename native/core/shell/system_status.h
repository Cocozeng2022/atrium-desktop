// Battery, volume and network state for the bar's status icon, the control
// centre and the start menu, through public APIs only (GetSystemPowerStatus,
// Core Audio, Network List Manager, WLAN), and the power actions.
#pragma once

#include "notice.h"
#include "status.h"

#include <windows.h>
#include <endpointvolume.h>

#include <winrt/base.h>

#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace atrium {

struct WifiState;

struct LinkRouteInfo {
    uint64_t luid = 0;
    NetworkLink::Kind kind = NetworkLink::Kind::Ethernet;
    bool internet = false;
    uint64_t routeMetric = ~uint64_t{0}; // ~0: no default route
};

int PickPrimaryLink(const std::vector<LinkRouteInfo>& candidates);
void DeriveNetworkStatus(SystemStatus& status, bool globalOnline, bool globalConnected, const std::wstring& globalNetwork, const WifiState& fallbackWifi);

SystemStatus QuerySystemStatus();
// One background reader shared by the bar and its panels. A refresh never
// waits on Core Audio, Network List Manager or WLAN on the UI thread.
class SystemStatusReader {
public:
    SystemStatusReader(HWND notify, UINT readyMessage, UINT volumeMessage);
    ~SystemStatusReader();
    SystemStatusReader(const SystemStatusReader&) = delete;
    SystemStatusReader& operator=(const SystemStatusReader&) = delete;
    void Refresh();

private:
    void Run();
    void WatchVolume();
    void UnwatchVolume();
    HWND notify_;
    UINT readyMessage_, volumeMessage_;
    HANDLE quit_, wake_;
    winrt::com_ptr<IAudioEndpointVolume> watched_;
    winrt::com_ptr<IAudioEndpointVolumeCallback> callback_;
    std::wstring watchedEndpointId_;
    std::thread thread_;
};
// Changes the default playback volume by `delta` percent points; returns the new level.
int AdjustVolume(int delta);
void SetVolume(int percent); // 0..100; unmutes above 0
bool ToggleMute();

enum class PowerAction { Sleep, Hibernate, Restart, Shutdown };

// Ask Windows to prepare a locked session when policy allows it (#433, #450).
constexpr UINT kRestartFlags = EWX_REBOOT | EWX_ARSO;
constexpr UINT kShutdownFlags = EWX_POWEROFF | EWX_ARSO;
enum class HibernateCapability { Direct, NeedsEnable, Unsupported, QueryFailed };
enum class PowerActionStatus { Ok, Cancelled, ElevationFailed, EnableFailed, HibernateFailed, Unsupported, QueryFailed };

struct HibernateMenuOption {
    bool visible = false;
    bool needsEnable = false;
    std::wstring label;
};

HibernateCapability ClassifyHibernateCapability(bool queryOk, const SYSTEM_POWER_CAPABILITIES& caps);
HibernateCapability QueryHibernateCapability(DWORD* error = nullptr);
HibernateMenuOption DescribeHibernateMenu(HibernateCapability capability);
std::optional<Notice> BuildPowerActionNotice(PowerAction action, PowerActionStatus status);
bool CanHibernate();
PowerActionStatus ExecuteHibernateAction(DWORD* error = nullptr);
bool RunPowerAction(PowerAction action, HWND notifyHost = nullptr, UINT noticeMsg = 0);

} // namespace atrium
