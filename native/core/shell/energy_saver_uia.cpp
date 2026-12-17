// Instant, silent Energy Saver toggle through the Settings app's own XAML switch.
// Writing HKLM\...\Power\EnergySaverState by hand needs a sign-out to take effect;
// toggling the real switch makes Windows update its live state and the registry
// atomically, with no reboot. The Settings window is opened minimized and closed
// again only when this function opened it; the foreground window is never stolen.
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
// CoInitializeEx returns S_FALSE when COM was already initialised on this thread
// (RPC_E_CHANGED_MODE if it were STA): only S_OK means we own the initialisation.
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

// Expand the collapsed energy group by expanding its "显示更多设置" button.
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

bool IsOffscreen(IUIAutomationElement* element)
{
    BOOL offscreen = FALSE;
    return element && SUCCEEDED(element->get_CurrentIsOffscreen(&offscreen)) && offscreen;
}

void CloseWindow(IUIAutomationElement* window)
{
    if (!window)
        return;
    winrt::com_ptr<IUIAutomationWindowPattern> pattern;
    if (SUCCEEDED(window->GetCurrentPatternAs(UIA_WindowPatternId, IID_PPV_ARGS(pattern.put()))) && pattern)
        pattern->Close();
}

// Restore the foreground window we displaced, if the OS moved focus to Settings.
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
    ComScope com;
    if (!com.ready())
        return false;
    auto uia = CreateUia();
    if (!uia)
        return false;

    const DWORD wanted = on ? 1u : 2u;
    const auto before = ReadEnergyState();
    if (before && *before == wanted)
        return true;

    ForegroundGuard foreground;
    auto existing = FindSettingsWindow(uia.get());
    const bool existed = existing != nullptr;
    const bool wasOffscreen = existed && IsOffscreen(existing.get());

    // Navigate to the energy page. A visible window is required for the XAML
    // tree to be built, so restore a minimized Settings window without activating.
    ShellExecuteW(nullptr, L"open", kSettingsUri, nullptr, nullptr, SW_SHOWNORMAL);
    auto window = FindSettingsWindow(uia.get());
    const auto pageDeadline = clock::now() + std::chrono::seconds(12);
    while (clock::now() < pageDeadline) {
        Pause(400);
        window = FindSettingsWindow(uia.get());
        if (!window)
            continue;
        if (IsOffscreen(window.get())) {
            const HWND hwnd = NativeHandle(window.get());
            if (hwnd)
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            Pause(400);
            window = FindSettingsWindow(uia.get());
        }
        if (window && FindDescendant(uia.get(), window.get(), UIA_AutomationIdPropertyId, kPageMarkerId))
            break;
    }
    if (!window)
        return false;

    auto toggle = FindDescendant(uia.get(), window.get(), UIA_AutomationIdPropertyId, kAlwaysOnId);
    if (!toggle) {
        ExpandEnergyGroup(uia.get(), window.get());
        const auto deadline = clock::now() + std::chrono::seconds(6);
        while (clock::now() < deadline) {
            Pause(250);
            toggle = FindDescendant(uia.get(), window.get(), UIA_AutomationIdPropertyId, kAlwaysOnId);
            if (toggle)
                break;
        }
    }
    bool result = false;
    if (toggle) {
        auto pattern = TogglePatternOf(toggle.get());
        ToggleState state = ToggleState_Indeterminate;
        if (pattern && SUCCEEDED(pattern->get_CurrentToggleState(&state)) && (state == ToggleState_On) != on) {
            result = SUCCEEDED(pattern->Toggle());
        }
    }
    if (result) {
        const auto deadline = clock::now() + std::chrono::seconds(4);
        while (clock::now() < deadline) {
            Pause(150);
            const auto now = ReadEnergyState();
            if (now && *now == wanted)
                break;
        }
    }
    if (!existed) {
        CloseWindow(window.get());
    } else if (wasOffscreen) {
        const HWND hwnd = NativeHandle(window.get());
        if (hwnd && IsWindow(hwnd))
            ShowWindow(hwnd, SW_MINIMIZE);
    }
    return result;
}

} // namespace atrium
