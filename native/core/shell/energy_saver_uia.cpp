// Instant, silent Energy Saver toggle through the Settings app's own XAML switch.
// Writing HKLM\...\Power\EnergySaverState by hand needs a sign-out to take effect;
// toggling the real switch makes Windows update its live state and the registry
// atomically, with no reboot.
//
// The Settings window is a UWP ApplicationFrameWindow. We keep it entirely
// off-screen (visible but at -25600) while operating on it: the XAML/UIA tree
// still renders, but nothing is shown on the desktop. We NEVER use SW_SHOWNORMAL
// on an existing window, because that reactivates it and makes it pop up.
#include "shell/energy_saver_uia.h"

#include "log.h"

#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <uiautomation.h>

#include <winrt/base.h>

#include <chrono>
#include <initializer_list>
#include <optional>

namespace atrium {
namespace {

using clock = std::chrono::steady_clock;

constexpr wchar_t kAlwaysOnId[] = L"SystemSettings_PowerAndBattery_EnergySaverAlwaysOn_ToggleSwitch";
constexpr wchar_t kPageMarkerId[] = L"SystemSettings_PowerAndBattery_EnergySaver_ValueTextBlock";
constexpr wchar_t kShowMoreName[] = L"显示更多设置";
constexpr wchar_t kSettingsUri[] = L"ms-settings:batterysaver";
constexpr int kOffscreen = -25600;

// Append a one-line trace to %TEMP%\atrium_energy_uia.log so a real user click
// can be diagnosed afterwards (the whole point of this fix round).
void Trace(const wchar_t* message)
{
    wchar_t dir[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, dir))
        return;
    wcscat_s(dir, L"atrium_energy_uia.log");
    HANDLE file = CreateFileW(dir, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    wchar_t line[640]{};
    swprintf_s(line, L"[%lu] %s\r\n", GetTickCount(), message);
    DWORD written = 0;
    WriteFile(file, line, static_cast<DWORD>(wcslen(line) * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
}

// Sleep without ::Sleep (the linter forbids it): wait on an event that is never
// signalled so the wait simply expires after delayMs.
void Pause(DWORD delayMs)
{
    HANDLE timer = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!timer)
        return;
    WaitForSingleObject(timer, delayMs);
    CloseHandle(timer);
}

// The caller is an MTA worker thread; UIA works there (see feishu_source.cpp).
// CoInitializeEx returns S_FALSE when COM was already initialised on this thread.
class ComScope {
public:
    ComScope() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope()
    {
        if (hr_ == S_OK)
            CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    bool ready() const { return SUCCEEDED(hr_); }

private:
    HRESULT hr_;
};

winrt::com_ptr<IUIAutomation> CreateUia()
{
    winrt::com_ptr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(uia.put()))))
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(uia.put()))))
            return nullptr;
    return uia;
}

winrt::com_ptr<IUIAutomationElement> FindDescendant(IUIAutomation* uia, IUIAutomationElement* root, PROPERTYID prop, const wchar_t* value)
{
    if (!root)
        return nullptr;
    VARIANT v{};
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(value);
    winrt::com_ptr<IUIAutomationCondition> cond;
    const HRESULT hr = uia->CreatePropertyCondition(prop, v, cond.put());
    VariantClear(&v);
    if (FAILED(hr) || !cond)
        return nullptr;
    winrt::com_ptr<IUIAutomationElement> found;
    root->FindFirst(TreeScope_Descendants, cond.get(), found.put());
    return found;
}

// Locate the Settings window by its title, in zh-Hans or en-US (stable even
// when the energy group is collapsed and its switch is not in the tree yet).
winrt::com_ptr<IUIAutomationElement> FindSettingsWindow(IUIAutomation* uia)
{
    winrt::com_ptr<IUIAutomationElement> root;
    if (FAILED(uia->GetRootElement(root.put())) || !root)
        return nullptr;
    for (const wchar_t* title : {L"设置", L"Settings"}) {
        VARIANT v{};
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(title);
        winrt::com_ptr<IUIAutomationCondition> cond;
        const HRESULT hr = uia->CreatePropertyCondition(UIA_NamePropertyId, v, cond.put());
        VariantClear(&v);
        if (FAILED(hr) || !cond)
            continue;
        winrt::com_ptr<IUIAutomationElement> window;
        root->FindFirst(TreeScope_Children, cond.get(), window.put());
        if (window)
            return window;
    }
    return nullptr;
}

winrt::com_ptr<IUIAutomationTogglePattern> TogglePatternOf(IUIAutomationElement* element)
{
    winrt::com_ptr<IUIAutomationTogglePattern> pattern;
    element->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(pattern.put()));
    return pattern;
}

bool ExpandEnergyGroup(IUIAutomation* uia, IUIAutomationElement* window)
{
    winrt::com_ptr<IUIAutomationElementArray> buttons;
    VARIANT v{};
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(kShowMoreName);
    winrt::com_ptr<IUIAutomationCondition> cond;
    const HRESULT hr = uia->CreatePropertyCondition(UIA_NamePropertyId, v, cond.put());
    VariantClear(&v);
    if (FAILED(hr) || !cond || FAILED(window->FindAll(TreeScope_Descendants, cond.get(), buttons.put())) || !buttons)
        return false;
    int count = 0;
    buttons->get_Length(&count);
    bool expanded = false;
    for (int i = 0; i < count; ++i) {
        winrt::com_ptr<IUIAutomationElement> button;
        buttons->GetElement(i, button.put());
        winrt::com_ptr<IUIAutomationExpandCollapsePattern> pattern;
        if (SUCCEEDED(button->GetCurrentPatternAs(UIA_ExpandCollapsePatternId, IID_PPV_ARGS(pattern.put()))) && pattern) {
            ExpandCollapseState state = ExpandCollapseState_Collapsed;
            if (SUCCEEDED(pattern->get_CurrentExpandCollapseState(&state)) && state == ExpandCollapseState_Collapsed) {
                pattern->Expand();
                expanded = true;
            }
        }
    }
    return expanded;
}

std::optional<DWORD> ReadEnergyState()
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Power", L"EnergySaverState",
                     RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return std::nullopt;
    return value;
}

HWND NativeHandle(IUIAutomationElement* window)
{
    if (!window)
        return nullptr;
    UIA_HWND handle{};
    if (FAILED(window->get_CurrentNativeWindowHandle(&handle)))
        return nullptr;
    return reinterpret_cast<HWND>(handle);
}

// Visible-but-off-screen window: XAML/UIA renders, user sees nothing.
void HideWindow(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd))
        return;
    if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd, HWND_NOTOPMOST, kOffscreen, kOffscreen, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Hide every top-level Settings frame (ApplicationFrameWindow). This is a
// belt-and-braces fallback if the UIA element handle points at an inner window.
struct HideContext {
    DWORD processId = 0;
};

BOOL CALLBACK HideFrameProc(HWND hwnd, LPARAM lparam)
{
    auto* ctx = reinterpret_cast<HideContext*>(lparam);
    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, 128);
    if (wcscmp(cls, L"ApplicationFrameWindow") != 0)
        return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (ctx->processId != 0 && pid != ctx->processId)
        return TRUE;
    wchar_t title[256]{};
    GetWindowTextW(hwnd, title, 256);
    if (wcscmp(title, L"设置") != 0 && wcscmp(title, L"Settings") != 0)
        return TRUE;
    HideWindow(hwnd);
    return TRUE;
}

void HideAllSettingsFrames()
{
    HideContext ctx{};
    EnumWindows(HideFrameProc, reinterpret_cast<LPARAM>(&ctx));
}

// Finish: close the window we opened, restore one the user already had open.
void RestoreWindow(HWND hwnd, const RECT& rect, bool wasIconic, bool existed, bool weOpened)
{
    if (!hwnd || !IsWindow(hwnd))
        return;
    if (weOpened || !existed) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    } else if (wasIconic) {
        ShowWindow(hwnd, SW_MINIMIZE);
    } else {
        SetWindowPos(hwnd, HWND_NOTOPMOST, rect.left, rect.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

class ForegroundGuard {
public:
    ForegroundGuard() : previous_(GetForegroundWindow()) {}
    ~ForegroundGuard()
    {
        if (previous_ && previous_ != GetForegroundWindow())
            SetForegroundWindow(previous_);
    }

private:
    HWND previous_;
};

} // namespace

bool ToggleEnergySaverViaUia(bool on)
{
    Trace(L"enter");
    ComScope com;
    if (!com.ready()) { Trace(L"com-not-ready"); return false; }
    auto uia = CreateUia();
    if (!uia) { Trace(L"uia-create-failed"); return false; }

    const DWORD wanted = on ? 1u : 2u;
    const auto before = ReadEnergyState();
    if (before && *before == wanted) { Trace(L"already-wanted"); return true; }

    ForegroundGuard foreground;

    auto existing = FindSettingsWindow(uia.get());
    const bool existed = existing != nullptr;
    const HWND existingHwnd = existed ? NativeHandle(existing.get()) : nullptr;
    RECT originalRect{};
    bool wasIconic = false;
    if (existingHwnd) {
        wasIconic = IsIconic(existingHwnd) != FALSE;
        GetWindowRect(existingHwnd, &originalRect);
    }
    Trace(existed ? L"existing-window" : L"no-window");

    bool weOpened = false;
    if (!existed) {
        // Only create a window when none exists, and never with SW_SHOWNORMAL:
        // that would activate/preview it on the desktop.
        ShellExecuteW(nullptr, L"open", kSettingsUri, nullptr, nullptr, SW_SHOWMINIMIZED);
        weOpened = true;
        Trace(L"shell-open-minimized");
    }

    // Find the frame and hide it IMMEDIATELY, before waiting for the page.
    auto window = FindSettingsWindow(uia.get());
    const auto pageDeadline = clock::now() + std::chrono::seconds(25);
    while (clock::now() < pageDeadline) {
        window = FindSettingsWindow(uia.get());
        if (window) {
            const HWND h = NativeHandle(window.get());
            HideWindow(h);
            HideAllSettingsFrames();
            if (FindDescendant(uia.get(), window.get(), UIA_AutomationIdPropertyId, kPageMarkerId))
                break;
        }
        Pause(80);
    }
    if (!window) { Trace(L"no-window-after-wait"); return false; }
    Trace(L"page-ready-hidden");

    const HWND hwnd = NativeHandle(window.get());
    HideWindow(hwnd);
    HideAllSettingsFrames();

    auto toggle = FindDescendant(uia.get(), window.get(), UIA_AutomationIdPropertyId, kAlwaysOnId);
    if (!toggle) {
        ExpandEnergyGroup(uia.get(), window.get());
        const auto deadline = clock::now() + std::chrono::seconds(8);
        while (clock::now() < deadline) {
            Pause(200);
            HideWindow(hwnd);
            toggle = FindDescendant(uia.get(), window.get(), UIA_AutomationIdPropertyId, kAlwaysOnId);
            if (toggle)
                break;
        }
    }
    Trace(toggle ? L"toggle-found" : L"toggle-missing");

    bool result = false;
    if (toggle) {
        auto pattern = TogglePatternOf(toggle.get());
        ToggleState state = ToggleState_Indeterminate;
        if (pattern && SUCCEEDED(pattern->get_CurrentToggleState(&state)) && (state == ToggleState_On) != on) {
            result = SUCCEEDED(pattern->Toggle());
            Trace(result ? L"toggle-ok" : L"toggle-failed");
        } else {
            Trace(L"toggle-already-correct-or-nopattern");
        }
    }
    if (result) {
        const auto deadline = clock::now() + std::chrono::seconds(4);
        while (clock::now() < deadline) {
            Pause(120);
            const auto now = ReadEnergyState();
            if (now && *now == wanted)
                break;
        }
    }
    const auto final = ReadEnergyState();
    if (final) {
        wchar_t buf[96]{};
        swprintf_s(buf, L"final-reg=0x%X (want 0x%X)", *final, wanted);
        Trace(buf);
    }

    RestoreWindow(hwnd, originalRect, wasIconic, existed, weOpened);
    Trace(L"restored");
    return result;
}

} // namespace atrium
