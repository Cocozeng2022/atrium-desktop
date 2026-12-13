#include "shell/monitor_brightness.h"

#include "localization.h"
#include "log.h"

#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <oleauto.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <mutex>
#include <utility>

namespace atrium {

namespace {

constexpr BYTE kVcpLuminance = 0x10;
constexpr int kDdcAttempts = 2;
constexpr DWORD kDdcRetryDelayMs = 30;
constexpr DWORD kDdcMinWriteGapMs = 60;

std::mutex g_brightnessCacheMutex;
DisplayBrightnessCache g_brightnessCache;
std::mutex g_ddcWriteMutex;
ULONGLONG g_lastDdcWriteMs = 0;

bool EqualOrdinalIgnoreCase(std::wstring_view a, std::wstring_view b)
{
    return a.size() == b.size() && CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
}

std::wstring TrimWide(std::wstring_view s)
{
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start]))
        ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1]))
        --end;
    return std::wstring(s.substr(start, end - start));
}

bool ContainsAsciiIgnoreCase(std::wstring_view haystack, std::wstring_view needle)
{
    if (needle.empty() || needle.size() > haystack.size())
        return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i)
        if (CompareStringOrdinal(haystack.data() + i, int(needle.size()), needle.data(), int(needle.size()), TRUE) == CSTR_EQUAL)
            return true;
    return false;
}

// Extracts the PNP device prefix ("DISPLAY\\<MODEL>\\<INST>") from either a WMI InstanceName
// ("DISPLAY\\LEN40A9\\4&1234&0&UID123_0") or a CCD device path ("\\\\?\\DISPLAY#LEN40A9#4&1234&0&UID123#{guid}").
std::wstring ExtractDisplayInstanceCore(std::wstring_view value)
{
    if (value.starts_with(L"\\\\?\\"))
        value.remove_prefix(4);
    std::wstring norm;
    norm.reserve(value.size());
    for (wchar_t ch : value)
        norm.push_back(ch == L'#' ? L'\\' : wchar_t(std::towupper(ch)));
    if (norm.starts_with(L"DISPLAY\\"))
        norm.erase(0, 8);
    // Strip trailing "{guid}" or "_0" instance suffix.
    const size_t guidPos = norm.find(L"\\{");
    if (guidPos != std::wstring::npos)
        norm.resize(guidPos);
    const size_t underPos = norm.rfind(L'_');
    const size_t slashPos = norm.rfind(L'\\');
    if (underPos != std::wstring::npos && (slashPos == std::wstring::npos || underPos > slashPos))
        norm.resize(underPos);
    return norm;
}

bool IsInternalVideoOutput(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech)
{
    return tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL || tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS ||
           tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED || tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
}

struct CcdTarget {
    std::wstring deviceName;   // \\.\DISPLAY1
    std::wstring friendlyName; // EDID monitor name (empty if unknown)
    std::wstring devicePath;   // \\?\DISPLAY#...
    bool internal = false;
    bool coveredByWmi = false;
};

std::vector<CcdTarget> CollectCcdTargets()
{
    std::vector<CcdTarget> out;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    LONG err = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 pathCount = 0, modeCount = 0;
        err = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
        if (err != ERROR_SUCCESS || pathCount == 0)
            return out;
        paths.resize(pathCount);
        modes.resize(modeCount);
        err = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
        if (err == ERROR_SUCCESS) {
            paths.resize(pathCount);
            break;
        }
        if (err != ERROR_INSUFFICIENT_BUFFER)
            return out;
    }
    if (err != ERROR_SUCCESS)
        return out;

    for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
        src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        src.header.size = sizeof(src);
        src.header.adapterId = path.sourceInfo.adapterId;
        src.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS || !src.viewGdiDeviceName[0])
            continue;

        DISPLAYCONFIG_TARGET_DEVICE_NAME dst{};
        dst.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        dst.header.size = sizeof(dst);
        dst.header.adapterId = path.targetInfo.adapterId;
        dst.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&dst.header) != ERROR_SUCCESS)
            continue;

        CcdTarget target;
        target.deviceName = src.viewGdiDeviceName;
        target.friendlyName = TrimWide(dst.monitorFriendlyDeviceName);
        target.devicePath = dst.monitorDevicePath;
        target.internal = IsInternalVideoOutput(dst.outputTechnology);
        out.push_back(std::move(target));
    }
    return out;
}

winrt::com_ptr<IWbemServices> ConnectWmi()
{
    winrt::com_ptr<IWbemLocator> locator;
    winrt::com_ptr<IWbemServices> services;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(locator.put()))))
        return nullptr;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    const HRESULT hr = locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, services.put());
    SysFreeString(ns);
    if (FAILED(hr) || !services)
        return nullptr;
    CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return services;
}

CcdTarget* MatchWmiTarget(const std::wstring& instanceId, std::vector<CcdTarget>& ccdTargets)
{
    for (CcdTarget& t : ccdTargets)
        if (WmiInstanceMatchesDevicePath(instanceId, t.devicePath))
            return &t;
    CcdTarget* soleInternal = nullptr;
    for (CcdTarget& t : ccdTargets) {
        if (!t.internal)
            continue;
        if (soleInternal)
            return nullptr;
        soleInternal = &t;
    }
    return soleInternal;
}

bool ReadWmiBrightnessEntry(IWbemClassObject* obj, std::vector<CcdTarget>& ccdTargets, DisplayBrightness& out)
{
    VARIANT instVar, brightVar;
    VariantInit(&instVar);
    VariantInit(&brightVar);
    const bool hasInst = SUCCEEDED(obj->Get(L"InstanceName", 0, &instVar, nullptr, nullptr)) && instVar.vt == VT_BSTR && instVar.bstrVal;
    const bool hasBright = SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &brightVar, nullptr, nullptr)) && (brightVar.vt == VT_UI1 || brightVar.vt == VT_I4);
    if (hasInst && hasBright) {
        out.id = instVar.bstrVal;
        out.internal = true;
        out.transport = BrightnessTransport::Wmi;
        out.brightness = std::clamp(brightVar.vt == VT_UI1 ? int(brightVar.bVal) : int(brightVar.lVal), 0, 100);
        if (CcdTarget* matched = MatchWmiTarget(out.id, ccdTargets)) {
            matched->coveredByWmi = true;
            out.deviceName = matched->deviceName;
            if (!IsGenericMonitorName(matched->friendlyName))
                out.name = matched->friendlyName;
        }
        if (out.name.empty())
            out.name = Tr(L"Built-in display");
    }
    VariantClear(&instVar);
    VariantClear(&brightVar);
    return hasInst && hasBright;
}

std::vector<DisplayBrightness> QueryWmiDisplays(std::vector<CcdTarget>& ccdTargets)
{
    std::vector<DisplayBrightness> out;
    winrt::com_ptr<IWbemServices> wmi = ConnectWmi();
    if (!wmi)
        return out;

    winrt::com_ptr<IEnumWbemClassObject> enumerator;
    BSTR lang = SysAllocString(L"WQL"), query = SysAllocString(L"SELECT InstanceName, CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    const HRESULT hr = wmi->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, enumerator.put());
    SysFreeString(lang);
    SysFreeString(query);
    if (FAILED(hr) || !enumerator)
        return out;

    for (;;) {
        winrt::com_ptr<IWbemClassObject> obj;
        ULONG count = 0;
        if (FAILED(enumerator->Next(2000, 1, obj.put(), &count)) || count == 0 || !obj)
            break;
        DisplayBrightness item;
        if (ReadWmiBrightnessEntry(obj.get(), ccdTargets, item))
            out.push_back(std::move(item));
    }
    return out;
}

class PhysicalMonitorsGuard {
public:
    PhysicalMonitorsGuard() = default;
    ~PhysicalMonitorsGuard() { Reset(); }
    PhysicalMonitorsGuard(const PhysicalMonitorsGuard&) = delete;
    PhysicalMonitorsGuard& operator=(const PhysicalMonitorsGuard&) = delete;

    bool Acquire(HMONITOR monitor)
    {
        Reset();
        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || count == 0)
            return false;
        items_.resize(count);
        if (!GetPhysicalMonitorsFromHMONITOR(monitor, count, items_.data())) {
            items_.clear();
            return false;
        }
        return true;
    }

    void Reset()
    {
        if (!items_.empty()) {
            DestroyPhysicalMonitors(DWORD(items_.size()), items_.data());
            items_.clear();
        }
    }

    const std::vector<PHYSICAL_MONITOR>& Items() const { return items_; }

private:
    std::vector<PHYSICAL_MONITOR> items_;
};

struct MonitorEnumEntry {
    HMONITOR monitor = nullptr;
    MONITORINFOEXW info{};
};

std::vector<MonitorEnumEntry> EnumerateActiveMonitors()
{
    std::vector<MonitorEnumEntry> list;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(monitor, &mi)) {
                auto& out = *reinterpret_cast<std::vector<MonitorEnumEntry>*>(data);
                out.push_back({monitor, mi});
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&list));
    return list;
}

void PauseDdcMs(DWORD delayMs)
{
    if (delayMs == 0)
        return;
    if (HANDLE timer = CreateWaitableTimerW(nullptr, TRUE, nullptr)) {
        LARGE_INTEGER due;
        due.QuadPart = -LONGLONG(delayMs) * 10000LL;
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, delayMs + 50);
        CloseHandle(timer);
    }
}

void ThrottleDdcWrite()
{
    std::lock_guard lock(g_ddcWriteMutex);
    const ULONGLONG now = GetTickCount64();
    if (g_lastDdcWriteMs != 0 && now >= g_lastDdcWriteMs && now - g_lastDdcWriteMs < kDdcMinWriteGapMs)
        PauseDdcMs(DWORD(kDdcMinWriteGapMs - (now - g_lastDdcWriteMs)));
    g_lastDdcWriteMs = GetTickCount64();
}

bool ReadDdcBrightness(HANDLE phys, int& outPercent, uint32_t& outMin, uint32_t& outMax, bool& outLowLevel)
{
    // Respect explicit monitor capability reports so external displays without DDC/CI
    // brightness support stay marked non-adjustable (#451).
    DWORD caps = 0, colorTemps = 0;
    const bool hasCaps = GetMonitorCapabilities(phys, &caps, &colorTemps) != FALSE;
    if (hasCaps && (caps & MC_CAPS_BRIGHTNESS) == 0)
        return false;

    for (int attempt = 0; attempt < kDdcAttempts; ++attempt) {
        if (attempt > 0)
            PauseDdcMs(kDdcRetryDelayMs);
        DWORD minB = 0, curB = 0, maxB = 0;
        if (GetMonitorBrightness(phys, &minB, &curB, &maxB) && IsReasonableDdcRange(curB, minB, maxB)) {
            const int pct = NormalizeBrightness(curB, minB, maxB);
            if (pct >= 0) {
                outPercent = pct;
                outMin = minB;
                outMax = maxB;
                outLowLevel = false;
                return true;
            }
        }
    }
    for (int attempt = 0; attempt < kDdcAttempts; ++attempt) {
        if (attempt > 0)
            PauseDdcMs(kDdcRetryDelayMs);
        MC_VCP_CODE_TYPE vcpType = MC_SET_PARAMETER;
        DWORD cur = 0, maxVal = 0;
        if (GetVCPFeatureAndVCPFeatureReply(phys, kVcpLuminance, &vcpType, &cur, &maxVal) && vcpType == MC_SET_PARAMETER &&
            IsReasonableDdcRange(cur, 0, maxVal)) {
            const int pct = NormalizeBrightness(cur, 0, maxVal);
            if (pct >= 0) {
                outPercent = pct;
                outMin = 0;
                outMax = maxVal;
                outLowLevel = true;
                return true;
            }
        }
    }
    return false;
}

bool WriteDdcBrightness(HANDLE phys, int percent, uint32_t rawMin, uint32_t rawMax, bool lowLevel)
{
    const uint32_t target = DenormalizeBrightness(percent, rawMin, rawMax);
    ThrottleDdcWrite();
    for (int attempt = 0; attempt < kDdcAttempts; ++attempt) {
        if (attempt > 0)
            PauseDdcMs(kDdcRetryDelayMs);
        const BOOL ok = lowLevel ? SetVCPFeature(phys, kVcpLuminance, target) : SetMonitorBrightness(phys, target);
        if (ok)
            return true;
    }
    return (lowLevel ? SetMonitorBrightness(phys, target) : SetVCPFeature(phys, kVcpLuminance, target)) != FALSE;
}

std::wstring ResolveDisplayFriendlyName(const CcdTarget* target, const wchar_t* rawPhysDesc, int& displayNum)
{
    if (target && !IsGenericMonitorName(target->friendlyName))
        return target->friendlyName;
    std::wstring physDesc = TrimWide(rawPhysDesc);
    if (!IsGenericMonitorName(physDesc))
        return physDesc;
    return TrFormat(L"Display %d", displayNum);
}

void CollectDdcForMonitor(const MonitorEnumEntry& m, const std::vector<CcdTarget>& ccdTargets, std::vector<DisplayBrightness>& out, int& displayNum)
{
    std::vector<const CcdTarget*> devTargets;
    bool hasUncoveredTarget = false;
    for (const CcdTarget& t : ccdTargets) {
        if (EqualOrdinalIgnoreCase(t.deviceName, m.info.szDevice)) {
            devTargets.push_back(&t);
            hasUncoveredTarget = hasUncoveredTarget || !t.coveredByWmi;
        }
    }
    if (!devTargets.empty() && !hasUncoveredTarget)
        return;

    PhysicalMonitorsGuard guard;
    if (!guard.Acquire(m.monitor)) {
        // No physical monitor to ask (a virtual or remote display): listed, but nothing to set.
        const CcdTarget* target = devTargets.empty() ? nullptr : devTargets[0];
        if (target && target->internal)
            return; // a built-in screen is WMI's to set
        ++displayNum;
        DisplayBrightness item;
        item.deviceName = m.info.szDevice;
        item.primary = (m.info.dwFlags & MONITORINFOF_PRIMARY) != 0;
        item.internal = target && target->internal;
        item.id = (target && !target->devicePath.empty() ? target->devicePath : std::wstring(L"ddc|") + m.info.szDevice) + L"#0";
        item.name = ResolveDisplayFriendlyName(target, L"", displayNum);
        out.push_back(std::move(item));
        return;
    }
    const auto& physList = guard.Items();
    for (DWORD i = 0; i < DWORD(physList.size()); ++i) {
        const CcdTarget* target = i < devTargets.size() ? devTargets[i] : (devTargets.size() == 1 ? devTargets[0] : nullptr);
        if (target && target->coveredByWmi)
            continue;
        // A monitor without DDC/CI (or with it off in its own menu) stays on the list at -1: shown, not adjustable.
        int pct = -1;
        uint32_t rawMin = 0, rawMax = 100;
        bool lowLevel = false;
        if (!ReadDdcBrightness(physList[i].hPhysicalMonitor, pct, rawMin, rawMax, lowLevel) && target && target->internal)
            continue; // a built-in screen is WMI's to set

        ++displayNum;
        DisplayBrightness item;
        item.deviceName = m.info.szDevice;
        item.primary = (m.info.dwFlags & MONITORINFOF_PRIMARY) != 0;
        item.internal = target && target->internal;
        item.transport = BrightnessTransport::DdcCi;
        item.brightness = pct;
        item.rawMin = rawMin;
        item.rawMax = rawMax;
        item.physicalIndex = i;
        item.ddcLowLevel = lowLevel;
        item.id = (target && !target->devicePath.empty() ? target->devicePath : std::wstring(L"ddc|") + m.info.szDevice) + L"#" + std::to_wstring(i);
        item.name = ResolveDisplayFriendlyName(target, physList[i].szPhysicalMonitorDescription, displayNum);
        out.push_back(std::move(item));
    }
}

bool WriteWmiBrightness(const std::wstring& instanceId, int percent)
{
    winrt::com_ptr<IWbemServices> wmi = ConnectWmi();
    if (!wmi)
        return false;

    winrt::com_ptr<IEnumWbemClassObject> enumerator;
    BSTR lang = SysAllocString(L"WQL"), query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
    const HRESULT hr = wmi->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, enumerator.put());
    SysFreeString(lang);
    SysFreeString(query);
    if (FAILED(hr) || !enumerator)
        return false;

    winrt::com_ptr<IWbemClassObject> firstInst, matchedInst;
    int activeCount = 0;
    for (;;) {
        winrt::com_ptr<IWbemClassObject> inst;
        ULONG n = 0;
        if (FAILED(enumerator->Next(2000, 1, inst.put(), &n)) || n == 0 || !inst)
            break;
        ++activeCount;
        if (!firstInst)
            firstInst = inst;
        VARIANT iv;
        VariantInit(&iv);
        if (!instanceId.empty() && SUCCEEDED(inst->Get(L"InstanceName", 0, &iv, nullptr, nullptr)) && iv.vt == VT_BSTR && iv.bstrVal &&
            EqualOrdinalIgnoreCase(iv.bstrVal, instanceId)) {
            matchedInst = inst;
            VariantClear(&iv);
            break;
        }
        VariantClear(&iv);
    }
    winrt::com_ptr<IWbemClassObject> target = matchedInst ? matchedInst : (activeCount == 1 ? firstInst : nullptr);
    if (!target)
        return false;

    VARIANT path;
    VariantInit(&path);
    winrt::com_ptr<IWbemClassObject> cls, inDef, in;
    BSTR clsName = SysAllocString(L"WmiMonitorBrightnessMethods"), method = SysAllocString(L"WmiSetBrightness");
    bool ok = false;
    if (SUCCEEDED(target->Get(L"__PATH", 0, &path, nullptr, nullptr)) && path.vt == VT_BSTR &&
        SUCCEEDED(wmi->GetObject(clsName, 0, nullptr, cls.put(), nullptr)) && SUCCEEDED(cls->GetMethod(method, 0, inDef.put(), nullptr)) && inDef &&
        SUCCEEDED(inDef->SpawnInstance(0, in.put()))) {
        VARIANT t, b;
        t.vt = VT_I4;
        t.lVal = 0;
        b.vt = VT_UI1;
        b.bVal = BYTE(std::clamp(percent, 0, 100));
        in->Put(L"Timeout", 0, &t, 0);
        in->Put(L"Brightness", 0, &b, 0);
        ok = SUCCEEDED(wmi->ExecMethod(path.bstrVal, method, 0, nullptr, in.get(), nullptr, nullptr));
    }
    VariantClear(&path);
    SysFreeString(clsName);
    SysFreeString(method);
    return ok;
}

} // namespace

bool IsReasonableDdcRange(uint32_t current, uint32_t minVal, uint32_t maxVal)
{
    return maxVal > minVal && (maxVal - minVal) <= 1000 && current >= minVal && current <= maxVal;
}

int NormalizeBrightness(uint32_t current, uint32_t minVal, uint32_t maxVal)
{
    if (maxVal <= minVal)
        return -1;
    const uint32_t clamped = std::clamp(current, minVal, maxVal);
    const double ratio = double(clamped - minVal) / double(maxVal - minVal);
    return std::clamp(int(std::lround(ratio * 100.0)), 0, 100);
}

uint32_t DenormalizeBrightness(int percent, uint32_t minVal, uint32_t maxVal)
{
    if (maxVal <= minVal)
        return minVal;
    const double p = double(std::clamp(percent, 0, 100)) / 100.0;
    const uint32_t raw = minVal + uint32_t(std::lround(p * double(maxVal - minVal)));
    return std::clamp(raw, minVal, maxVal);
}

bool WmiInstanceMatchesDevicePath(std::wstring_view wmiInstance, std::wstring_view devicePath)
{
    const std::wstring wmiCore = ExtractDisplayInstanceCore(wmiInstance);
    const std::wstring pathCore = ExtractDisplayInstanceCore(devicePath);
    return !wmiCore.empty() && !pathCore.empty() && wmiCore == pathCore;
}

bool IsGenericMonitorName(std::wstring_view name)
{
    const std::wstring trimmed = TrimWide(name);
    if (trimmed.empty())
        return true;
    return ContainsAsciiIgnoreCase(trimmed, L"Generic PnP Monitor") || ContainsAsciiIgnoreCase(trimmed, L"Generic Non-PnP Monitor") ||
           ContainsAsciiIgnoreCase(trimmed, L"Integrated Monitor");
}

int AggregateBrightness(const std::vector<DisplayBrightness>& displays)
{
    for (const DisplayBrightness& d : displays)
        if (d.primary && d.brightness >= 0)
            return d.brightness;
    for (const DisplayBrightness& d : displays)
        if (d.brightness >= 0)
            return d.brightness;
    return -1;
}

bool DisplayBrightnessCache::HasFreshTargets(uint64_t nowMs, uint64_t ttlMs) const
{
    return valid && nowMs >= populatedAtMs && (nowMs - populatedAtMs) < ttlMs;
}

void DisplayBrightnessCache::Store(std::vector<DisplayBrightness> next, uint64_t nowMs, uint64_t expectedGeneration)
{
    if (expectedGeneration != generation)
        return;
    targets = std::move(next);
    populatedAtMs = nowMs;
    valid = true;
}

void DisplayBrightnessCache::UpdateBrightness(int percent)
{
    if (!valid)
        return;
    const int clamped = std::clamp(percent, 0, 100);
    for (DisplayBrightness& d : targets) {
        if (d.brightness >= 0)
            d.brightness = clamped;
    }
}

void DisplayBrightnessCache::Invalidate()
{
    targets.clear();
    populatedAtMs = 0;
    valid = false;
    ++generation;
}

std::vector<DisplayBrightness> QueryDisplayBrightnesses()
{
    uint64_t startGen = 0;
    {
        std::lock_guard lock(g_brightnessCacheMutex);
        startGen = g_brightnessCache.generation;
    }

    std::vector<CcdTarget> ccdTargets = CollectCcdTargets();
    std::vector<DisplayBrightness> out = QueryWmiDisplays(ccdTargets);
    const std::vector<MonitorEnumEntry> monitors = EnumerateActiveMonitors();

    for (DisplayBrightness& wmiItem : out) {
        if (wmiItem.deviceName.empty())
            continue;
        for (const MonitorEnumEntry& m : monitors) {
            if (EqualOrdinalIgnoreCase(wmiItem.deviceName, m.info.szDevice)) {
                wmiItem.primary = (m.info.dwFlags & MONITORINFOF_PRIMARY) != 0;
                break;
            }
        }
    }

    int displayNum = 0;
    for (const MonitorEnumEntry& m : monitors)
        CollectDdcForMonitor(m, ccdTargets, out, displayNum);

    std::ranges::stable_sort(out, [](const DisplayBrightness& a, const DisplayBrightness& b) {
        if (a.primary != b.primary)
            return a.primary > b.primary;
        if (a.internal != b.internal)
            return a.internal > b.internal;
        if (a.deviceName != b.deviceName)
            return a.deviceName < b.deviceName;
        return a.physicalIndex < b.physicalIndex;
    });
    NumberSameNames(out);

    {
        std::lock_guard lock(g_brightnessCacheMutex);
        g_brightnessCache.Store(out, GetTickCount64(), startGen);
    }
    return out;
}

std::vector<DisplayBrightness> QueryCachedDisplayBrightnesses(bool forceRefresh)
{
    if (!forceRefresh) {
        std::lock_guard lock(g_brightnessCacheMutex);
        if (g_brightnessCache.HasFreshTargets(GetTickCount64()))
            return g_brightnessCache.targets;
    }
    return QueryDisplayBrightnesses();
}

void InvalidateDisplayBrightnessCache()
{
    std::lock_guard lock(g_brightnessCacheMutex);
    g_brightnessCache.Invalidate();
}

void UpdateCachedDisplayBrightness(int percent)
{
    std::lock_guard lock(g_brightnessCacheMutex);
    g_brightnessCache.UpdateBrightness(percent);
}

bool SetDisplayBrightness(const DisplayBrightness& display, int percent)
{
    const int clamped = std::clamp(percent, 0, 100);
    if (display.brightness < 0 && display.transport == BrightnessTransport::DdcCi)
        return false; // not adjustable (DisplayBrightness::brightness)
    if (display.transport == BrightnessTransport::Wmi)
        return WriteWmiBrightness(display.id, clamped);

    for (const MonitorEnumEntry& m : EnumerateActiveMonitors()) {
        if (!EqualOrdinalIgnoreCase(m.info.szDevice, display.deviceName))
            continue;
        PhysicalMonitorsGuard guard;
        if (!guard.Acquire(m.monitor))
            return false;
        const auto& items = guard.Items();
        if (display.physicalIndex >= items.size())
            return false;
        return WriteDdcBrightness(items[display.physicalIndex].hPhysicalMonitor, clamped, display.rawMin, display.rawMax, display.ddcLowLevel);
    }
    return false;
}

bool SetAllDisplaysBrightness(const std::vector<DisplayBrightness>& displays, int percent)
{
    bool any = false;
    for (const DisplayBrightness& d : displays)
        if (d.brightness >= 0)
            any = SetDisplayBrightness(d, percent) || any;
    return any;
}

void NumberSameNames(std::vector<DisplayBrightness>& displays)
{
    for (size_t i = 0; i < displays.size(); ++i) {
        const std::wstring name = displays[i].name;
        int count = 0;
        for (const DisplayBrightness& d : displays)
            count += d.name == name ? 1 : 0;
        if (count < 2)
            continue;
        int n = 0;
        for (DisplayBrightness& d : displays)
            if (d.name == name)
                d.name += L" " + std::to_wstring(++n);
    }
}

} // namespace atrium
