// The menu bar at the top of the main display, after macOS's: Atrium at the left, where macOS has its
// Apple menu (a click opens Atrium's settings), and on the right the entries chosen in menuBarItems
// (the tray, input method, weather, Bluetooth, battery, network, the control centre, now playing, the
// clock: the bar's own entries in the bar's order, opening the same panels below it), with the
// apps kept on it (menuBarApps) to their left: an app with a tray icon shows that icon as the tray
// panel does (its live picture, the red dot while it waits for attention, its clicks and its menu),
// others their app's icon. An app bar:
// it keeps its strip of the screen, so maximized windows end below it; a full-screen app in front
// has the screen and the bar goes meanwhile. Three looks (menuBarStyle): light and dark (the
// system's acrylic blur of what is behind, tinted), transparent (no backdrop; the ink follows what is
// behind it region by region, as the bar's popups do: an invisible piece of the bar's glass measures it).
// App icons can use the same ink as the controls or keep their original colours.
#pragma once

#include "icon_image.h"
#include "pinned_app.h"
#include "render/music_bars.h"
#include "shell/displays.h"
#include "shell/network_monitor.h"
#include "shell/weather.h"
#include "status.h"
#include "design_tokens.h"
#include "ui/kit.h"
#include "ui/menu_bar_appbar.h"
#include "ui/surface.h"

#include <windows.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace atrium {

struct TrayIcon;

struct MenuBarNetSpeed {
    double upBps = 0;
    double downBps = 0;
    bool linked = false;
    bool operator==(const MenuBarNetSpeed&) const = default;
};

struct MenuBarSysMon {
    int cpu = 0;
    int gpu = 0; // -1 when GPU counters are unavailable
    int ram = 0;
    bool operator==(const MenuBarSysMon&) const = default;
};

// System: light or dark as Windows' own taskbar is (SystemUsesLightTheme), following it as it changes.
enum class MenuBarStyle { Light, Dark, Transparent, System };

constexpr MenuBarStyle ParseMenuBarStyle(std::wstring_view name)
{
    return name == L"dark"        ? MenuBarStyle::Dark :
           name == L"transparent" ? MenuBarStyle::Transparent :
           name == L"system"      ? MenuBarStyle::System :
                                    MenuBarStyle::Light;
}

// #370-4: MenuBar IME item visibility is governed by menuBar && "ime" in menuBarItems,
// independent of the Dock's imeStatus switch.
inline bool MenuBarShowsIme(bool menuBarOn, const std::vector<std::wstring>& items) { return menuBarOn && std::ranges::find(items, L"ime") != items.end(); }

inline bool ShouldEnableImeWatcher(bool barOn, bool imeStatus, bool menuBarOn, const std::vector<std::wstring>& menuBarItems)
{
    return (barOn && imeStatus) || MenuBarShowsIme(menuBarOn, menuBarItems);
}

// Pure display selection for the menu bar (follows dockDisplayMode; primary first when multiple).
inline std::vector<std::wstring> ResolveMenuBarDisplays(bool menuBarOn, const std::vector<DisplayInfo>& displays, std::wstring_view dockDisplayMode,
                                                        const std::wstring& dockDisplay)
{
    std::vector<std::wstring> out;
    if (!menuBarOn || displays.empty())
        return out;
    auto primaryIt = std::ranges::find_if(displays, [](const DisplayInfo& d) { return d.primary; });
    if (primaryIt == displays.end())
        primaryIt = displays.begin();
    if (dockDisplayMode == L"primary") {
        out.push_back(primaryIt->id);
        return out;
    }
    if (dockDisplayMode == L"fixed") {
        auto it = std::ranges::find_if(displays, [&](const DisplayInfo& d) { return !dockDisplay.empty() && d.id == dockDisplay; });
        if (it == displays.end())
            it = primaryIt;
        out.push_back(it->id);
        return out;
    }
    out.reserve(displays.size());
    out.push_back(primaryIt->id);
    for (auto it = displays.begin(); it != displays.end(); ++it)
        if (it != primaryIt)
            out.push_back(it->id);
    return out;
}

// Trim transparent padding and isolate the mark from a solid icon tile. Source pixels stay untouched.
IconImage MenuBarMask(const IconImage& image);

class MenuBar {
public:
    explicit MenuBar(HINSTANCE instance, std::wstring display = {}, bool ownsSources = true);
    ~MenuBar();
    MenuBar(const MenuBar&) = delete;
    MenuBar& operator=(const MenuBar&) = delete;

    // On or off, its look, its entries (kMenuBarItems ids) and the apps kept on it. UI thread.
    void Apply(bool on, MenuBarStyle style, const std::vector<std::wstring>& items, const std::vector<PinnedApp>& apps, bool monochrome);
    bool On() const { return on_; }
    const std::wstring& DisplayOverride() const { return displayOverride_; }
    bool SetDisplayOverride(std::wstring display);
    HMONITOR Monitor() const { return monitor_; }
    bool OwnsSources() const { return ownsSources_; }
    // Displays, scaling or the work area changed: placed again.
    void RefreshDisplays();
    void ReleaseAppBar();
    void OnTaskbarCreated();
    void SetStatus(const SystemStatus& status);
    void SetIme(const std::wstring& glyph);
    void SetWeatherLocation(const WeatherLocationOverride& location);
    void SetWeather(const Weather& weather);
    void SetRadio(bool btPresent, bool btOn);
    void SetNetSpeed(const MenuBarNetSpeed& speed);
    void SetSysMon(const MenuBarSysMon& usage);
    bool BtPresent() const { return btPresent_; }
    bool BtOn() const { return btOn_; }
    const MenuBarNetSpeed& CurrentNetSpeed() const { return netSpeed_; }
    NetworkSnapshot CurrentNetwork() const { return net_.Snapshot(); }
    const MenuBarSysMon& CurrentSysMon() const { return sysMon_; }
    // Now playing (ExtrasHost): whether a player's session shows the entry, its level, and the track.
    void SetMusic(std::shared_ptr<MusicFeed> feed, bool shown, std::wstring tip);
    void WakeMusic(); // the music started again: its bars move
    void ReloadLanguage();
    // The bar's glass on screen (popups open below it), and an entry's ("#control", "#clock").
    RECT BarRect() const { return rect_; }
    RECT EntryRect(const std::wstring& key) const;

    // The control centre, or its Wi-Fi, Bluetooth, weather or network page alone.
    std::function<void(RECT anchor, RECT bar)> onControl, onWifi, onBluetooth, onWeather, onNetSpeed, onClock, onTray, onNowPlaying;
    std::function<void()> onIme, onAtrium, onSettings, onFiles, onSpotlight;
    // The weather the entry shows, and when it changes (the weather page follows it).
    const Weather& CurrentWeather() const { return weather_; }
    std::function<void(const Weather& weather)> onWeatherChanged;
    std::function<void(bool btPresent, bool btOn)> onRadioChanged;
    std::function<void(const MenuBarNetSpeed& speed)> onNetSpeedChanged;
    std::function<void()> onNetSampled;
    std::function<void(const MenuBarSysMon& usage)> onSysMonChanged;
    std::function<void(const PinnedApp& app)> onApp; // a kept app: to its window, or started
    // A kept app's program (lower case; empty for a packaged app) and package family (lower case).
    std::function<std::pair<std::wstring, std::wstring>(const PinnedApp& app)> appIdentity;
    // Its tray icon(s) now (TrayModel), empty when it has none; whether that waits for attention; click & hover.
    std::function<std::shared_ptr<const TrayIcon>(const std::wstring& exe, const std::wstring& family)> trayIconFor;
    std::function<std::vector<std::shared_ptr<const TrayIcon>>(const std::wstring& exe, const std::wstring& family)> trayIconsFor;
    std::function<bool(const TrayIcon& icon)> trayAttention;
    std::function<void(const TrayIcon& icon, RECT cell, bool right)> onTrayClick;
    std::function<void(const TrayIcon* icon, RECT cell)> onTrayHover;
    // The tray's icons or the apps' attention changed: the kept apps are drawn again.
    void TrayChanged();
    // True while a popup opened from the menu bar is open: a revealed menu bar stays up.
    std::function<bool()> keepShown;

private:
    friend struct MenuBarTestAccess;
    struct Item {
        std::wstring key; // left: "#atrium", "#settings", "#files"; right: "#ime", "#weather", "#bluetooth", ...
        float left = 0, right = 0; // DIP: its content and kPad either side; neighbours abut
        float text = 0;            // the advance of its text (of one value, for the monitors)
    };
    struct AppSlot {
        size_t appIndex = 0;
        std::shared_ptr<const TrayIcon> tray;
    };
    // An app's mark: the circle keyline's height, at most the wide container's width.
    static constexpr float kAppH = design::kIconSmCircle, kAppMaxW = design::kIconWideWidth;
    struct SlotBitmapCache {
        IconImage source, mask, color;
        float width = kAppH, height = kAppH;
        uint64_t version = 0;
    };

    static constexpr UINT kMsgWeather = WM_APP + 1;
    static constexpr UINT kMsgIcons = WM_APP + 2;
    static constexpr UINT kMsgRadio = WM_APP + 3;
    static constexpr UINT kMsgSysMon = WM_APP + 4;
    // DESIGN.md §11: every entry is its content (a mark's ink, a text's advance) with kPad either side,
    // the entries abut (16 between what shows, hover plates touching), kEdge from the screen's edges. Marks
    // are centred on the datum line in the 16 icon box; all text is Body on one baseline, its cap height
    // centred on the same line (kTextShift moves DirectWrite's centred line box there).
    static constexpr float kHeight = design::kMenuBarHeight, kMid = design::kMenuBarDatum, kTextPx = design::kTypeBody;
    static constexpr float kPad = design::kMenuBarItemPad, kEdge = design::kMenuBarEdge, kPairGap = design::kMenuBarPairGap,
                           kGroupGap = design::kMenuBarGroupGap;
    static constexpr float kBox = design::kIconSmBox, kPlateInset = design::kMenuBarPlateInset;
    static constexpr float kTextShift = kTextPx * (design::kFontCap - design::kFontAscent + design::kFontDescent) / 2;
    static constexpr float kTipFontPx = design::kTypeFootnote, kTipPadX = design::kControlTooltipPadX,
                           kTipPadY = (design::kControlTooltipHeight - design::kTypeFootnoteLine) / 2, kTipMinH = design::kControlTooltipHeight,
                           kTipRadius = design::kControlTooltipHeight / 2;

    static void CALLBACK ForegroundEvent(HWINEVENTHOOK, DWORD, HWND, LONG idObject, LONG, DWORD, DWORD);
    static void SyncForegroundHooks();
    bool Message(UINT m, WPARAM w, LPARAM l, LRESULT& result);
    bool HandleAppBarNotice(WPARAM w, LPARAM l);
    bool HandleStateMessage(UINT m, WPARAM w, LPARAM l);
    bool MouseMessage(UINT m, POINT pt);
    bool TimerMessage(WPARAM w);
    void ScheduleClockTimer();
    void Paint(Canvas& c);
    void PaintGroup(Canvas& c, const InkField& field, size_t begin, size_t end, InkFade& fade);
    void PaintEntry(Canvas& c, const Item& it, D2D1_COLOR_F ink);
    void PaintNetSpeed(Canvas& c, const Item& it, D2D1_COLOR_F ink);
    // One line box for all text: its baseline is the bar's, whatever the string.
    static void EntryText(Canvas& c, const std::wstring& s, float x, float width, D2D1_COLOR_F color, int align = 0,
                          DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_MEDIUM);
    static void PaintMusicMark(Canvas& c, const MusicBars& bars, float cx, D2D1_COLOR_F ink);
    static void PaintControlMark(Canvas& c, float cx, D2D1_COLOR_F ink);
    void PaintSysMon(Canvas& c, const Item& it, D2D1_COLOR_F ink);
    void Layout();
    void LayoutMonitors(float& r);
    void PlaceEntry(float& r, std::wstring key, float content, float text = 0); // leftwards from r
    int FindItemIndex(const std::wstring& key) const;
    float PrepareSlot(size_t slot);
    HMONITOR ResolveMonitor(MONITORINFO& mi) const;
    void Place(bool reRegister = false);
    void UpdateShown();
    void UpdateFullscreenStepping();
    void ShowOrRaiseSurface(HWND hwnd, bool wasVisible, bool osVisible);
    void WatchPointer();
    struct CoverScan {
        HWND cover = nullptr;
        HWND lowestProtected = nullptr;
        bool protectedAbove = false;
    };
    CoverScan ScanCoverAbove(bool scanAll = false) const;
    void GuardStacking();
    void UpdateAppBar(bool on, bool reRegister = false);
    void ApplyBackdrop();
    void UpdateSources(); // the weather and the radios are read while their entries show
    void WeatherChanged(); // a new reading from the weather source
    void StopRadios();
    void StopSysMon();
    void LoadAppIcons(); // the kept apps' icons, read on the thread pool
    void PruneSlotBitmaps();
    int ItemAt(POINT px) const;
    bool SyncAppSlots();
    std::shared_ptr<const TrayIcon> TrayForSlot(size_t slot) const;
    void PaintApp(Canvas& c, size_t slot, float cx, float mid, D2D1_COLOR_F ink);
    void ArmHoverTip();
    void ShowHoverTip();
    void HideHoverTip();
    void UpdateHoverTip();
    std::wstring HoverTipTextFor(size_t itemIndex) const;
    void Press(int index);
    std::wstring Clock() const;
    float TextWidth(const std::wstring& s, bool bold) const; // DIP
    bool Shows(const wchar_t* id) const;

    Surface surface_;
    std::wstring displayOverride_;
    bool ownsSources_ = true;
    bool on_ = false;
    bool shown_ = false; // on screen (not stepped aside for a full-screen app)
    bool steppedAside_ = false;
    bool revealed_ = false;
    HWND shellFullscreenHwnd_ = nullptr;
    EdgeDwellState edgeDwell_;
    ULONGLONG leftAt_ = 0;
    std::map<HWND, std::pair<int, ULONGLONG>> raises_;
    MenuBarStyle style_ = MenuBarStyle::Light; // as chosen
    bool monochrome_ = true;
    bool systemLight_ = true;                  // Windows' theme, for MenuBarStyle::System
    MenuBarStyle Look() const { return style_ != MenuBarStyle::System ? style_ : systemLight_ ? MenuBarStyle::Light : MenuBarStyle::Dark; }
    std::vector<std::wstring> shownItems_;
    AppBarStrip appBar_;
    RECT rect_{};    // screen px
    HMONITOR monitor_ = nullptr;
    float scale_ = 1;
    std::vector<Item> items_;
    size_t titleCount_ = 0;
    InkFade titleInk_{.durationMs = kStatusInkFadeMs}, statusInk_{.durationMs = kStatusInkFadeMs};
    int pressed_ = -1; // the entry held down
    int hover_ = -1;   // the entry under the pointer (a grey plate answers it)
    kit::States states_; // the plates' eased hover and press, by entry key
    bool tracking_ = false;
    SystemStatus status_;
    std::wstring ime_;
    std::shared_ptr<MusicFeed> musicFeed_;
    bool musicShown_ = false;
    std::wstring musicTip_;
    MusicBars musicBars_;
    double musicMs_ = 0; // the bars' last step (ClockMs)
    std::wstring clock_;
    winrt::com_ptr<IDWriteFactory> dwrite_; // measuring the titles
    std::unique_ptr<WeatherSource> weatherSource_;
    Weather weather_;
    WeatherLocationOverride weatherLocation_;
    // Bluetooth: read on a worker every little while (the radio APIs block).
    std::thread radioThread_;
    HANDLE radioQuit_ = nullptr;
    bool btPresent_ = false, btOn_ = false;
    // Optional telemetry: polled only while enabled on the owning menu bar.
    NetworkMonitor net_;
    MenuBarNetSpeed netSpeed_;
    std::thread sysmonThread_;
    HANDLE sysmonQuit_ = nullptr;
    MenuBarSysMon sysMon_;
    std::vector<PinnedApp> apps_;
    std::vector<std::pair<std::wstring, std::wstring>> appIds_; // appIdentity of each
    std::vector<IconImage> appIcons_; // by apps_, once read (empty meanwhile)
    std::vector<AppSlot> appSlots_;   // expanded slots (N instances -> N slots)
    std::vector<SlotBitmapCache> slotBitmapCache_;
    unsigned iconGen_ = 0; // a new list of apps: icons read anew
    std::unique_ptr<Surface> tooltip_;
    std::wstring hoverTipText_;
    D2D1_SIZE_F hoverTipSize_{};
    int hoverTipItem_ = -1;
};

} // namespace atrium
