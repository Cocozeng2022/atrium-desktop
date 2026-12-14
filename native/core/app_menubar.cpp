#include "app_runtime.h"

#include "app_launch.h"
#include "extras_host.h"
#include "localization.h"
#include "log.h"
#include "settings_server.h"
#include "shell/app_catalog.h"
#include "shell/messengers.h"
#include "shell/shell_launch.h"
#include "shell/task_model.h"
#include "shell/tray_model.h"
#include "ui/calendar_panel.h"
#include "ui/control_center.h"
#include "ui/glass_menu.h"
#include "ui/desktop_widgets.h"
#include "ui/menu_bar.h"
#include "ui/notifications.h"
#include "ui/tray_panel.h"
#include "utf8_util.h"
#include "win32_path.h"

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace atrium {

namespace {

// A click on an entry while its panel is open closes it; the press that closed it must not open it again on the same bar.
template<class Panel, class OpenFn> void TogglePanel(Panel& panel, MenuBar& bar, OpenFn open)
{
    const bool sameBar = g_app.activeMenuBar == &bar;
    if (panel.Visible()) {
        panel.Close();
        if (sameBar)
            return;
    } else if (sameBar && GetTickCount64() - panel.LastClosed() < 400) {
        return;
    }
    g_app.activeMenuBar = &bar;
    open();
    g_app.notes->PanelsChanged();
}

// What Stage Manager's list keeps for an app (stage_excluded.h): its program's file name, else its
// package's prefix (the AUMID's family, up to its '_'), else its AUMID.
std::wstring StageEntryFor(const CatalogApp& app)
{
    if (const std::wstring target = LowerAppKey(app.target); target.ends_with(L".exe"))
        return target.substr(target.find_last_of(L"\\/") + 1);
    std::wstring aumid = LowerAppKey(app.aumid);
    if (const size_t under = aumid.find(L'_'); under != std::wstring::npos && aumid.find(L'!') != std::wstring::npos)
        return aumid.substr(0, under + 1);
    return aumid;
}

std::wstring FileNameFolded(std::wstring_view path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return FoldCase(std::wstring(slash == std::wstring_view::npos ? path : path.substr(slash + 1)));
}

bool SameInstallFolderMatch(std::wstring_view x, std::wstring_view y)
{
    if (x.empty() || y.empty() || FoldCase(std::wstring(x)) != FoldCase(std::wstring(y)))
        return false;
    const std::wstring leaf = FileNameFolded(x);
    if (leaf.empty() || leaf == L"program files" || leaf == L"program files (x86)" || leaf == L"windows" || leaf == L"users" || leaf == L"local" ||
        leaf == L"roaming")
        return false;
    return x.find_first_of(L"\\/") != std::wstring_view::npos;
}

bool SameInstallTreeExe(std::wstring_view a, std::wstring_view b)
{
    if (a.find_first_of(L"\\/") == std::wstring_view::npos || b.find_first_of(L"\\/") == std::wstring_view::npos)
        return false;
    const std::wstring nameA = FileNameFolded(a), nameB = FileNameFolded(b);
    if (nameA.empty() || nameA != nameB)
        return false;
    auto parentDir = [](std::wstring_view p) {
        const size_t s = p.find_last_of(L"\\/");
        return s == std::wstring_view::npos ? std::wstring_view{} : p.substr(0, s);
    };
    const std::wstring_view dirA = parentDir(a), dirB = parentDir(b);
    const std::wstring_view gpA = parentDir(dirA), gpB = parentDir(dirB);
    return SameInstallFolderMatch(dirA, gpB) || SameInstallFolderMatch(gpA, dirB) || SameInstallFolderMatch(gpA, gpB);
}

bool KeptAppExeMatches(const TrayIcon& icon, const std::wstring& exe)
{
    if (exe.empty())
        return false;
    if (tray_detail::IconMatchesTrustedExe(icon, exe))
        return true;
    return icon.trustedIdentity && !icon.exe.empty() && SameInstallTreeExe(icon.exe, exe);
}

// A kept app of the menu bar: to its windows as the bar's icon would (TaskModel's key for it), else started.
void OpenKeptApp(const PinnedApp& app)
{
    const detail::TaskPin pin = detail::ResolveTaskPin(app);
    const std::wstring_view baseKey = StripTaskKeyPid(pin.key);
    for (const TaskItem& t : g_app.tasks->Snapshot())
        if ((t.key == pin.key || StripTaskKeyPid(t.key) == baseKey) && !t.windows.empty()) {
            g_app.tasks->Activate(t.key);
            return;
        }
    // A chat app running in the tray whose icon was not reached: started again, it would open another
    // account's login window (#406), as the dock's pin knows.
    if (!pin.exe.empty() && MessengerOfProgram(pin.exe) != Messenger::None && detail::ProcessRuns(pin.exe)) {
        if (!g_app.tray || !g_app.tray->OpenExisting(pin.exe))
            Log(L"menubar: %s runs, its tray icon not reached: not started again", FileNameFolded(pin.exe).c_str());
        return;
    }
    LaunchRequest req;
    if (!app.path.empty()) {
        req.target = app.path;
        req.parameters = app.args;
        req.kind = LowerAppKey(app.path).ends_with(L".lnk") ? LaunchTargetKind::Shortcut : LaunchTargetKind::Executable;
    } else {
        req.target = app.aumid;
        req.kind = LaunchTargetKind::AppUserModelId;
    }
    req.preferExplorerShell = !req.target.empty() && (req.kind != LaunchTargetKind::AppUserModelId || req.parameters.empty());
    ShellLaunchAsync(std::move(req));
}

// A kept app as the tray knows its icons: its program, else its package's family (the AUMID's part before '!').
std::pair<std::wstring, std::wstring> KeptAppIdentity(const PinnedApp& app)
{
    std::wstring family = FoldCase(app.aumid.substr(0, app.aumid.find(L'!')));
    if (family.find(L'_') == std::wstring::npos)
        family.clear(); // not a package's
    return {FoldCase(detail::ResolveTaskPin(app).exe), std::move(family)};
}

std::vector<std::shared_ptr<const TrayIcon>> KeptAppTrayIcons(const std::wstring& exe, const std::wstring& family)
{
    std::vector<std::shared_ptr<const TrayIcon>> out;
    if (!g_app.tray || (exe.empty() && family.empty()))
        return out;
    for (const TrayIcon& icon : g_app.tray->Icons()) {
        const bool mine = KeptAppExeMatches(icon, exe) || (!family.empty() && icon.packageFamily == family);
        if (mine)
            out.push_back(std::make_shared<const TrayIcon>(icon));
    }
    return out;
}

// Its tray icon, as the tray would open it (TrayModel::OpenExisting): one waiting for attention first.
std::shared_ptr<const TrayIcon> KeptAppTrayIcon(const std::wstring& exe, const std::wstring& family)
{
    const auto icons = KeptAppTrayIcons(exe, family);
    std::shared_ptr<const TrayIcon> chosen;
    for (const auto& icon : icons)
        if (!chosen || (!chosen->flashing && icon->flashing))
            chosen = icon;
    return chosen;
}

} // namespace

void ToggleIme()
{
    if (g_app.imeWatcher)
        g_app.imeWatcher->Toggle();
}

void PickAppsForSettings(uint64_t id, PickPurpose purpose)
{
    namespace json = winrt::Windows::Data::Json;
    const wchar_t* title = purpose == PickPurpose::Stage ? Tr(L"Choose apps Stage Manager leaves alone") :
                           purpose == PickPurpose::Dock  ? Tr(L"Choose apps for the taskbar") :
                                                           Tr(L"Choose apps for the menu bar");
    g_app.extras->PickApps(title, {}, [id](const std::optional<std::vector<CatalogApp>>& picked) {
        json::JsonObject r;
        r.SetNamedValue(L"op", json::JsonValue::CreateStringValue(picked ? L"ok" : L"cancelled"));
        json::JsonArray apps;
        for (const CatalogApp& app : picked.value_or(std::vector<CatalogApp>{})) {
            const PinnedApp pin = AppCatalog::PinFor(app);
            json::JsonObject a;
            a.SetNamedValue(L"name", json::JsonValue::CreateStringValue(pin.name));
            a.SetNamedValue(L"path", json::JsonValue::CreateStringValue(pin.path));
            a.SetNamedValue(L"args", json::JsonValue::CreateStringValue(pin.args));
            a.SetNamedValue(L"aumid", json::JsonValue::CreateStringValue(pin.aumid));
            a.SetNamedValue(L"exe", json::JsonValue::CreateStringValue(app.target));
            a.SetNamedValue(L"stageEntry", json::JsonValue::CreateStringValue(StageEntryFor(app)));
            apps.Append(a);
        }
        r.SetNamedValue(L"apps", apps);
        if (g_app.server)
            g_app.server->FinishPick(id, WideToUtf8(std::wstring(r.Stringify())));
    });
}

// The menu bar (ui/menu_bar.h) wired to the host: Atrium opens the settings, and the entries open the
// same panels as the bar's, below the clicked bar.
void ConfigureMenuBar(MenuBar& bar)
{
    auto control = [&bar](ControlCenter::Panel panel) {
        return [&bar, panel](RECT anchor, RECT strip) { TogglePanel(*g_app.control, bar, [&] { g_app.control->Open(anchor, strip, panel); }); };
    };
    bar.onControl = control(ControlCenter::Panel::All);
    bar.onWifi = control(ControlCenter::Panel::Wifi);
    bar.onBluetooth = control(ControlCenter::Panel::Bluetooth);
    bar.onClock = [&bar](RECT anchor, RECT strip) { TogglePanel(*g_app.calendar, bar, [&] { g_app.calendar->Open(anchor, strip); }); };
    // The bar's tray and now-playing entries: the same panel and card, below the clicked menu bar.
    bar.onTray = [&bar](RECT anchor, RECT strip) {
        if (g_app.trayPanel)
            TogglePanel(*g_app.trayPanel, bar, [&] { g_app.trayPanel->Open(anchor, strip, GetForegroundWindow()); });
    };
    bar.onNowPlaying = [&bar](RECT anchor, RECT strip) {
        g_app.activeMenuBar = &bar;
        if (g_app.extras)
            g_app.extras->ToggleNowPlaying(anchor, strip);
    };
    bar.onAtrium = [] {
        if (g_app.widgets)
            g_app.widgets->ClearAddTarget();
        OpenSettings();
    }; // as macOS's apple menu opens the system's settings
    bar.onApp = OpenKeptApp;
    bar.appIdentity = KeptAppIdentity;
    bar.trayIconFor = KeptAppTrayIcon;
    bar.trayIconsFor = KeptAppTrayIcons;
    bar.trayAttention = [](const TrayIcon& icon) { return g_app.trayPanel && g_app.trayPanel->HasAttention(icon); };
    bar.onTrayClick = [](const TrayIcon& icon, RECT cell, bool right) {
        if (g_app.trayPanel)
            g_app.trayPanel->ActivateIcon(icon, cell, right);
    };
    bar.onTrayHover = [](const TrayIcon* icon, RECT cell) {
        if (g_app.tray)
            g_app.tray->Hover(icon, cell);
    };
    bar.onSettings = [] { // Windows' Settings
        LaunchRequest req;
        req.target = L"ms-settings:";
        req.kind = LaunchTargetKind::Uri;
        ShellLaunchAsync(std::move(req));
    };
    // The weather's own page (the centre's glass), which opens Windows' Weather (MSN Weather) at its foot.
    bar.onWeather = [&bar](RECT anchor, RECT strip) {
        g_app.control->SetWeather(bar.CurrentWeather());
        TogglePanel(*g_app.control, bar, [&] { g_app.control->Open(anchor, strip, ControlCenter::Panel::Weather); });
    };
    bar.onNetSpeed = [&bar](RECT anchor, RECT strip) {
        if (g_app.menuBar)
            g_app.control->SetNetwork(g_app.menuBar->CurrentNetwork());
        TogglePanel(*g_app.control, bar, [&] { g_app.control->Open(anchor, strip, ControlCenter::Panel::Network); });
    };
    if (bar.OwnsSources()) {
        bar.onWeatherChanged = [](const Weather& weather) {
            g_app.control->SetWeather(weather);
            for (const auto& secondary : g_app.secondaryMenuBars)
                secondary->SetWeather(weather);
        };
        bar.onRadioChanged = [](bool btPresent, bool btOn) {
            for (const auto& secondary : g_app.secondaryMenuBars)
                secondary->SetRadio(btPresent, btOn);
        };
        bar.onNetSpeedChanged = [](const MenuBarNetSpeed& speed) {
            for (const auto& secondary : g_app.secondaryMenuBars)
                secondary->SetNetSpeed(speed);
        };
        bar.onNetSampled = [] {
            if (g_app.control && g_app.control->Visible() && g_app.menuBar)
                g_app.control->SetNetwork(g_app.menuBar->CurrentNetwork());
        };
        bar.onSysMonChanged = [](const MenuBarSysMon& usage) {
            for (const auto& secondary : g_app.secondaryMenuBars)
                secondary->SetSysMon(usage);
        };
    }
    bar.onSpotlight = [&bar] {
        g_app.activeMenuBar = &bar;
        if (g_app.extras)
            g_app.extras->ToggleSpotlight();
    };
    bar.onFiles = [] { // File Explorer, a new window
        LaunchRequest req;
        req.target = L"explorer.exe";
        req.kind = LaunchTargetKind::Executable;
        ShellLaunchAsync(std::move(req));
    };
    bar.onIme = ToggleIme;
    bar.keepShown = [&bar] {
        return g_app.activeMenuBar == &bar && (g_app.control->Visible() || g_app.calendar->Visible() ||
                                               (g_app.trayPanel && (g_app.trayPanel->Visible() || g_app.trayPanel->MenuSessionActive())) ||
                                               g_app.menu->Visible() || (g_app.extras && g_app.extras->AnyPopupVisible()));
    };
}

void InitializeMenuBar(HINSTANCE instance)
{
    g_app.menuBar = std::make_unique<MenuBar>(instance, std::wstring{}, true);
    ConfigureMenuBar(*g_app.menuBar);
    if (g_app.extras)
        g_app.extras->SetMenuMusic(
            [](const std::shared_ptr<MusicFeed>& feed, bool shown, const std::wstring& tip) {
                g_app.menuMusicFeed = feed;
                g_app.menuMusicShown = shown;
                g_app.menuMusicTip = tip;
                ForMenuBars([&](MenuBar& bar) { bar.SetMusic(feed, shown, tip); });
            },
            [] { ForMenuBars([](MenuBar& bar) { bar.WakeMusic(); }); });
    g_app.menuBar->SetStatus(g_app.lastStatus);
}

void SyncMenuBars(const Settings& settings, bool refresh)
{
    if (!g_app.menuBar)
        return;
    const std::vector<std::wstring> targets = ResolveMenuBarDisplays(settings.menuBar, CachedDisplays(), settings.dockDisplayMode, settings.dockDisplay);
    const MenuBarStyle style = ParseMenuBarStyle(settings.menuBarStyle);
    const bool on = settings.menuBar && !targets.empty();

    WeatherLocationOverride weatherLoc;
    weatherLoc.manual = settings.widgetLocationMode == L"manual";
    weatherLoc.country = settings.widgetLocationCountry;
    weatherLoc.region = settings.widgetLocationRegion;
    weatherLoc.city = settings.widgetLocationCity;
    double lat = 0, lon = 0;
    if (ParseWeatherCoords(settings.widgetLocationCoords, lat, lon)) {
        weatherLoc.lat = lat;
        weatherLoc.lon = lon;
    }

    auto wantSecondary = [&](const std::wstring& id) {
        return targets.size() > 1 && std::ranges::find(targets.begin() + 1, targets.end(), id) != targets.end();
    };
    bool closeActive = false;
    std::vector<std::unique_ptr<MenuBar>> retired;
    std::erase_if(g_app.secondaryMenuBars, [&](auto& bar) {
        if (on && wantSecondary(bar->DisplayOverride()))
            return false;
        if (g_app.activeMenuBar == bar.get())
            g_app.activeMenuBar = nullptr, closeActive = true;
        retired.push_back(std::move(bar));
        return true;
    });
    for (const auto& bar : retired)
        bar->Apply(false, style, settings.menuBarItems, settings.menuBarApps, settings.menuBarMonochrome);
    retired.clear();
    if (closeActive)
        CloseBarPopups();

    // Update the primary owner before creating new secondaries so a display handoff never overlaps AppBars.
    const bool primaryChanged = !targets.empty() && g_app.menuBar->SetDisplayOverride(targets.front());
    g_app.menuBar->SetWeatherLocation(weatherLoc);
    if (refresh || primaryChanged)
        g_app.menuBar->RefreshDisplays();
    auto items = settings.menuBarItems;
    if (!settings.spotlight)
        std::erase(items, L"spotlight");
    g_app.menuBar->Apply(on, style, items, settings.menuBarApps, settings.menuBarMonochrome);
    if (!on && g_app.activeMenuBar == g_app.menuBar.get())
        g_app.activeMenuBar = nullptr;

    if (on && targets.size() > 1) {
        const std::wstring imeGlyph =
            (MenuBarShowsIme(settings.menuBar, settings.menuBarItems) && !g_app.imeWatch.State().Empty()) ? ImeGlyph(g_app.imeWatch.State()) : std::wstring{};
        for (size_t i = 1; i < targets.size(); ++i) {
            const std::wstring& id = targets[i];
            if (std::ranges::any_of(g_app.secondaryMenuBars, [&](const auto& bar) { return bar->DisplayOverride() == id; }))
                continue;
            auto bar = std::make_unique<MenuBar>(g_app.instance, id, false);
            ConfigureMenuBar(*bar);
            bar->SetStatus(g_app.lastStatus);
            bar->SetIme(imeGlyph);
            bar->SetWeather(g_app.menuBar->CurrentWeather());
            bar->SetRadio(g_app.menuBar->BtPresent(), g_app.menuBar->BtOn());
            bar->SetNetSpeed(g_app.menuBar->CurrentNetSpeed());
            bar->SetSysMon(g_app.menuBar->CurrentSysMon());
            if (g_app.menuMusicFeed)
                bar->SetMusic(g_app.menuMusicFeed, g_app.menuMusicShown, g_app.menuMusicTip);
            g_app.secondaryMenuBars.push_back(std::move(bar));
        }
    }
    for (const auto& bar : g_app.secondaryMenuBars) {
        bar->SetWeatherLocation(weatherLoc);
        if (refresh)
            bar->RefreshDisplays();
        bar->Apply(on, style, items, settings.menuBarApps, settings.menuBarMonochrome);
    }
}

} // namespace atrium
