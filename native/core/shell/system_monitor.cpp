#include "shell/system_monitor.h"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace atrium {

namespace {

uint64_t FileTimeU64(FILETIME f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

// Each "\GPU Engine(*)\Utilization Percentage" instance looks like:
// "pid_1234_luid_0x00000000_0x00012345_phys_0_eng_0_engtype_3D".
// Task Manager sums across PIDs per (adapter LUID, engine type) and reports the busiest engine.
std::wstring EngineBucketKey(std::wstring_view instance)
{
    const size_t luidPos = instance.find(L"luid_");
    const size_t engPos = instance.find(L"engtype_");
    if (luidPos == std::wstring_view::npos || engPos == std::wstring_view::npos)
        return {};
    const size_t physPos = instance.find(L"_phys_", luidPos);
    const std::wstring_view luid = physPos != std::wstring_view::npos ? instance.substr(luidPos, physPos - luidPos) : instance.substr(luidPos);
    const std::wstring_view eng = instance.substr(engPos);
    std::wstring key;
    key.reserve(luid.size() + 1 + eng.size());
    key.append(luid);
    key.push_back(L'|');
    key.append(eng);
    return key;
}

} // namespace

struct SystemMonitor::Impl {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER gpuCounter = nullptr;
    std::vector<BYTE> buffer;
    bool gpuReady = false;
    bool gpuCollected = false;

    void OpenGpu()
    {
        if (query)
            return;
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
            query = nullptr;
            return;
        }
        if (PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &gpuCounter) != ERROR_SUCCESS) {
            CloseGpu();
            return;
        }
        gpuReady = true;
        gpuCollected = PdhCollectQueryData(query) == ERROR_SUCCESS;
    }

    void CloseGpu()
    {
        if (query) {
            PdhCloseQuery(query);
            query = nullptr;
            gpuCounter = nullptr;
        }
        gpuReady = false;
        gpuCollected = false;
    }

    int SampleGpu()
    {
        if (!gpuReady)
            return -1;
        if (PdhCollectQueryData(query) != ERROR_SUCCESS) {
            CloseGpu();
            return -1;
        }
        if (!gpuCollected) {
            gpuCollected = true;
            return 0;
        }
        DWORD bytes = 0, count = 0;
        PDH_STATUS st = PdhGetFormattedCounterArrayW(gpuCounter, PDH_FMT_DOUBLE, &bytes, &count, nullptr);
        if (st == static_cast<PDH_STATUS>(PDH_MORE_DATA) && bytes > 0) {
            if (buffer.size() < bytes)
                buffer.resize(bytes);
            st = PdhGetFormattedCounterArrayW(gpuCounter, PDH_FMT_DOUBLE, &bytes, &count, reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data()));
        }
        if (st != ERROR_SUCCESS || count == 0)
            return -1;
        const auto* items = reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        std::unordered_map<std::wstring, double> buckets;
        buckets.reserve(16);
        bool anyEngine = false;
        for (DWORD i = 0; i < count; ++i) {
            if (!items[i].szName)
                continue;
            const std::wstring key = EngineBucketKey(items[i].szName);
            if (key.empty())
                continue;
            anyEngine = true;
            if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                buckets[key] += std::max(0.0, items[i].FmtValue.doubleValue);
        }
        if (!anyEngine)
            return -1;
        double peak = 0.0;
        for (const auto& [_, util] : buckets)
            peak = std::max(peak, util);
        return std::clamp(int(std::lround(peak)), 0, 100);
    }

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    ~Impl() { CloseGpu(); }
};

SystemMonitor::SystemMonitor() : impl_(std::make_unique<Impl>()) {}

SystemMonitor::~SystemMonitor() = default;

void SystemMonitor::Prime()
{
    FILETIME idle{}, kernel{}, user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        cpuIdle_ = FileTimeU64(idle);
        cpuTotal_ = FileTimeU64(kernel) + FileTimeU64(user);
    }
    if (impl_)
        impl_->OpenGpu();
}

SystemUsage SystemMonitor::Sample()
{
    SystemUsage out;
    FILETIME idle{}, kernel{}, user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const uint64_t i = FileTimeU64(idle), total = FileTimeU64(kernel) + FileTimeU64(user);
        if (cpuTotal_ && total > cpuTotal_) {
            const double busy = 1.0 - double(i - cpuIdle_) / double(total - cpuTotal_);
            lastCpu_ = std::clamp(int(std::lround(busy * 100.0)), 0, 100);
        }
        cpuIdle_ = i;
        cpuTotal_ = total;
    }
    out.cpuPercent = lastCpu_;

    if (MEMORYSTATUSEX ms{sizeof(ms)}; GlobalMemoryStatusEx(&ms))
        out.ramPercent = std::clamp(int(ms.dwMemoryLoad), 0, 100);

    if (impl_)
        out.gpuPercent = impl_->SampleGpu();
    return out;
}

} // namespace atrium
