// Lightweight CPU, RAM and GPU utilization sampler for the optional menu bar monitor.
#pragma once

#include <cstdint>
#include <memory>

namespace atrium {

struct SystemUsage {
    int cpuPercent = 0;  // 0..100
    int gpuPercent = -1; // 0..100, or -1 when GPU counters are unavailable
    int ramPercent = 0;  // 0..100
};

// Created and polled only while the optional menu bar system monitor is enabled.
class SystemMonitor {
public:
    SystemMonitor();
    ~SystemMonitor();
    SystemMonitor(const SystemMonitor&) = delete;
    SystemMonitor& operator=(const SystemMonitor&) = delete;

    // Captures initial counter baselines (CPU FILETIME and PDH GPU query).
    void Prime();
    // Samples delta CPU/GPU usage and current RAM load.
    SystemUsage Sample();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint64_t cpuIdle_ = 0;
    uint64_t cpuTotal_ = 0;
    int lastCpu_ = 0;
};

} // namespace atrium
