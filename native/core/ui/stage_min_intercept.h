// Off-thread minimize button detector and click interceptor for Stage Manager so the flight
// overlay paints over the live window before Windows minimizes it (zero desktop flash).
#pragma once

#include <windows.h>

#include <condition_variable>
#include <mutex>
#include <thread>

namespace atrium {

class StageMinIntercept {
public:
    StageMinIntercept(HWND notifyHwnd, UINT notifyMsg);
    ~StageMinIntercept();

    StageMinIntercept(const StageMinIntercept&) = delete;
    StageMinIntercept& operator=(const StageMinIntercept&) = delete;

    void SetActive(bool on);
    void HoverTitleBar(HWND window, const RECT& windowRect, POINT pointer);
    void ClearTarget();

private:
    struct ProbeRequest {
        HWND window = nullptr;
        RECT windowRect{};
        POINT pointer{};
    };

    static bool HandleMouse(void* context, WPARAM wparam, POINT pt, bool injected);
    bool OnMouse(WPARAM wparam, POINT pt, bool injected);
    void WorkerLoop();

    HWND notifyHwnd_ = nullptr;
    UINT notifyMsg_ = 0;
    bool active_ = false;
    int hookToken_ = 0;

    // Read by the WH_MOUSE_LL hook callback (fast copy, never held during IPC/UIA).
    std::mutex targetMutex_;
    HWND targetHwnd_ = nullptr;
    RECT targetWindowRect_{};
    RECT targetMinRect_{};
    bool targetHasMin_ = false;
    ULONGLONG targetProbedAt_ = 0;
    HWND pressedHwnd_ = nullptr; // hook-thread only

    std::mutex probeMutex_;
    std::condition_variable probeCv_;
    bool stop_ = false;
    bool hasPending_ = false;
    ProbeRequest pending_{};
    std::thread worker_;
};

} // namespace atrium
