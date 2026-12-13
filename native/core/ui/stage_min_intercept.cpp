#include "ui/stage_min_intercept.h"

#include "log.h"
#include "shell/keyboard_hook.h"

#include <oleauto.h>
#include <uiautomation.h>
#include <winrt/base.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <string_view>
#include <utility>

namespace atrium {

namespace {

constexpr DWORD kHitTestTimeoutMs = 20;
constexpr ULONGLONG kNegativeCacheMs = 1500;

bool SameRootWindow(HWND child, HWND target)
{
    if (!child || !target)
        return false;
    return child == target || GetAncestor(child, GA_ROOT) == target || GetAncestor(child, GA_ROOTOWNER) == target;
}

bool QueryHitTest(HWND window, int x, int y, LRESULT& hit)
{
    DWORD_PTR out = 0;
    if (!SendMessageTimeoutW(window, WM_NCHITTEST, 0, MAKELPARAM(x, y), SMTO_ABORTIFHUNG | SMTO_BLOCK, kHitTestTimeoutMs, &out))
        return false;
    hit = static_cast<LRESULT>(out);
    return true;
}

bool ValidButtonRect(const RECT& btn, const RECT& win)
{
    const LONG w = btn.right - btn.left;
    const LONG h = btn.bottom - btn.top;
    if (w < 14 || w > 200 || h < 14 || h > 110)
        return false;
    const LONG winW = win.right - win.left;
    const LONG winH = win.bottom - win.top;
    const LONG rightBand = std::min<LONG>(winW, 480);
    const LONG topBand = std::min<LONG>(winH, 130);
    return btn.left >= win.right - rightBand - 8 && btn.right <= win.right + 8 && btn.top >= win.top - 8 && btn.bottom <= win.top + topBand + 8;
}

bool ProbeViaHitTest(HWND window, const RECT& win, POINT pt, RECT& outRect)
{
    int seedX = 0, seedY = 0;
    bool found = false;
    LRESULT ht = HTNOWHERE;
    if (QueryHitTest(window, pt.x, pt.y, ht) && ht == HTMINBUTTON) {
        seedX = pt.x;
        seedY = pt.y;
        found = true;
    } else {
        const LONG y = win.top + std::clamp<LONG>((win.bottom - win.top) / 40, 14, 28);
        const LONG maxDx = std::min<LONG>(win.right - win.left - 16, 400);
        for (LONG dx = 32; dx <= maxDx; dx += 20) {
            const LONG x = win.right - dx;
            if (!QueryHitTest(window, x, y, ht))
                return false; // hung or unresponsive
            if (ht == HTMINBUTTON) {
                seedX = x;
                seedY = y;
                found = true;
                break;
            }
        }
    }
    if (!found)
        return false;

    auto scanEdge = [&](int dx, int dy, int maxSteps) {
        int x = seedX, y = seedY;
        for (int step = 0; step < maxSteps; ++step) {
            const int nx = x + dx, ny = y + dy;
            LRESULT h = HTNOWHERE;
            if (!QueryHitTest(window, nx, ny, h) || h != HTMINBUTTON)
                break;
            x = nx;
            y = ny;
        }
        return dx != 0 ? x : y;
    };

    RECT btn{};
    btn.left = scanEdge(-4, 0, 48);
    btn.right = scanEdge(4, 0, 48) + 4;
    btn.top = scanEdge(0, -4, 28);
    btn.bottom = scanEdge(0, 4, 28) + 4;
    if (!ValidButtonRect(btn, win))
        return false;
    outRect = btn;
    return true;
}

bool EqualsIgnoreCaseAscii(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::towlower(a[i]) != std::towlower(b[i]))
            return false;
    return true;
}

bool IsMinimizeLabel(std::wstring_view name, std::wstring_view autoId)
{
    static constexpr std::array<std::wstring_view, 4> kAutoIds = {L"Minimize", L"Minimize-Restore", L"MinimizeButton", L"minimize"};
    for (const auto id : kAutoIds)
        if (EqualsIgnoreCaseAscii(autoId, id))
            return true;
    static constexpr std::array<std::wstring_view, 5> kNames = {L"最小化", L"Minimize", L"Minimize Window", L"Свернуть", L"Simge durumuna küçült"};
    for (const auto n : kNames)
        if (name == n || EqualsIgnoreCaseAscii(name, n))
            return true;
    return false;
}

bool ExtractButtonRect(IUIAutomationElement* el, const RECT& win, bool checkLabel, RECT& outRect)
{
    if (!el)
        return false;
    CONTROLTYPEID type = 0;
    if (FAILED(el->get_CurrentControlType(&type)) || type != UIA_ButtonControlTypeId)
        return false;
    if (checkLabel) {
        BSTR nameBstr = nullptr;
        BSTR idBstr = nullptr;
        el->get_CurrentName(&nameBstr);
        el->get_CurrentAutomationId(&idBstr);
        const std::wstring_view name = nameBstr ? std::wstring_view(nameBstr, SysStringLen(nameBstr)) : std::wstring_view{};
        const std::wstring_view id = idBstr ? std::wstring_view(idBstr, SysStringLen(idBstr)) : std::wstring_view{};
        const bool match = IsMinimizeLabel(name, id);
        if (nameBstr)
            SysFreeString(nameBstr);
        if (idBstr)
            SysFreeString(idBstr);
        if (!match)
            return false;
    }
    RECT br{};
    if (FAILED(el->get_CurrentBoundingRectangle(&br)))
        return false;
    if (!ValidButtonRect(br, win))
        return false;
    outRect = br;
    return true;
}

winrt::com_ptr<IUIAutomationCondition> BuildMinimizeCondition(IUIAutomation* uia)
{
    auto propStr = [&](PROPERTYID prop, const wchar_t* text) -> winrt::com_ptr<IUIAutomationCondition> {
        VARIANT v{};
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(text);
        winrt::com_ptr<IUIAutomationCondition> cond;
        if (v.bstrVal) {
            uia->CreatePropertyCondition(prop, v, cond.put());
            SysFreeString(v.bstrVal);
        }
        return cond;
    };
    VARIANT btnVar{};
    btnVar.vt = VT_I4;
    btnVar.lVal = UIA_ButtonControlTypeId;
    winrt::com_ptr<IUIAutomationCondition> btnCond;
    if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, btnVar, btnCond.put())) || !btnCond)
        return {};

    winrt::com_ptr<IUIAutomationCondition> anyMatch;
    auto addOr = [&](winrt::com_ptr<IUIAutomationCondition> c) {
        if (!c)
            return;
        if (!anyMatch) {
            anyMatch = std::move(c);
            return;
        }
        winrt::com_ptr<IUIAutomationCondition> combined;
        if (SUCCEEDED(uia->CreateOrCondition(anyMatch.get(), c.get(), combined.put())) && combined)
            anyMatch = std::move(combined);
    };
    addOr(propStr(UIA_NamePropertyId, L"最小化"));
    addOr(propStr(UIA_NamePropertyId, L"Minimize"));
    addOr(propStr(UIA_AutomationIdPropertyId, L"Minimize"));
    addOr(propStr(UIA_AutomationIdPropertyId, L"Minimize-Restore"));
    addOr(propStr(UIA_AutomationIdPropertyId, L"MinimizeButton"));
    if (!anyMatch)
        return {};
    winrt::com_ptr<IUIAutomationCondition> full;
    if (FAILED(uia->CreateAndCondition(btnCond.get(), anyMatch.get(), full.put())))
        return {};
    return full;
}

bool ProbeViaUia(IUIAutomation* uia, IUIAutomationCondition* minCond, HWND window, const RECT& win, POINT pt, RECT& outRect)
{
    if (!uia)
        return false;
    winrt::com_ptr<IUIAutomationElement> atPt;
    if (SUCCEEDED(uia->ElementFromPoint(pt, atPt.put())) && atPt && ExtractButtonRect(atPt.get(), win, true, outRect))
        return true;
    if (!minCond)
        return false;
    winrt::com_ptr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(window, root.put())) || !root)
        return false;
    winrt::com_ptr<IUIAutomationElement> found;
    if (FAILED(root->FindFirst(TreeScope_Descendants, minCond, found.put())) || !found)
        return false;
    return ExtractButtonRect(found.get(), win, false, outRect);
}

} // namespace

StageMinIntercept::StageMinIntercept(HWND notifyHwnd, UINT notifyMsg) : notifyHwnd_(notifyHwnd), notifyMsg_(notifyMsg) {}

StageMinIntercept::~StageMinIntercept() { SetActive(false); }

void StageMinIntercept::SetActive(bool on)
{
    if (on == active_)
        return;
    active_ = on;
    if (on) {
        {
            const std::lock_guard lock(probeMutex_);
            stop_ = false;
            hasPending_ = false;
        }
        worker_ = std::thread([this] { WorkerLoop(); });
        hookToken_ = KeyboardHook::Instance().AddMouseHandler(&StageMinIntercept::HandleMouse, this);
    } else {
        if (hookToken_ > 0) {
            KeyboardHook::Instance().RemoveMouseHandler(hookToken_);
            hookToken_ = 0;
        }
        {
            const std::lock_guard lock(probeMutex_);
            stop_ = true;
            hasPending_ = false;
        }
        probeCv_.notify_all();
        if (worker_.joinable())
            worker_.join();
        ClearTarget();
    }
}

void StageMinIntercept::ClearTarget()
{
    const std::lock_guard lock(targetMutex_);
    targetHwnd_ = nullptr;
    targetWindowRect_ = {};
    targetMinRect_ = {};
    targetHasMin_ = false;
    targetProbedAt_ = 0;
}

void StageMinIntercept::HoverTitleBar(HWND window, const RECT& windowRect, POINT pointer)
{
    if (!active_ || !window)
        return;
    const ULONGLONG now = GetTickCount64();
    {
        const std::lock_guard lock(targetMutex_);
        if (targetHwnd_ == window && EqualRect(&targetWindowRect_, &windowRect)) {
            if (targetHasMin_ || now - targetProbedAt_ < kNegativeCacheMs)
                return;
        } else if (targetHwnd_ != window) {
            targetHwnd_ = nullptr;
            targetHasMin_ = false;
        }
    }
    {
        const std::lock_guard lock(probeMutex_);
        pending_ = {window, windowRect, pointer};
        hasPending_ = true;
    }
    probeCv_.notify_one();
}

bool StageMinIntercept::HandleMouse(void* context, WPARAM wparam, POINT pt, bool injected)
{
    return static_cast<StageMinIntercept*>(context)->OnMouse(wparam, pt, injected);
}

bool StageMinIntercept::OnMouse(WPARAM wparam, POINT pt, bool injected)
{
    if (injected)
        return false;
    HWND target = nullptr;
    RECT minRect{};
    bool hasMin = false;
    {
        const std::lock_guard lock(targetMutex_);
        target = targetHwnd_;
        minRect = targetMinRect_;
        hasMin = targetHasMin_;
    }

    if (wparam == WM_LBUTTONDOWN) {
        pressedHwnd_ = nullptr;
        if (!hasMin || !target || !PtInRect(&minRect, pt))
            return false;
        if (!SameRootWindow(GetForegroundWindow(), target) || !SameRootWindow(WindowFromPoint(pt), target))
            return false;
        pressedHwnd_ = target;
        return true;
    }
    if (wparam == WM_LBUTTONUP && pressedHwnd_ != nullptr) {
        HWND h = std::exchange(pressedHwnd_, nullptr);
        if (hasMin && h == target && PtInRect(&minRect, pt) && SameRootWindow(GetForegroundWindow(), h)) {
            ClearTarget();
            PostMessageW(notifyHwnd_, notifyMsg_, reinterpret_cast<WPARAM>(h), 0);
        }
        return true;
    }
    return false;
}

void StageMinIntercept::WorkerLoop()
{
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    winrt::com_ptr<IUIAutomation> uia;
    winrt::com_ptr<IUIAutomationCondition> minCond;
    if (SUCCEEDED(comHr) || comHr == RPC_E_CHANGED_MODE) {
        if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(uia.put()))) && uia)
            minCond = BuildMinimizeCondition(uia.get());
    }

    for (;;) {
        ProbeRequest req{};
        {
            std::unique_lock lock(probeMutex_);
            probeCv_.wait(lock, [this] { return stop_ || hasPending_; });
            if (stop_)
                break;
            req = pending_;
            hasPending_ = false;
        }
        if (!IsWindow(req.window) || IsIconic(req.window) || !SameRootWindow(GetForegroundWindow(), req.window))
            continue;

        RECT found{};
        const bool ok = ProbeViaHitTest(req.window, req.windowRect, req.pointer, found) ||
                        ProbeViaUia(uia.get(), minCond.get(), req.window, req.windowRect, req.pointer, found);
        const ULONGLONG now = GetTickCount64();
        {
            const std::lock_guard lock(targetMutex_);
            targetHwnd_ = req.window;
            targetWindowRect_ = req.windowRect;
            targetMinRect_ = ok ? found : RECT{};
            targetHasMin_ = ok;
            targetProbedAt_ = now;
        }
        if (ok) {
            Log(L"stage: minimize button ready for %p (%ld,%ld-%ld,%ld)", req.window, found.left, found.top, found.right, found.bottom);
        }
    }

    minCond = nullptr;
    uia = nullptr;
    if (SUCCEEDED(comHr))
        CoUninitialize();
}

} // namespace atrium
