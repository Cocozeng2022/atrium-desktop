#include "ui/menu_bar.h"

#include "localization.h"
#include "log.h"
#include "posted.h"
#include "render/capture.h"
#include "shell/displays.h"
#include "shell/games.h"
#include "shell/radios.h"
#include "shell/shell_icon.h"
#include "shell/shell_taskbar.h"
#include "shell/system_monitor.h"
#include "shell/tray_model.h"

#include <dwmapi.h>
#include <objbase.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace atrium {

namespace {

constexpr UINT_PTR kClockTimer = 0x4D31, kPointerTimer = 0x4D32, kTipTimer = 0x4D33, kRemoveRetryTimer = 0x4D34, kStackTimer = 0x4D35, kNetTimer = 0x4D36;
constexpr UINT kPointerMs = 50, kRemoveRetryMs = 1000, kStackMs = 1000, kNetMs = 1000;
constexpr DWORD kSysMonMs = 1000, kSysMonWarmupMs = 250;
constexpr ULONGLONG kLeaveMs = 450;
constexpr DWORD kRadioEveryMs = 20000; // Bluetooth turned on or off elsewhere shows within this

std::vector<MenuBar*> g_menuBars; // all live menu bars (UI thread)
HWINEVENTHOOK g_foregroundHooks[2]{}; // shared foreground/move-size hooks across every menu bar

UINT AppBarNotice()
{
    static const UINT kNotice = RegisterWindowMessageW(L"Atrium.MenuBar.AppBar");
    return kNotice;
}

// Windows' taskbar and Start in light mode (Settings > Personalization > Colors), as the system style follows.
bool SystemUsesLight()
{
    DWORD v = 1, size = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr,
                 &v, &size);
    return v != 0;
}

D2D1_COLOR_F Rgba(uint32_t rgb, float a) { return D2D1::ColorF(rgb, a); }

bool AllowRaise(std::map<HWND, std::pair<int, ULONGLONG>>& raises, HWND target)
{
    if (target && (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0)
        return true;
    const ULONGLONG now = GetTickCount64();
    for (auto it = raises.begin(); it != raises.end();)
        it = (now - it->second.second > 10000 || !IsWindow(it->first)) ? raises.erase(it) : std::next(it);
    auto& count = raises.try_emplace(target, 0, now).first->second;
    return ++count.first <= 4;
}

} // namespace

MenuBar::MenuBar(HINSTANCE instance, std::wstring display, bool ownsSources)
    : surface_(instance, L"Atrium Menu Bar", false, 0),
      displayOverride_(std::move(display)),
      ownsSources_(ownsSources)
{
    g_menuBars.push_back(this);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.put()));
    surface_.SetGlassless(true);
    surface_.SetRadius(0);
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };

    // Non-activatable (WS_EX_NOACTIVATE), click-through tooltip for kept-app / multi-instance hover.
    tooltip_ = std::make_unique<Surface>(instance, L"Atrium MenuBar Tooltip", false, 6.f, false, true);
    tooltip_->SetGlassless(true);
    tooltip_->SetRadius(kTipRadius);
    tooltip_->paint = [this](Canvas& c) {
        const bool light = Look() == MenuBarStyle::Light;
        const D2D1_RECT_F bounds = D2D1::RectF(0, 0, hoverTipSize_.width, hoverTipSize_.height);
        const D2D1_COLOR_F bg = light ? Rgba(0xF6F6F6, 0.96f) : Rgba(0x282626, 0.96f);
        const D2D1_COLOR_F border = light ? Rgba(0x000000, 0.14f) : Rgba(0xFFFFFF, 0.18f);
        const D2D1_COLOR_F ink = light ? Rgba(0x000000, 0.88f) : Rgba(0xFFFFFF, 0.94f);
        c.halo = false;
        c.Fill(bounds, kTipRadius, bg);
        c.Stroke(bounds, kTipRadius, border, 1.f);
        c.Text(hoverTipText_, D2D1::RectF(kTipPadX, kTipPadY, bounds.right - kTipPadX, bounds.bottom - kTipPadY), kTipFontPx, ink, DWRITE_FONT_WEIGHT_NORMAL, 0,
               true);
    };
}

MenuBar::~MenuBar()
{
    on_ = false;
    std::erase(g_menuBars, this);
    SyncForegroundHooks();
    if (surface_.Hwnd() && GetCapture() == surface_.Hwnd())
        ReleaseCapture();
    HideHoverTip();
    tooltip_.reset();
    StopRadios();
    StopSysMon();
    net_.SetActive(false);
    weatherSource_.reset();
    appBar_.Release(surface_.Hwnd(), kRemoveRetryTimer, kRemoveRetryMs, true);
}

void MenuBar::SyncForegroundHooks()
{
    const bool anyOn = std::ranges::any_of(g_menuBars, [](const MenuBar* bar) { return bar->on_; });
    if (anyOn) {
        const DWORD evs[] = {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_MOVESIZEEND};
        for (int i = 0; i < 2; ++i)
            if (!g_foregroundHooks[i])
                g_foregroundHooks[i] =
                    SetWinEventHook(evs[i], evs[i], nullptr, &MenuBar::ForegroundEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        return;
    }
    for (HWINEVENTHOOK& h : g_foregroundHooks) {
        if (h) {
            UnhookWinEvent(h);
            h = nullptr;
        }
    }
}

bool MenuBar::SetDisplayOverride(std::wstring display)
{
    if (display == displayOverride_)
        return false;
    displayOverride_ = std::move(display);
    return true;
}

void MenuBar::Apply(bool on, MenuBarStyle style, const std::vector<std::wstring>& items, const std::vector<PinnedApp>& apps, bool monochrome)
{
    const bool iconsChanged = monochrome_ != monochrome;
    if (iconsChanged) {
        monochrome_ = monochrome;
        // Invalidate the slot contents, keeping app identities and the shell images already loaded.
        for (auto& cache : slotBitmapCache_)
            cache = {};
    }
    const bool appsChanged = apps != apps_;
    const bool changed = style != style_ || items != shownItems_ || appsChanged;
    style_ = style;
    if (style_ == MenuBarStyle::System)
        systemLight_ = SystemUsesLight();
    shownItems_ = items;
    if (appsChanged) {
        apps_ = apps;
        appIds_.clear();
        for (const PinnedApp& app : apps_)
            appIds_.push_back(appIdentity ? appIdentity(app) : std::pair<std::wstring, std::wstring>{});
        appIcons_.assign(apps_.size(), IconImage{});
        ++iconGen_;
        LoadAppIcons();
        SyncAppSlots();
    }
    if (on == on_) {
        if (!on_ && appBar_.Active())
            UpdateAppBar(false);
        if (on && changed) {
            UpdateSources();
            ApplyBackdrop();
        }
        if (on && (changed || iconsChanged)) {
            Layout();
            surface_.Invalidate();
        }
        return;
    }
    on_ = on;
    if (on) {
        // A full-screen app coming to the front: the bar steps aside (UpdateShown).
        SyncForegroundHooks();
        clock_ = Clock();
        UpdateSources();
        Place();
        ScheduleClockTimer();
        SetTimer(surface_.Hwnd(), kStackTimer, kStackMs, nullptr);
        Log(L"menubar: on (%s%s)", style_ == MenuBarStyle::System ? L"system, " : L"",
            Look() == MenuBarStyle::Dark        ? L"dark" :
            Look() == MenuBarStyle::Transparent ? L"transparent" :
                                                  L"light");
        return;
    }
    SyncForegroundHooks();
    KillTimer(surface_.Hwnd(), kClockTimer);
    KillTimer(surface_.Hwnd(), kStackTimer);
    KillTimer(surface_.Hwnd(), kPointerTimer);
    KillTimer(surface_.Hwnd(), kNetTimer);
    if (GetCapture() == surface_.Hwnd())
        ReleaseCapture();
    HideHoverTip();
    if (onTrayHover)
        onTrayHover(nullptr, {});
    steppedAside_ = revealed_ = false;
    edgeDwell_.Reset();
    leftAt_ = 0;
    hover_ = pressed_ = -1;
    tracking_ = false;
    raises_.clear();
    UpdateSources();
    UpdateAppBar(false);
    surface_.Hide(false);
    shown_ = false;
    Log(L"menubar: off");
}

// The forecast is fetched, and the radios read, only while the owning bar shows their entries.
void MenuBar::UpdateSources()
{
    if (!ownsSources_)
        return;
    const bool weather = on_ && Shows(L"weather");
    if (weather && !weatherSource_) {
        weatherSource_ = std::make_unique<WeatherSource>(surface_.Hwnd(), kMsgWeather);
        weatherSource_->SetLocation(weatherLocation_);
        weather_ = weatherSource_->Latest(); // the last one kept, until the first fetch
        if (onWeatherChanged)
            onWeatherChanged(weather_);
        weatherSource_->SetActive(true);
    } else if (!weather && weatherSource_) {
        weatherSource_.reset();
    }
    const bool radios = on_ && Shows(L"bluetooth");
    if (radios && !radioThread_.joinable()) {
        radioQuit_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        radioThread_ = std::thread([hwnd = surface_.Hwnd(), quit = radioQuit_] {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            do {
                const RadioState r = QueryRadios();
                PostMessageW(hwnd, kMsgRadio, r.btPresent, r.btOn);
            } while (WaitForSingleObject(quit, kRadioEveryMs) == WAIT_TIMEOUT);
            winrt::uninit_apartment();
        });
    } else if (!radios) {
        StopRadios();
    }
    const bool netspeed = on_ && Shows(L"netspeed");
    if (netspeed) {
        if (!net_.Active()) {
            net_.SetActive(true);
            net_.Sample();
            netSpeed_ = {net_.UpBps(), net_.DownBps(), net_.Linked()};
            if (onNetSpeedChanged)
                onNetSpeedChanged(netSpeed_);
            SetTimer(surface_.Hwnd(), kNetTimer, kNetMs, nullptr);
        }
    } else {
        KillTimer(surface_.Hwnd(), kNetTimer);
        if (net_.Active()) {
            net_.SetActive(false);
            netSpeed_ = {};
            if (onNetSpeedChanged)
                onNetSpeedChanged(netSpeed_);
        }
    }
    const bool sysmon = on_ && Shows(L"sysmon");
    if (sysmon && !sysmonThread_.joinable()) {
        sysMon_ = {};
        if (MEMORYSTATUSEX ms{sizeof(ms)}; GlobalMemoryStatusEx(&ms))
            sysMon_.ram = std::clamp(int(ms.dwMemoryLoad), 0, 100);
        if (onSysMonChanged)
            onSysMonChanged(sysMon_);
        sysmonQuit_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        sysmonThread_ = std::thread([hwnd = surface_.Hwnd(), quit = sysmonQuit_] {
            SystemMonitor mon;
            mon.Prime();
            DWORD waitMs = kSysMonWarmupMs;
            while (WaitForSingleObject(quit, waitMs) == WAIT_TIMEOUT) {
                const SystemUsage u = mon.Sample();
                PostMessageW(hwnd, kMsgSysMon, WPARAM((u.cpuPercent & 0xFF) | ((u.ramPercent & 0xFF) << 8)), LPARAM(u.gpuPercent));
                waitMs = kSysMonMs;
            }
        });
    } else if (!sysmon) {
        StopSysMon();
    }
}

// Read off the UI thread (the shell blocks), at the size the bar shows them on its display.
void MenuBar::LoadAppIcons()
{
    const HWND hwnd = surface_.Hwnd();
    if (apps_.empty() || !hwnd)
        return;
    struct IconJob {
        unsigned gen = 0;
        HWND hwnd = nullptr;
        int px = 16;
        std::vector<std::wstring> names;
    };
    auto job = std::make_unique<IconJob>();
    job->gen = iconGen_;
    job->hwnd = hwnd;
    job->px = std::max(96, int(std::lround(kAppH * scale_)));
    job->names.reserve(apps_.size());
    for (const PinnedApp& app : apps_)
        job->names.push_back(!app.path.empty() ? app.path : L"shell:AppsFolder\\" + app.aumid);
    auto cb = [](PTP_CALLBACK_INSTANCE, PVOID ctx) {
        std::unique_ptr<IconJob> req(static_cast<IconJob*>(ctx));
        if (!IsWindow(req->hwnd))
            return;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        auto icons = std::make_unique<std::vector<IconImage>>(req->names.size());
        for (size_t i = 0; i < req->names.size(); ++i) {
            if (!IsWindow(req->hwnd))
                break;
            LoadShellImage(req->names[i], req->px, (*icons)[i]);
        }
        if (SUCCEEDED(com))
            CoUninitialize();
        if (IsWindow(req->hwnd))
            PostOwned(req->hwnd, kMsgIcons, WPARAM(req->gen), std::move(icons));
    };
    if (TrySubmitThreadpoolCallback(cb, job.get(), nullptr)) {
        [[maybe_unused]] IconJob* raw = job.release();
    }
}

void MenuBar::StopRadios()
{
    if (!radioThread_.joinable())
        return;
    SetEvent(radioQuit_);
    radioThread_.join();
    CloseHandle(radioQuit_);
    radioQuit_ = nullptr;
}

void MenuBar::StopSysMon()
{
    if (!sysmonThread_.joinable())
        return;
    SetEvent(sysmonQuit_);
    sysmonThread_.join();
    CloseHandle(sysmonQuit_);
    sysmonQuit_ = nullptr;
}

void MenuBar::RefreshDisplays()
{
    if (on_)
        Place();
    else if (appBar_.Active())
        UpdateAppBar(false);
}

void MenuBar::OnTaskbarCreated()
{
    if (!on_) {
        if (appBar_.Active())
            UpdateAppBar(false);
        return;
    }
    appBar_.MarkNeedsReRegister();
    Place(true);
}

void MenuBar::WeatherChanged()
{
    if (weatherSource_)
        weather_ = weatherSource_->Latest();
    if (onWeatherChanged)
        onWeatherChanged(weather_);
    if (on_) {
        Layout();
        surface_.Invalidate();
    }
}

void MenuBar::SetWeatherLocation(const WeatherLocationOverride& location)
{
    if (location == weatherLocation_)
        return;
    weatherLocation_ = location;
    if (weatherSource_) {
        weatherSource_->SetLocation(weatherLocation_);
        weather_ = weatherSource_->Latest();
        if (onWeatherChanged)
            onWeatherChanged(weather_);
        if (on_) {
            Layout();
            surface_.Invalidate();
        }
    }
}

void MenuBar::ReloadLanguage()
{
    if (weatherSource_)
        weatherSource_->Refresh();
    if (!on_)
        return;
    clock_ = Clock();
    ScheduleClockTimer();
    Layout();
    surface_.Invalidate();
}

void CALLBACK MenuBar::ForegroundEvent(HWINEVENTHOOK, DWORD, HWND, LONG idObject, LONG, DWORD, DWORD)
{
    if (idObject != OBJID_WINDOW)
        return;
    const std::vector<MenuBar*> bars = g_menuBars;
    for (MenuBar* bar : bars) {
        if (std::ranges::find(g_menuBars, bar) != g_menuBars.end() && bar->on_) {
            bar->UpdateShown();
            bar->GuardStacking();
        }
    }
}

HMONITOR MenuBar::ResolveMonitor(MONITORINFO& mi) const
{
    auto valid = [&](HMONITOR m) {
        mi = {sizeof(mi)};
        return m && GetMonitorInfoW(m, &mi) && !IsRectEmpty(&mi.rcMonitor);
    };
    if (!displayOverride_.empty()) {
        const auto displays = ConnectedDisplays();
        const auto it = std::ranges::find_if(displays, [&](const DisplayInfo& d) { return d.id == displayOverride_; });
        if (it != displays.end() && valid(it->monitor))
            return it->monitor;
        if (!ownsSources_)
            return nullptr;
    }
    HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    return valid(primary) ? primary : nullptr;
}

void MenuBar::Place(bool reRegister)
{
    if (!on_)
        return;
    MONITORINFO mi{sizeof(mi)};
    HMONITOR monitor = ResolveMonitor(mi);
    if (!monitor) {
        monitor_ = nullptr;
        UpdateAppBar(false);
        surface_.Hide(false);
        shown_ = false;
        return;
    }
    const HMONITOR prevMonitor = monitor_;
    const float prevScale = scale_;
    monitor_ = monitor;
    scale_ = PopupScale(mi.rcMonitor);
    rect_ = RECT{mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.top + LONG(std::lround(kHeight * scale_))};
    if (scale_ != prevScale && !apps_.empty()) {
        for (auto& cache : slotBitmapCache_)
            cache = {};
        ++iconGen_;
        appIcons_.assign(apps_.size(), IconImage{});
        LoadAppIcons();
    }
    const bool monitorChanged = prevMonitor != nullptr && prevMonitor != monitor_;
    if (monitorChanged) {
        if (appBar_.Active())
            UpdateAppBar(false);
        steppedAside_ = revealed_ = false;
        edgeDwell_.Reset();
        leftAt_ = 0;
        KillTimer(surface_.Hwnd(), kPointerTimer);
    }
    UpdateAppBar(true, reRegister || monitorChanged);
    Layout();
    shown_ = false; // placed anew: UpdateShown shows it there
    UpdateShown();
}

namespace {

bool IsShellFullscreenCandidate(HWND root, HMONITOR monitor)
{
    if (!root || !monitor || !IsWindow(root) || !IsWindowVisible(root) || IsIconic(root) || IsCloakedWindow(root))
        return false;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(root, &pid) || pid == GetCurrentProcessId() || IsShellChromeWindow(root))
        return false;
    const LONG_PTR ex = GetWindowLongPtrW(root, GWL_EXSTYLE);
    if (IsClickThroughLayered(ex))
        return false;
    if (!(ex & WS_EX_APPWINDOW) && (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)))
        return false;
    RECT r{};
    return MonitorFromWindow(root, MONITOR_DEFAULTTONULL) == monitor && GetWindowRect(root, &r) && CoversMonitor(root, r);
}

} // namespace

void MenuBar::UpdateFullscreenStepping()
{
    if (!on_ || !monitor_) {
        steppedAside_ = revealed_ = false;
        shellFullscreenHwnd_ = nullptr;
        edgeDwell_.Reset();
        leftAt_ = 0;
        KillTimer(surface_.Hwnd(), kPointerTimer);
        return;
    }
    if (shellFullscreenHwnd_) {
        HWND fg = GetForegroundWindow();
        HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
        if (root != shellFullscreenHwnd_ || !IsShellFullscreenCandidate(shellFullscreenHwnd_, monitor_))
            shellFullscreenHwnd_ = nullptr;
    }
    const bool fs = FullScreenInFront(monitor_) || shellFullscreenHwnd_ != nullptr;
    if (fs != steppedAside_) {
        steppedAside_ = fs;
        if (steppedAside_) {
            SetTimer(surface_.Hwnd(), kPointerTimer, kPointerMs, nullptr);
        } else {
            KillTimer(surface_.Hwnd(), kPointerTimer);
            revealed_ = false;
            edgeDwell_.Reset();
            leftAt_ = 0;
        }
    }
    if (steppedAside_ && revealed_ && BlocksEdgeReveal(monitor_)) {
        revealed_ = false;
        leftAt_ = 0;
    }
}

void MenuBar::ShowOrRaiseSurface(HWND hwnd, bool wasVisible, bool osVisible)
{
    const CoverScan scan = ScanCoverAbove(!wasVisible || !osVisible);
    if (wasVisible && osVisible) {
        surface_.Move(rect_, true);
        if ((revealed_ || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) && !scan.protectedAbove)
            surface_.RaiseTopmost();
        return;
    }
    if (wasVisible && !osVisible)
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    if (scan.lowestProtected)
        SetWindowPos(hwnd, scan.lowestProtected, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    if (wasVisible) {
        surface_.Move(rect_, scan.protectedAbove);
        if (!scan.protectedAbove)
            surface_.RaiseTopmost();
    } else {
        surface_.Show(rect_, false, POINT{(rect_.left + rect_.right) / 2, rect_.top}, false, !scan.protectedAbove);
    }
}

void MenuBar::UpdateShown()
{
    UpdateFullscreenStepping();
    const bool want = on_ && monitor_ && (!steppedAside_ || revealed_);
    const HWND hwnd = surface_.Hwnd();
    const bool osVisible = hwnd && IsWindowVisible(hwnd) && !IsIconic(hwnd);
    if (want == shown_ && want == surface_.Visible() && (!want || osVisible))
        return;
    shown_ = want;
    if (!want) {
        if (hwnd && GetCapture() == hwnd)
            ReleaseCapture();
        HideHoverTip();
        if (onTrayHover)
            onTrayHover(nullptr, {});
        hover_ = pressed_ = -1;
        tracking_ = false;
        surface_.Hide(false);
        HWND fg = GetForegroundWindow();
        HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
        wchar_t cls[64] = {};
        if (root)
            GetClassNameW(root, cls, 64);
        Log(L"menubar: steps aside (a full-screen app; shell=%p fg=%p cls=%s)", shellFullscreenHwnd_, root, cls);
        return;
    }
    ShowOrRaiseSurface(hwnd, surface_.Visible(), osVisible);
    ApplyBackdrop();
    surface_.Invalidate();
}

void MenuBar::WatchPointer()
{
    if (!on_ || !monitor_ || !steppedAside_) {
        edgeDwell_.Reset();
        KillTimer(surface_.Hwnd(), kPointerTimer);
        return;
    }
    POINT p{};
    if (!GetCursorPos(&p))
        return;
    const int summonPx = EdgeSummonThicknessPx(RemoteVisible(), scale_);
    const ULONGLONG now = GetTickCount64();
    if (!revealed_) {
        MONITORINFO mi{sizeof(mi)};
        const bool inZone = GetMonitorInfoW(monitor_, &mi) && p.x >= mi.rcMonitor.left && p.x < mi.rcMonitor.right && p.y >= mi.rcMonitor.top &&
                            p.y < mi.rcMonitor.top + summonPx;
        if (!inZone) {
            edgeDwell_.Reset();
            return;
        }
        bool requireDwell = false;
        if (!AllowsMouseEdgeSummon(monitor_, &requireDwell)) {
            edgeDwell_.Reset();
            return;
        }
        const EdgeSummonVerdict verdict = requireDwell ? EdgeSummonVerdict::Dwell : EdgeSummonVerdict::Immediate;
        if (!EdgeDwellSatisfied(verdict, edgeDwell_, now))
            return;
        edgeDwell_.Reset();
        revealed_ = true;
        leftAt_ = 0;
        UpdateShown();
        return;
    }
    edgeDwell_.Reset();
    if (BlocksEdgeReveal(monitor_)) {
        revealed_ = false;
        leftAt_ = 0;
        UpdateShown();
        return;
    }
    RECT zone = rect_;
    zone.bottom += LONG(std::lround(8.f * scale_));
    if (PtInRect(&zone, p) || (keepShown && keepShown())) {
        leftAt_ = 0;
        return;
    }
    if (!leftAt_)
        leftAt_ = now;
    else if (now - leftAt_ >= kLeaveMs) {
        revealed_ = false;
        leftAt_ = 0;
        UpdateShown();
    }
}

MenuBar::CoverScan MenuBar::ScanCoverAbove(bool scanAll) const
{
    CoverScan scan;
    if (!monitor_ || GameInFront(monitor_)) {
        scan.protectedAbove = monitor_ != nullptr;
        return scan;
    }
    const DWORD selfPid = GetCurrentProcessId();
    const HWND fg = GetForegroundWindow();
    const HWND selfHwnd = surface_.Hwnd();
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (!scanAll && w == selfHwnd)
            break;
        if (w == selfHwnd || !IsWindowVisible(w) || IsIconic(w))
            continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == selfPid || IsCloakedWindow(w))
            continue;
        const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (IsClickThroughLayered(ex))
            continue;
        wchar_t cls[96] = {};
        GetClassNameW(w, cls, 96);
        // #370-3a: Progman/WorkerW (e.g. raised during Show Desktop Win+D) never cover MenuBar as
        // protected overlays; MenuBar must raise above the desktop.
        if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) {
            if (!scanAll && !scan.cover)
                scan.cover = w;
            continue;
        }
        if (scanAll && !(ex & WS_EX_TOPMOST))
            continue;
        RECT r{}, overlap{};
        if (!GetWindowRect(w, &r) || !IntersectRect(&overlap, &r, &rect_))
            continue;
        const bool coversMon = CoversMonitor(w, r);
        const LONG_PTR style = GetWindowLongPtrW(w, GWL_STYLE);
        const bool allowlistedTopmost = revealed_ && (ex & WS_EX_TOPMOST) && coversMon && IsEdgeSummonAllowlistedWindow(w);
        const bool fgFullscreen = !revealed_ && fg && (w == fg || GetWindow(w, GW_OWNER) == fg) && coversMon && !IsShellChromeWindow(w);
        const bool isProtected = ((ex & WS_EX_TOPMOST) && coversMon && !allowlistedTopmost) || fgFullscreen || IsGameWindow(w) ||
                                 IsRemoteDesktopConnectionBarClass(cls) ||
                                 ShouldIgnoreTopmostOverlayWindow(cls, style, ex, fg && w == fg, fg && GetWindow(w, GW_OWNER) == fg, coversMon);
        if (isProtected) {
            scan.protectedAbove = true;
            scan.lowestProtected = w;
        } else if (!scan.cover) {
            scan.cover = w;
        }
    }
    return scan;
}

void MenuBar::GuardStacking()
{
    if (!on_ || !shown_ || !surface_.Visible() || !monitor_)
        return;
    const HWND hwnd = surface_.Hwnd();
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    const CoverScan scan = ScanCoverAbove(false);
    const bool lostTopmost = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0;
    if (!scan.protectedAbove && (scan.cover || lostTopmost)) {
        if (!scan.cover || AllowRaise(raises_, scan.cover))
            surface_.RaiseTopmost();
    }
}

void MenuBar::ReleaseAppBar()
{
    on_ = false;
    if (HWND hwnd = surface_.Hwnd())
        KillTimer(hwnd, kStackTimer);
    if (appBar_.Active())
        appBar_.Release(surface_.Hwnd(), kRemoveRetryTimer, kRemoveRetryMs, true);
}

// The strip at the top of the screen is the bar's: maximized windows end below it.
void MenuBar::UpdateAppBar(bool on, bool reRegister)
{
    const HWND hwnd = surface_.Hwnd();
    if (!hwnd)
        return;
    if (!on) {
        appBar_.Release(hwnd, kRemoveRetryTimer, kRemoveRetryMs);
        return;
    }
    if (!on_)
        return;
    const AppBarReserveResult res =
        appBar_.Reserve(hwnd, AppBarNotice(), kRemoveRetryTimer, monitor_, BarEdge::Top, rect_, int(rect_.bottom - rect_.top), reRegister);
    if (res.ok && !res.exact) {
        const RECT granted = appBar_.Rect();
        Log(L"menubar: app bar granted (%ld,%ld,%ld,%ld), wanted (%ld,%ld,%ld,%ld)", granted.left, granted.top, granted.right, granted.bottom, rect_.left,
            rect_.top, rect_.right, rect_.bottom);
    }
}

void MenuBar::ScheduleClockTimer()
{
    if (!on_ || !surface_.Hwnd())
        return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const UINT elapsedMs = UINT(st.wSecond) * 1000U + UINT(st.wMilliseconds);
    const UINT delayMs = std::clamp<UINT>(elapsedMs < 60000U ? (60000U - elapsedMs + 50U) : 60050U, 250U, 60100U);
    SetTimer(surface_.Hwnd(), kClockTimer, delayMs, nullptr);
}

bool MenuBar::HandleAppBarNotice(WPARAM w, LPARAM l)
{
    if (w == ABN_POSCHANGED) {
        if (!on_) {
            // Explorer sending ABN_POSCHANGED means it still holds surface_.Hwnd().
            appBar_.ArmRemove();
            UpdateAppBar(false);
        } else {
            appBar_.InvalidatePos();
            Place();
            GuardStacking();
        }
    } else if (w == ABN_FULLSCREENAPP) {
        if (l != 0 && monitor_) {
            HWND fg = GetForegroundWindow();
            HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
            shellFullscreenHwnd_ = IsShellFullscreenCandidate(root, monitor_) ? root : nullptr;
        } else {
            shellFullscreenHwnd_ = nullptr;
        }
        UpdateShown();
    }
    return true;
}

bool MenuBar::HandleStateMessage(UINT m, WPARAM w, LPARAM l)
{
    if (m == kMsgWeather) {
        WeatherChanged();
        return true;
    }
    if (m == kMsgIcons) {
        auto icons = TakePosted<std::vector<IconImage>>(l);
        if (icons && w == iconGen_ && icons->size() == apps_.size()) {
            appIcons_ = std::move(*icons);
            if (on_) {
                Layout();
                surface_.Invalidate();
            }
        }
        return true;
    }
    if (m == kMsgRadio && (btPresent_ != (w != 0) || btOn_ != (l != 0))) {
        btPresent_ = w != 0, btOn_ = l != 0;
        if (onRadioChanged)
            onRadioChanged(btPresent_, btOn_);
        if (on_) {
            Layout();
            surface_.Invalidate();
        }
    }
    if (m == kMsgSysMon) {
        const MenuBarSysMon next{int(w & 0xFF), int(l), int((w >> 8) & 0xFF)};
        if (next != sysMon_) {
            const bool gpuVisChanged = (next.gpu >= 0) != (sysMon_.gpu >= 0);
            sysMon_ = next;
            if (onSysMonChanged)
                onSysMonChanged(sysMon_);
            if (on_) {
                if (gpuVisChanged)
                    Layout();
                surface_.Invalidate();
            }
        }
        return true;
    }
    return m == kMsgRadio;
}

bool MenuBar::Message(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    if (m == AppBarNotice() && AppBarNotice())
        return HandleAppBarNotice(w, l);
    if (m == WM_SYSCOMMAND && (w & 0xFFF0) == SC_MINIMIZE) {
        result = 0;
        return true;
    }
    // Windows' light or dark mode changed: the system style turns with it.
    if (m == WM_SETTINGCHANGE && style_ == MenuBarStyle::System && l && wcscmp(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet") == 0) {
        if (const bool light = SystemUsesLight(); light != systemLight_) {
            systemLight_ = light;
            if (on_)
                ApplyBackdrop(), surface_.Invalidate();
        }
        return false;
    }
    if (m == WM_TIMECHANGE) {
        if (on_) {
            clock_ = Clock();
            ScheduleClockTimer();
            Layout();
            surface_.Invalidate();
        }
        return false;
    }
    if (m == kMsgWeather || m == kMsgIcons || m == kMsgRadio || m == kMsgSysMon)
        return HandleStateMessage(m, w, l);
    switch (m) {
    case WM_TIMER: return TimerMessage(w);
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        RefreshDisplays(); // off, it holds no room: a display change at logon must not reserve one
        result = 0;
        return true;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(l) != surface_.Hwnd() && pressed_ >= 0) {
            pressed_ = -1;
            surface_.Invalidate();
        }
        return true;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP: return MouseMessage(m, POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)});
    default: return false;
    }
}

bool MenuBar::TimerMessage(WPARAM w)
{
    if (w == kClockTimer) {
        if (!on_)
            return true;
        if (std::wstring now = Clock(); now != clock_) {
            clock_ = std::move(now);
            Layout();
            surface_.Invalidate();
        }
        ScheduleClockTimer();
        return true;
    }
    if (w == kStackTimer) {
        if (!on_)
            return true;
        if (monitor_ && appBar_.NeedsRefresh())
            UpdateAppBar(true, true);
        UpdateShown();
        GuardStacking();
        return true;
    }
    if (w == kPointerTimer) {
        if (on_)
            WatchPointer();
        return true;
    }
    if (w == kTipTimer) {
        KillTimer(surface_.Hwnd(), kTipTimer);
        ShowHoverTip();
        return true;
    }
    if (w == kNetTimer) {
        if (!on_ || !ownsSources_ || !Shows(L"netspeed")) {
            KillTimer(surface_.Hwnd(), kNetTimer);
            return true;
        }
        net_.Sample();
        const MenuBarNetSpeed next{net_.UpBps(), net_.DownBps(), net_.Linked()};
        if (next != netSpeed_) {
            netSpeed_ = next;
            if (onNetSpeedChanged)
                onNetSpeedChanged(netSpeed_);
            surface_.Invalidate();
        }
        if (onNetSampled)
            onNetSampled();
        return true;
    }
    if (w == kRemoveRetryTimer) {
        if (!on_ && appBar_.Active())
            UpdateAppBar(false);
        else
            KillTimer(surface_.Hwnd(), kRemoveRetryTimer);
        return true;
    }
    return false;
}

bool MenuBar::MouseMessage(UINT m, POINT pt)
{
    switch (m) {
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
            tracking_ = TrackMouseEvent(&tme) != FALSE;
        }
        if (const int i = ItemAt(pt); i != hover_) {
            hover_ = i;
            surface_.Invalidate();
            ArmHoverTip();
            if (onTrayHover) {
                if (i >= 0 && items_[size_t(i)].key.starts_with(L"#app:")) {
                    const size_t slot = std::stoul(items_[size_t(i)].key.substr(5));
                    if (const auto tray = TrayForSlot(slot))
                        onTrayHover(tray.get(), EntryRect(items_[size_t(i)].key));
                    else
                        onTrayHover(nullptr, {});
                } else {
                    onTrayHover(nullptr, {});
                }
            }
        }
        return true;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        HideHoverTip();
        if (onTrayHover)
            onTrayHover(nullptr, {});
        if (pressed_ >= 0 || hover_ >= 0)
            pressed_ = hover_ = -1, surface_.Invalidate();
        return true;
    case WM_LBUTTONDOWN: {
        HideHoverTip();
        const int i = ItemAt(pt);
        if (i >= 0) {
            pressed_ = i;
            SetCapture(surface_.Hwnd());
            surface_.Invalidate();
        }
        return true;
    }
    case WM_LBUTTONUP: {
        const int i = ItemAt(pt);
        const bool same = i >= 0 && i == pressed_;
        pressed_ = -1;
        if (GetCapture() == surface_.Hwnd())
            ReleaseCapture();
        surface_.Invalidate();
        if (same)
            Press(i);
        return true;
    }
    case WM_RBUTTONDOWN: HideHoverTip(); return true;
    case WM_RBUTTONUP: { // a kept app's tray icon: its own menu, as in the tray
        const int i = ItemAt(pt);
        if (i >= 0 && items_[size_t(i)].key.starts_with(L"#app:"))
            if (const auto tray = TrayForSlot(std::stoul(items_[size_t(i)].key.substr(5))); tray && onTrayClick)
                onTrayClick(*tray, EntryRect(items_[size_t(i)].key), true);
        return true;
    }
    default: return false;
    }
}

} // namespace atrium
