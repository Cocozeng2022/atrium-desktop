// Internal and external display brightness via WMI (laptops) and DDC/CI (external monitors).
// Every Query/Set call blocks on hardware/WMI: call them on a worker thread (MTA), never on the UI thread.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace atrium {

enum class BrightnessTransport { Wmi, DdcCi };

struct DisplayBrightness {
    std::wstring id;         // WMI InstanceName or stable DDC/CI key
    std::wstring name;       // friendly display name
    std::wstring deviceName; // GDI device name (e.g. \\.\DISPLAY1)
    bool primary = false;
    bool internal = false;
    BrightnessTransport transport = BrightnessTransport::DdcCi;
    int brightness = -1; // 0..100, or -1: not adjustable (no DDC/CI, or it is off in the monitor's menu)
    uint32_t rawMin = 0;
    uint32_t rawMax = 100;
    uint32_t physicalIndex = 0;
    bool ddcLowLevel = false;

    bool operator==(const DisplayBrightness&) const = default;
};

// Pure conversion and matching helpers (tested in native/tests/monitor_brightness.cpp).
bool IsReasonableDdcRange(uint32_t current, uint32_t minVal, uint32_t maxVal);
int NormalizeBrightness(uint32_t current, uint32_t minVal, uint32_t maxVal);
uint32_t DenormalizeBrightness(int percent, uint32_t minVal, uint32_t maxVal);
bool WmiInstanceMatchesDevicePath(std::wstring_view wmiInstance, std::wstring_view devicePath);
bool IsGenericMonitorName(std::wstring_view name);
int AggregateBrightness(const std::vector<DisplayBrightness>& displays);
// Displays of one name (two of the same monitor) told apart: "DELL U2720Q 1", "DELL U2720Q 2".
void NumberSameNames(std::vector<DisplayBrightness>& displays);

// Pure target cache state (tested in native/tests/monitor_brightness.cpp).
struct DisplayBrightnessCache {
    static constexpr uint64_t kDefaultTtlMs = 5000;

    std::vector<DisplayBrightness> targets;
    uint64_t populatedAtMs = 0;
    uint64_t generation = 0;
    bool valid = false;

    bool HasFreshTargets(uint64_t nowMs, uint64_t ttlMs = kDefaultTtlMs) const;
    void Store(std::vector<DisplayBrightness> next, uint64_t nowMs, uint64_t expectedGeneration);
    void UpdateBrightness(int percent);
    void Invalidate();
};

// Queries every active display (WMI built-in + DDC/CI external; those neither can set at -1), sorted consistently.
std::vector<DisplayBrightness> QueryDisplayBrightnesses();
std::vector<DisplayBrightness> QueryCachedDisplayBrightnesses(bool forceRefresh = false);
void InvalidateDisplayBrightnessCache();
void UpdateCachedDisplayBrightness(int percent);
bool SetDisplayBrightness(const DisplayBrightness& display, int percent);
bool SetAllDisplaysBrightness(const std::vector<DisplayBrightness>& displays, int percent);

} // namespace atrium
