#include "shell/window_glass.h"

#include "log.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Attributes added after the SDK this may be built with; the values are stable in DWM.
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMSBT_NONE
#define DWMSBT_NONE 0 // no system backdrop: the window's own clear glass shows the wallpaper through
#endif
#ifndef DWMSBT_TRANSIENTWINDOW
#define DWMSBT_TRANSIENTWINDOW 3 // acrylic: the windows behind the glass are blurred live
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWCP_DEFAULT
#define DWMWCP_DEFAULT 0
#endif
#ifndef DWMWA_COLOR_DEFAULT
#define DWMWA_COLOR_DEFAULT 0xFFFFFFFF
#endif

namespace atrium {

namespace {

constexpr int kAccentDisabled = 0;
constexpr int kAccentAcrylicBlurBehind = 4; // ACCENT_ENABLE_ACRYLICBLURBEHIND
constexpr int kAccentFlagDrawAllBorders = 2;
constexpr int kWcaAccentPolicy = 19;

struct AccentPolicy {
    int accentState;
    int accentFlags;
    DWORD gradientColor; // 0xAABBGGRR
    int animationId;
};

struct CompositionAttributeData {
    int attrib;
    void* data;
    SIZE_T size;
};

using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, CompositionAttributeData*);

SetWindowCompositionAttributeFn CompositionSetter()
{
    static const SetWindowCompositionAttributeFn kFn = [] {
        const HMODULE user32 = GetModuleHandleW(L"user32.dll");
        const FARPROC proc = user32 ? GetProcAddress(user32, "SetWindowCompositionAttribute") : nullptr;
        SetWindowCompositionAttributeFn out = nullptr;
        static_assert(sizeof(out) == sizeof(proc));
        std::memcpy(reinterpret_cast<void*>(&out), reinterpret_cast<const void*>(&proc), sizeof(out));
        return out;
    }();
    return kFn;
}

bool SetAccent(HWND window, int state, DWORD color)
{
    const SetWindowCompositionAttributeFn fn = CompositionSetter();
    if (!fn)
        return false;
    AccentPolicy policy{state, state == kAccentAcrylicBlurBehind ? kAccentFlagDrawAllBorders : 0, color, 0};
    CompositionAttributeData data{kWcaAccentPolicy, &policy, sizeof(policy)};
    return fn(window, &data) != FALSE;
}

} // namespace

struct WindowGlass::Impl {
    struct Original {
        DWORD backdrop = 0;
        DWORD corner = 0;
        DWORD border = 0;
        LONG_PTR exStyle = 0;
        bool hasBackdrop = false, hasCorner = false, hasBorder = false, accentApplied = false, layeredApplied = false;
    };

    bool enabled = false;
    Material material;
    std::unordered_map<HWND, Original> applied;
    HWINEVENTHOOK showHook = nullptr, destroyHook = nullptr, uncloakHook = nullptr;

    static BOOL CALLBACK Collect(HWND window, LPARAM context)
    {
        reinterpret_cast<Impl*>(context)->ApplyWindow(window);
        return TRUE;
    }

    static void CALLBACK Showed(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD)
    {
        if (object == OBJID_WINDOW && g_current)
            g_current->ApplyWindow(window);
    }

    static void CALLBACK Destroyed(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD)
    {
        if (object == OBJID_WINDOW && g_current)
            g_current->applied.erase(window); // the window is gone: nothing to put back
    }

    static void CALLBACK Uncloaked(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD)
    {
        if (object == OBJID_WINDOW && g_current)
            g_current->ApplyWindow(window);
    }

    static inline Impl* g_current = nullptr; // the one instance, for the out-of-context hooks

    static bool Eligible(HWND window)
    {
        if (!window || !IsWindow(window) || !IsWindowVisible(window) || IsIconic(window))
            return false;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid == GetCurrentProcessId())
            return false;
        wchar_t name[128]{};
        const int nameLength = GetClassNameW(window, name, static_cast<int>(std::size(name)));
        if (nameLength <= 0)
            return false;
        const std::wstring_view className(name, static_cast<size_t>(nameLength));
        if (className.starts_with(L"Atrium"))
            return false;
        constexpr std::wstring_view kShellClasses[] = {
            L"Progman",
            L"WorkerW",
            L"Shell_TrayWnd",
            L"Shell_SecondaryTrayWnd",
            L"Windows.UI.Core.CoreWindow",
            L"Xaml_WindowedPopupClass",
            L"ForegroundStaging",
            L"MultitaskingViewFrame",
            L"tooltips_class32",
            L"#32768",
            L"SysShadow",
            L"TaskListThumbnailWnd",
        };
        for (const std::wstring_view skip : kShellClasses)
            if (className == skip)
                return false;
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
        if ((style & WS_CHILD) != 0)
            return false;
        if ((exStyle & WS_EX_TOOLWINDOW) != 0 || (exStyle & WS_EX_LAYERED) != 0 || (exStyle & WS_EX_NOREDIRECTIONBITMAP) != 0)
            return false;
        if ((style & WS_CAPTION) != WS_CAPTION)
            return false;
        if (GetWindowTextLengthW(window) == 0)
            return false;
        DWORD cloaked = 0;
        return FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || cloaked == 0;
    }

    // Explorer and standard dialogs paint their own text with the system theme colors.
    // ACCENT_ENABLE_ACRYLICBLURBEHIND tints the whole client area, which makes their
    // text unreadable in light mode (white on white). Keep the backdrop material but
    // skip the accent tint for these windows; the material still shows through.
    static bool DrawsOwnText(HWND window)
    {
        wchar_t name[128]{};
        const int length = GetClassNameW(window, name, static_cast<int>(std::size(name)));
        if (length <= 0)
            return false;
        const std::wstring_view className(name, static_cast<size_t>(length));
        return className == L"CabinetWClass" || className == L"#32770";
    }

    DWORD RimColor() const
    {
        // The material's tint, lifted towards white by its highlight: the glass's bright rim.
        const double h = std::clamp(material.highlight, 0.0, 1.0);
        auto lift = [h](uint32_t channel) {
            const double c = static_cast<double>(channel);
            return static_cast<uint32_t>(std::lround(c + (255.0 - c) * h * 0.65));
        };
        const uint32_t r = lift((material.tint >> 16) & 0xFF);
        const uint32_t g = lift((material.tint >> 8) & 0xFF);
        const uint32_t b = lift(material.tint & 0xFF);
        return static_cast<DWORD>((r << 16) | (g << 8) | b); // COLORREF: 0x00BBGGRR
    }

    DWORD TintColor() const
    {
        // ACCENT_ENABLE_ACRYLICBLURBEHIND wants 0xAABBGGRR: opacity from the material's transparency
        // (1 = clear glass, no veil), hue from its tint.
        const double clear = std::clamp(material.transparency, 0.0, 1.0);
        const auto alpha = static_cast<uint32_t>(std::lround((1.0 - clear) * 255.0));
        const uint32_t r = (material.tint >> 16) & 0xFF;
        const uint32_t g = (material.tint >> 8) & 0xFF;
        const uint32_t b = material.tint & 0xFF;
        return (alpha << 24) | (b << 16) | (g << 8) | r;
    }

    // Liquid is a clear material: the window itself becomes slightly translucent so
    // its whole client area (lists, cards, toolbars) shows the wallpaper through, not
    // just the title bar. Frosted keeps the old acrylic backdrop for the frosted preset.
    bool Frosted() const { return material.blur >= 0.7; }

    static BYTE ClearAlpha(double transparency)
    {
        // 255 = opaque, lower = more wallpaper. The clear end (~0.95) lands near 222,
        // enough glass to read through without losing the ink of the app's own text.
        const double clear = std::clamp(transparency, 0.0, 1.0);
        return static_cast<BYTE>(std::lround(255.0 - 35.0 * clear));
    }

    bool Paint(HWND window) const
    {
        const bool frosted = Frosted();
        const DWORD backdrop = frosted ? DWMSBT_TRANSIENTWINDOW : DWMSBT_NONE;
        DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
        const DWORD corner = material.edge > 0.0 ? DWMWCP_ROUND : DWMWCP_DEFAULT;
        DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        if (material.highlight > 0.0) {
            const DWORD rim = RimColor();
            DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &rim, sizeof(rim));
        }
        if (!frosted) {
            // A layered window keeps the app painting its own text and section cards:
            // only the composited result is translucent, so partitions stay crisp and
            // no foreign process is injected. Eligibility skips windows that arrived
            // layered; only windows we layered here are restored below.
            const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
            if ((exStyle & WS_EX_LAYERED) == 0)
                SetWindowLongPtrW(window, GWL_EXSTYLE, exStyle | WS_EX_LAYERED);
            SetLayeredWindowAttributes(window, 0, ClearAlpha(material.transparency), LWA_ALPHA);
            return false; // no accent to undo: it was the white-text and frosted-glass cause
        }
        if (DrawsOwnText(window))
            return false; // frosted backdrop only; an accent tint would wash out the text
        return SetAccent(window, kAccentAcrylicBlurBehind, TintColor());
    }

    void ApplyWindow(HWND window)
    {
        if (!enabled || !IsWindow(window))
            return;
        // A window we made layered must stay eligible on later material changes:
        // Eligible() deliberately skips windows that were layered before we saw them.
        if (applied.contains(window)) {
            Paint(window);
            return;
        }
        if (!Eligible(window))
            return;
        Original original;
        original.exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
        original.hasBackdrop = SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &original.backdrop, sizeof(original.backdrop)));
        original.hasCorner = SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &original.corner, sizeof(original.corner)));
        original.hasBorder = SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_BORDER_COLOR, &original.border, sizeof(original.border)));
        original.accentApplied = Paint(window);
        original.layeredApplied = !Frosted() && (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) != 0;
        applied.emplace(window, original);
    }

    void Restore(HWND window)
    {
        const auto it = applied.find(window);
        if (it == applied.end())
            return;
        const Original& original = it->second;
        if (IsWindow(window)) {
            DWORD backdrop = original.hasBackdrop ? original.backdrop : 0;
            DwmSetWindowAttribute(window, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
            const DWORD corner = original.hasCorner ? original.corner : DWMWCP_DEFAULT;
            DwmSetWindowAttribute(window, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
            if (original.hasBorder) {
                DWORD border = original.border;
                DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
            } else {
                const DWORD border = DWMWA_COLOR_DEFAULT;
                DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
            }
            if (original.accentApplied)
                SetAccent(window, kAccentDisabled, 0);
            if (original.layeredApplied) {
                SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
                SetWindowLongPtrW(window, GWL_EXSTYLE, original.exStyle);
            }
        }
        applied.erase(it);
    }

    void RestoreAll()
    {
        std::vector<HWND> windows;
        windows.reserve(applied.size());
        for (const auto& entry : applied)
            windows.push_back(entry.first);
        for (HWND window : windows)
            Restore(window);
        applied.clear();
    }

    void InstallHooks()
    {
        if (showHook && destroyHook && uncloakHook)
            return;
        g_current = this;
        const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        showHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, &Impl::Showed, 0, 0, flags);
        destroyHook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_DESTROY, nullptr, &Impl::Destroyed, 0, 0, flags);
        uncloakHook = SetWinEventHook(EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, &Impl::Uncloaked, 0, 0, flags);
    }

    void RemoveHooks()
    {
        if (showHook)
            UnhookWinEvent(showHook);
        if (destroyHook)
            UnhookWinEvent(destroyHook);
        if (uncloakHook)
            UnhookWinEvent(uncloakHook);
        showHook = destroyHook = uncloakHook = nullptr;
        if (g_current == this)
            g_current = nullptr;
    }

    void ApplySettings(const Settings& settings)
    {
        const bool want = settings.windowGlass;
        const Material wanted = settings.MaterialFor(MaterialSurface::Window);
        if (!want) {
            if (enabled || !applied.empty()) {
                RestoreAll();
                RemoveHooks();
                Log(L"window-glass: off");
            }
            enabled = false;
            return;
        }
        const bool wasFrosted = Frosted();
        const bool first = !enabled;
        const bool changed = first || !(wanted == material);
        material = wanted;
        enabled = true;
        InstallHooks();
        if (!changed)
            return;
        if (!first && wasFrosted != Frosted()) {
            // Undo the old mode's effect before painting the new one: an acrylic
            // accent and a layered window are different compositing paths.
            for (auto& entry : applied) {
                const HWND window = entry.first;
                if (!IsWindow(window))
                    continue;
                if (wasFrosted && entry.second.accentApplied) {
                    SetAccent(window, kAccentDisabled, 0);
                    entry.second.accentApplied = false;
                }
                if (!wasFrosted && entry.second.layeredApplied) {
                    SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
                    SetWindowLongPtrW(window, GWL_EXSTYLE, entry.second.exStyle);
                    entry.second.layeredApplied = false;
                }
            }
        }
        if (!first) {
            for (auto& entry : applied) {
                const HWND window = entry.first;
                if (!IsWindow(window))
                    continue;
                Paint(window);
                if (!Frosted() && (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) != 0)
                    entry.second.layeredApplied = true;
            }
        }
        EnumWindows(&Impl::Collect, reinterpret_cast<LPARAM>(this));
        Log(L"window-glass: %s, %zu window(s) in %s glass (tint #%06X, transparency %.2f, alpha %u)", first ? L"on" : L"material changed", applied.size(),
            Frosted() ? L"frosted" : L"clear liquid", material.tint & 0xFFFFFF, material.transparency, unsigned(ClearAlpha(material.transparency)));
    }
};

WindowGlass::WindowGlass() : impl_(std::make_unique<Impl>()) {}

WindowGlass::~WindowGlass() { Shutdown(); }

void WindowGlass::Apply(const Settings& settings) { impl_->ApplySettings(settings); }

void WindowGlass::Shutdown()
{
    if (!impl_)
        return;
    impl_->enabled = false;
    impl_->RestoreAll();
    impl_->RemoveHooks();
}

} // namespace atrium
