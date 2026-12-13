#include "motion.h"
#include "settings.h"
#include "shell/displays.h"
#include "shell/rustdesk_session.h"
#include "shell/uu_session.h"
#include "shell/system_chrome.h"
#include "shell/task_model.h"
#include "ui/notification_layout.h"
#include "ui/desktop_widgets.h"
#include "ui/widget_stacking.h"

#include <gtest/gtest.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <iostream>
#include <optional>
#include <string_view>

using namespace atrium;

namespace {

TEST(RustDesk, SessionIndicatorAndDisconnectGrace)
{
    EXPECT_FALSE(RustDeskSessionTip(L"rustdesk.exe", L"RustDesk Service is running"));
    EXPECT_FALSE(RustDeskSessionTip(L"another.exe", L"RustDesk - Ready\n1 sessions"));
    EXPECT_FALSE(RustDeskSessionTip(L"rustdesk.exe", L"RustDesk - Ready\n0 sessions"));
    EXPECT_TRUE(RustDeskSessionTip(L"C:\\Apps\\RustDesk.exe", L"RustDesk - Ready\n1 sessions"));
    EXPECT_TRUE(RustDeskSessionTip(L"rustdesk.exe", L"RustDesk - 就绪\r\n2 个会话"));
    RustDeskSession s;
    EXPECT_FALSE(s.Update(false, true, 0));
    EXPECT_TRUE(s.Update(true, true, 100));
    EXPECT_TRUE(s.Update(true, false, 200));
    EXPECT_TRUE(s.Update(true, false, 5199));
    EXPECT_TRUE(s.Update(true, true, 5200));
    EXPECT_TRUE(s.Update(true, false, 6000));
    EXPECT_FALSE(s.Update(true, false, 11000));
    EXPECT_TRUE(s.Update(true, true, 11100));
    EXPECT_FALSE(s.Update(false, true, 11200));
}

TEST(UuRemote, HiddenToolOnly)
{
    EXPECT_TRUE(UuWindows::HiddenTool(L"Qt51519QWindowToolSaveBits", false));
    EXPECT_TRUE(UuWindows::HiddenTool(L"Qt682QWindowToolSaveBits", false));
    EXPECT_FALSE(UuWindows::HiddenTool(L"Qt51519QWindowToolSaveBits", true));
    EXPECT_FALSE(UuWindows::HiddenTool(L"Qt51519QWindowToolTipSaveBits", false));
    EXPECT_FALSE(UuWindows::HiddenTool(L"Qt51519QWindowPopupSaveBits", false));
    EXPECT_FALSE(UuWindows::HiddenTool(L"QtQWindowToolSaveBits", false));
}

TEST(UuRemote, TwoConnectionsAndInterruptions)
{
    UuSession uu;
    for (uint64_t t = 0; t < 116; ++t) {
        const bool present = (16 <= t && t < 49) || (64 <= t && t < 96);
        const bool expected = (18 <= t && t < 54) || (66 <= t && t < 101);
        EXPECT_EQ(uu.Update(present, t * 1000), expected) << t;
    }
    EXPECT_FALSE(uu.Update(true, 116000));
    EXPECT_FALSE(uu.Update(false, 117000));
    EXPECT_FALSE(uu.Update(true, 118000));
    EXPECT_FALSE(uu.Update(true, 130000));
    EXPECT_TRUE(uu.Update(true, 132000));
    EXPECT_TRUE(uu.Update(false, 133000));
    EXPECT_TRUE(uu.Update(true, 134000));
}

bool NormalizerRequire(bool condition, const char* message)
{
    if (condition)
        return true;
    std::cerr << message << '\n';
    return false;
}

void CheckClockAndBadgeSettings(Settings& settings, Settings& parsed)
{
    for (const wchar_t* mode : {L"follow", L"primary", L"fixed", L"all"}) {
        settings.dockDisplayMode = mode;
        EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.dockDisplayMode == mode) << "every Dock mode survives saving";
    }
    settings.showClockSeconds = true;
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.showClockSeconds) << "clock seconds survive saving";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && !parsed.showClockSeconds && parsed.showClock && parsed.barBadges)
        << "old settings keep the clock at minutes and unread badges on";
    {
        Settings noBadges;
        noBadges.barBadges = false;
        EXPECT_TRUE(Settings::FromJson(noBadges.ToJson(), Settings{}, parsed) && !parsed.barBadges) << "barBadges false survives round trip";
        EXPECT_TRUE(Settings::FromJson(LR"({"barBadges":"bad"})", noBadges, parsed) && !parsed.barBadges) << "malformed barBadges retains current value";
    }
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && !parsed.magnifyNear) << "icons do not magnify above the bar unless chosen";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && !parsed.remoteVisible) << "Atrium stays out of the screen's capture unless chosen";
    {
        Settings remote;
        remote.remoteVisible = true;
        remote.remoteAuto = false;
        EXPECT_TRUE(Settings::FromJson(remote.ToJson(), Settings{}, parsed) && parsed.remoteVisible) << "remote-control mode survives saving";
        EXPECT_FALSE(parsed.remoteAuto);
        EXPECT_TRUE(Settings{}.remoteAuto);
        EXPECT_TRUE(Settings::FromJson(LR"({"rustDeskAuto":false,"uuAuto":false})", Settings{}, parsed) && !parsed.remoteAuto);
        EXPECT_TRUE(Settings::FromJson(LR"({"uuAuto":true})", remote, parsed) && parsed.remoteAuto);
        EXPECT_TRUE(Settings::FromJson(LR"({"rustDeskAuto":true,"remoteAuto":false})", Settings{}, parsed) && !parsed.remoteAuto);
    }
    EXPECT_TRUE(Settings::FromJson(LR"({"showClockSeconds":true})", settings, parsed) && parsed.showClockSeconds && parsed.showClock)
        << "clock seconds toggle independently of the clock";
    EXPECT_TRUE(Settings::FromJson(LR"({"showClockSeconds":"bad"})", settings, parsed) && parsed.showClockSeconds)
        << "malformed clock seconds retain the current value";
    settings.showClockSeconds = false;
    EXPECT_TRUE(Settings::FromJson(LR"({"showClockSeconds":true})", settings, parsed) && parsed.showClockSeconds && parsed.dockDisplayMode == L"all")
        << "clock seconds preview without changing other keys";
    Settings::FromJson(LR"({})", settings, parsed);
}

std::wstring Utf8ToWide(std::string_view bytes)
{
    if (bytes.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), wide.data(), n);
    return wide;
}

std::string WideToUtf8(std::wstring_view wide)
{
    if (wide.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string bytes(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), bytes.data(), n, nullptr, nullptr);
    return bytes;
}

bool RunNormalizer()
{
    namespace json = winrt::Windows::Data::Json;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        json::JsonObject obj{nullptr};
        if (!NormalizerRequire(json::JsonObject::TryParse(Utf8ToWide(line), obj), "valid ndjson line"))
            return false;
        Settings base;
        if (obj.HasKey(L"base") && obj.GetNamedValue(L"base").ValueType() == json::JsonValueType::Object) {
            if (!NormalizerRequire(Settings::FromJson(std::wstring(obj.GetNamedObject(L"base").Stringify()), Settings{}, base), "valid base"))
                return false;
        }
        std::wstring patchText;
        if (obj.HasKey(L"patchText") && obj.GetNamedValue(L"patchText").ValueType() == json::JsonValueType::String) {
            patchText = std::wstring(obj.GetNamedString(L"patchText"));
        } else {
            if (!NormalizerRequire(obj.HasKey(L"patch") && obj.GetNamedValue(L"patch").ValueType() == json::JsonValueType::Object, "patch object required"))
                return false;
            patchText = std::wstring(obj.GetNamedObject(L"patch").Stringify());
        }
        Settings out;
        if (Settings::FromJson(patchText, base, out))
            std::cout << R"({"ok":true,"result":)" << WideToUtf8(out.ToJson()) << "}\n";
        else
            std::cout << R"({"ok":false})" << '\n';
        std::cout.flush();
    }
    return true;
}

StackWindow MakeStackWin(uintptr_t id, const wchar_t* cls, RECT r, bool caption = true, bool topmost = false)
{
    return StackWindow{reinterpret_cast<HWND>(id), cls, r, true, false, false, topmost, false, false, false, false, caption};
}

TEST(DisplaySettingsTest, SettingsRoundTripAndDefaults)
{
    Settings settings, parsed;
    settings.dockDisplayMode = L"all";
    settings.dockDisplayDelay = 750;
    settings.dockDisplay = L"\\\\?\\DISPLAY#external";
    settings.desktopDisplay = L"disconnected-screen";
    settings.taskbarApps = L"primaryAndWindow";
    settings.taskbarRightPrimaryOnly = true;
    settings.notifyPlacement = L"topRight";
    settings.hoverRise = false;
    settings.nearEnter = 40;
    settings.nearLeave = 4;
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed)) << "settings round trip parses";
    EXPECT_TRUE(parsed.nearEnter == 40 && parsed.nearLeave == 4) << "a four-DIP leave setting survives the native round trip independently of enter";
    EXPECT_TRUE(Settings::FromJson(LR"({"nearLeave":4})", Settings{}, parsed) && parsed.nearLeave == 4)
        << "a partial four-DIP leave update is not replaced with the default forty-eight";
    EXPECT_FALSE(parsed.hoverRise) << "disabled hover rise survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && !parsed.hoverRise) << "old settings keep the glass flat";
    EXPECT_TRUE(Settings::FromJson(LR"({})", settings, parsed) && !parsed.hoverRise) << "partial updates retain disabled hover rise";
    Settings raised = settings;
    raised.hoverRise = true;
    EXPECT_TRUE(Settings::FromJson(LR"({})", raised, parsed) && parsed.hoverRise) << "partial updates retain enabled hover rise";
    EXPECT_TRUE(Settings::FromJson(LR"({"hoverRise":"bad"})", settings, parsed) && !parsed.hoverRise) << "malformed hover rise retains the current value";
    EXPECT_TRUE(Settings::FromJson(LR"({"hoverRise":true})", settings, parsed) && parsed.hoverRise && parsed.magnify == settings.magnify)
        << "hover rise toggles without changing icon magnification";
    settings.language = L"en";
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.language == L"en") << "the interface language survives saving";
    settings.stageExcluded = {L"wechat.exe", L"tencent.qq_"};
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed)) << "the Stage Manager blacklist survives saving";
    EXPECT_EQ(parsed.stageExcluded, (std::vector<std::wstring>{L"wechat.exe", L"tencent.qq_"})) << "the Stage Manager blacklist survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({"stageExcluded":[]})", Settings{}, parsed) && parsed.stageExcluded.empty())
        << "an empty blacklist stays empty instead of falling back to the defaults";
    EXPECT_TRUE(Settings::FromJson(LR"({"stageExcluded":"wechat.exe"})", Settings{}, parsed) && parsed.stageExcluded == DefaultStageExcluded())
        << "a malformed blacklist keeps the current list";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.stageExcluded == DefaultStageExcluded())
        << "old settings leave the screenshot tools out of Stage Manager";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.language == L"auto") << "old settings follow the system language";
    EXPECT_TRUE(Settings::FromJson(LR"({"language":"bad tag"})", Settings{}, parsed) && parsed.language == L"auto") << "an unknown language follows the system";
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed)) << "restore settings round trip";
    EXPECT_TRUE(parsed.dockDisplayMode == L"all" && parsed.dockDisplayDelay == 750 && parsed.dockDisplay == settings.dockDisplay &&
                parsed.desktopDisplay == settings.desktopDisplay && parsed.taskbarApps == settings.taskbarApps && parsed.taskbarRightPrimaryOnly &&
                parsed.notifyPlacement == L"topRight")
        << "all display and notification preferences survive saving";
    EXPECT_TRUE(Settings::FromJson(LR"({"taskbarRightPrimaryOnly":false})", settings, parsed) && !parsed.taskbarRightPrimaryOnly && parsed.showTray &&
                parsed.showStatus && parsed.showClock && parsed.showNotifications)
        << "disabling the primary-only group retains individual content switches";
    EXPECT_TRUE(Settings::FromJson(LR"({"taskbarRightPrimaryOnly":"bad"})", settings, parsed) && parsed.taskbarRightPrimaryOnly)
        << "malformed primary-only visibility retains the current value";
    EXPECT_TRUE(Settings::FromJson(LR"({})", settings, parsed) && parsed.taskbarRightPrimaryOnly) << "partial updates retain primary-only visibility";
    CheckClockAndBadgeSettings(settings, parsed);
    for (const wchar_t* mode : {L"all", L"primaryAndWindow", L"window"}) {
        settings.taskbarApps = mode;
        EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.taskbarApps == mode) << "every task distribution mode survives saving";
    }
    EXPECT_TRUE(Settings::FromJson(LR"({"height":64})", Settings{}, parsed) && parsed.dockDisplayMode == L"follow" && parsed.taskbarApps == L"all" &&
                parsed.dockDisplayDelay == 450 && !parsed.taskbarRightPrimaryOnly && parsed.notifyPlacement == L"dock" && parsed.widgetDisplayMode == L"all" &&
                parsed.stageDisplayMode == L"desktop" && !parsed.stageOuterEdge)
        << "old settings retain right-side elements, widget and stage display defaults, and default dock notifications";
    settings.widgetDisplayMode = L"desktop";
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.widgetDisplayMode == L"desktop") << "widgetDisplayMode survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({"widgetDisplayMode":"bad"})", settings, parsed) && parsed.widgetDisplayMode == L"all")
        << "invalid widgetDisplayMode normalizes to all";
    EXPECT_TRUE(Settings::FromJson(LR"({"widgetDisplayMode":123})", settings, parsed) && parsed.widgetDisplayMode == L"desktop")
        << "malformed widgetDisplayMode retains current value";
    EXPECT_TRUE(Settings::FromJson(LR"({"notifyPlacement":"bad"})", Settings{}, parsed) && parsed.notifyPlacement == L"dock")
        << "invalid notification placement uses the default";
    EXPECT_TRUE(Settings::FromJson(LR"({"notifyPlacement":false})", settings, parsed) && parsed.notifyPlacement == L"topRight")
        << "malformed notification placement retains the current value";
    EXPECT_TRUE(Settings::FromJson(LR"({"notifyPlacement":"dock"})", settings, parsed) && parsed.notifyPlacement == L"dock")
        << "notification placement can return to the default";
    for (const wchar_t* corner : {L"topLeft", L"topRight", L"bottomLeft", L"bottomRight"}) {
        settings.notifyPlacement = corner;
        EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.notifyPlacement == corner)
            << "every corner of the main screen survives saving";
    }
    settings.notifyPlacement = L"topRight";
    EXPECT_TRUE(Settings::FromJson(LR"({"dockDisplayMode":"bad","taskbarApps":"bad","dockDisplayDelay":99999})", Settings{}, parsed) &&
                parsed.dockDisplayMode == L"follow" && parsed.taskbarApps == L"all" && parsed.dockDisplayDelay == 2000)
        << "invalid values are normalized";
    EXPECT_TRUE(Settings::FromJson(LR"({"dockDisplayDelay":-1})", Settings{}, parsed) && parsed.dockDisplayDelay == 100) << "delay has a lower bound";
    EXPECT_TRUE(Settings::FromJson(LR"({"dockDisplayDelay":"bad","dockDisplay":false})", settings, parsed) && parsed.dockDisplayDelay == 750 &&
                parsed.dockDisplay == settings.dockDisplay)
        << "malformed keys retain current values";
    EXPECT_TRUE(!Settings{}.notifyFullscreen && Settings::FromJson(LR"({})", Settings{}, parsed) && !parsed.notifyFullscreen)
        << "notifyFullscreen defaults to false";
    settings.notifyFullscreen = true;
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.notifyFullscreen) << "notifyFullscreen survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({})", settings, parsed) && parsed.notifyFullscreen) << "partial updates retain notifyFullscreen";
    EXPECT_TRUE(Settings::FromJson(LR"({"notifyFullscreen":"bad"})", settings, parsed) && parsed.notifyFullscreen)
        << "malformed notifyFullscreen retains the current value";
    EXPECT_TRUE(!Settings{}.clickWindowPicker && Settings::FromJson(LR"({})", Settings{}, parsed) && !parsed.clickWindowPicker)
        << "clickWindowPicker defaults to false";
    settings.clickWindowPicker = true;
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.clickWindowPicker) << "clickWindowPicker survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({})", settings, parsed) && parsed.clickWindowPicker) << "partial updates retain clickWindowPicker";
    EXPECT_TRUE(Settings::FromJson(LR"({"clickWindowPicker":"bad"})", settings, parsed) && parsed.clickWindowPicker)
        << "malformed clickWindowPicker retains the current value";
}

TEST(DisplaySettingsTest, SurfaceMaterials)
{
    Settings parsed;
    ASSERT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed));
    for (size_t i = 0; i < kMaterialSurfaces; ++i)
        EXPECT_FALSE(parsed.materials[i]) << "every surface takes the global material by default";
    EXPECT_EQ(parsed.MaterialFor(MaterialSurface::Start), parsed.MaterialFor(MaterialSurface::Global));

    ASSERT_TRUE(Settings::FromJson(LR"({"blur":0.7,"materialStart":{"preset":"frosted","blur":1,"edge":0,"tint":"#2e3138"}})", Settings{}, parsed));
    ASSERT_TRUE(parsed.materials[size_t(MaterialSurface::Start)]);
    const Material start = parsed.MaterialFor(MaterialSurface::Start);
    EXPECT_EQ(start.preset, L"frosted");
    EXPECT_EQ(start.blur, 1.0);
    EXPECT_EQ(start.edge, 1.0) << "a surface's values are clamped as the global ones";
    EXPECT_EQ(start.tint, 0x2E3138u);
    EXPECT_EQ(start.transparency, parsed.transparency) << "missing values come from the global material";
    EXPECT_EQ(parsed.MaterialFor(MaterialSurface::Taskbar).blur, 0.7) << "the others keep the global material";

    Settings saved;
    ASSERT_TRUE(Settings::FromJson(parsed.ToJson(), Settings{}, saved));
    EXPECT_EQ(saved.MaterialFor(MaterialSurface::Start), start) << "a surface's material survives saving";
    EXPECT_FALSE(saved.materials[size_t(MaterialSurface::Widgets)]);

    ASSERT_TRUE(Settings::FromJson(LR"({"blur":0.2})", saved, parsed));
    EXPECT_TRUE(parsed.materials[size_t(MaterialSurface::Start)]) << "a patch without the key keeps it";
    ASSERT_TRUE(Settings::FromJson(LR"({"materialStart":"bad"})", saved, parsed));
    EXPECT_TRUE(parsed.materials[size_t(MaterialSurface::Start)]) << "a malformed value keeps it";
    ASSERT_TRUE(Settings::FromJson(LR"({"materialStart":null})", saved, parsed));
    EXPECT_FALSE(parsed.materials[size_t(MaterialSurface::Start)]) << "null returns it to the global material";
}

TEST(DisplaySettingsTest, MenuBarMonochromeRoundTrip)
{
    Settings chosen, parsed;
    ASSERT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed));
    EXPECT_TRUE(parsed.menuBarMonochrome);
    chosen.menuBarMonochrome = false;
    ASSERT_TRUE(Settings::FromJson(chosen.ToJson(), Settings{}, parsed));
    EXPECT_FALSE(parsed.menuBarMonochrome);
    ASSERT_TRUE(Settings::FromJson(LR"({"menuBarStyle":"dark"})", chosen, parsed));
    EXPECT_FALSE(parsed.menuBarMonochrome);
    ASSERT_TRUE(Settings::FromJson(LR"({"menuBarMonochrome":true})", chosen, parsed));
    EXPECT_TRUE(parsed.menuBarMonochrome);
}

TEST(DisplaySettingsTest, MenuBarItemsKeepTheirOrderAndTheSystemsEntries)
{
    Settings parsed;
    ASSERT_TRUE(Settings::FromJson(LR"({"menuBarItems":["clock","netspeed","nowplaying","atrium","sysmon","tray","bogus","tray"]})", Settings{}, parsed));
    EXPECT_EQ(parsed.menuBarItems, (std::vector<std::wstring>{L"atrium", L"sysmon", L"netspeed", L"tray", L"weather", L"bluetooth", L"battery", L"network",
                                                              L"nowplaying", L"clock"}))
        << "known entries once, in the bar's order; weather, Bluetooth, battery and network always there";
    ASSERT_TRUE(Settings::FromJson(LR"({"menuBarItems":[]})", Settings{}, parsed));
    EXPECT_EQ(parsed.menuBarItems, (std::vector<std::wstring>{L"weather", L"bluetooth", L"battery", L"network"}));
    const Settings defaults;
    EXPECT_EQ(defaults.menuBarItems.size(), std::size(kMenuBarDefaultItems)) << "a new menu bar shows default entries (optional monitors off)";
    EXPECT_EQ(std::ranges::find(defaults.menuBarItems, L"netspeed"), defaults.menuBarItems.end());
    EXPECT_EQ(std::ranges::find(defaults.menuBarItems, L"sysmon"), defaults.menuBarItems.end());
}

TEST(DisplaySettingsTest, WeChatReadDbSetting)
{
    Settings settings, parsed;
    EXPECT_TRUE(!settings.wechatReadDb && Settings::FromJson(LR"({})", Settings{}, parsed) && !parsed.wechatReadDb) << "wechatReadDb defaults to false";
    settings.wechatReadDb = true;
    EXPECT_TRUE(Settings::FromJson(settings.ToJson(), Settings{}, parsed) && parsed.wechatReadDb) << "wechatReadDb survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({})", settings, parsed) && parsed.wechatReadDb) << "partial updates retain wechatReadDb";
    EXPECT_TRUE(Settings::FromJson(LR"({"wechatReadDb":"bad"})", settings, parsed) && parsed.wechatReadDb)
        << "malformed wechatReadDb retains the current value";
}

TEST(DisplaySettingsTest, StageDragMergeAndFlags)
{
    Settings defaults, off, parsed;
    EXPECT_TRUE(defaults.stageDragMerge) << "stageDragMerge is enabled by default";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.stageDragMerge) << "old settings receive stageDragMerge default";
    off.stageDragMerge = false;
    EXPECT_TRUE(Settings::FromJson(off.ToJson(), Settings{}, parsed) && !parsed.stageDragMerge) << "disabled stageDragMerge survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({})", off, parsed) && !parsed.stageDragMerge) << "partial updates retain disabled stageDragMerge";
    EXPECT_TRUE(Settings::FromJson(LR"({"stageDragMerge":"bad"})", off, parsed) && !parsed.stageDragMerge) << "malformed stageDragMerge retains fallback";
    EXPECT_TRUE(defaults.stageAvoid && Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.stageAvoid) << "stageAvoid is on by default";
    EXPECT_TRUE(defaults.imeBubble && Settings::FromJson(LR"({"imeBubble":false})", Settings{}, parsed) && !parsed.imeBubble &&
                Settings::FromJson(parsed.ToJson(), Settings{}, parsed) && !parsed.imeBubble)
        << "imeBubble is on by default, and off survives saving";
    EXPECT_TRUE(defaults.barReserve && defaults.barFullscreenHide &&
                Settings::FromJson(LR"({"barReserve":false,"barFullscreenHide":false})", Settings{}, parsed) && !parsed.barReserve &&
                !parsed.barFullscreenHide && Settings::FromJson(parsed.ToJson(), Settings{}, parsed) && !parsed.barReserve && !parsed.barFullscreenHide)
        << "barReserve and barFullscreenHide are on by default, and off survives saving";
    EXPECT_TRUE(defaults.windowPeek && Settings::FromJson(LR"({"windowPeek":false})", Settings{}, parsed) && !parsed.windowPeek &&
                Settings::FromJson(parsed.ToJson(), Settings{}, parsed) && !parsed.windowPeek)
        << "windowPeek is on by default, and off survives saving";
    EXPECT_TRUE(defaults.stageCloseButton && Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.stageCloseButton)
        << "stageCloseButton is on by default";
    off.stageCloseButton = false;
    EXPECT_TRUE(Settings::FromJson(off.ToJson(), Settings{}, parsed) && !parsed.stageCloseButton) << "disabled stageCloseButton survives saving";
    EXPECT_TRUE(defaults.stageScrollWrap && Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.stageScrollWrap) << "stageScrollWrap is on by default";
    off.stageScrollWrap = false;
    EXPECT_TRUE(Settings::FromJson(off.ToJson(), Settings{}, parsed) && !parsed.stageScrollWrap) << "disabled stageScrollWrap survives saving";
    EXPECT_TRUE(Settings::FromJson(LR"({})", off, parsed) && !parsed.stageScrollWrap) << "partial updates retain disabled stageScrollWrap";
    EXPECT_TRUE(Settings::FromJson(LR"({"stageScrollWrap":"bad"})", off, parsed) && !parsed.stageScrollWrap) << "malformed stageScrollWrap retains fallback";
}

TEST(DisplaySettingsTest, SettingsNormalization)
{
    Settings parsed;
    EXPECT_TRUE(Settings::FromJson(LR"({"widgetBackdrop":"bogus","widgetMaterial":"bogus"})", Settings{}, parsed) && parsed.widgetBackdrop == L"desktop" &&
                parsed.widgetMaterial == L"glass")
        << "invalid widget backdrop and material normalize to defaults";
    EXPECT_TRUE(Settings::FromJson(LR"({"widgetBackdrop":"wallpaper","widgetMaterial":"dusk"})", Settings{}, parsed) && parsed.widgetBackdrop == L"wallpaper" &&
                parsed.widgetMaterial == L"dusk")
        << "valid widget backdrop and dusk material survive";
    EXPECT_TRUE(Settings::FromJson(LR"({"widgetMaterial":"color"})", Settings{}, parsed) && parsed.widgetMaterial == L"color")
        << "color widget material survives";
    EXPECT_TRUE(
        Settings::FromJson(LR"({"stageExcluded":[" \t\r\n\u000B\ffoo.exe\f\u000B\n\r\t "," \t\r\n\u000B\f","\u3000bar.exe\u00A0"]})", Settings{}, parsed) &&
        parsed.stageExcluded == (std::vector<std::wstring>{L"foo.exe", L"\u3000bar.exe\u00A0"}))
        << "stageExcluded trims ASCII whitespace only and preserves U+3000 and U+00A0";
    EXPECT_TRUE(Settings::FromJson(LR"({"language":"-bad"})", Settings{}, parsed) && parsed.language == L"auto") << "leading dash language resets to auto";
    EXPECT_TRUE(Settings::FromJson(LR"({"language":"en-"})", Settings{}, parsed) && parsed.language == L"auto") << "trailing dash language resets to auto";
    EXPECT_TRUE(Settings::FromJson(LR"({"language":"en--us"})", Settings{}, parsed) && parsed.language == L"auto") << "double dash language resets to auto";
    EXPECT_TRUE(Settings::FromJson(LR"({"language":""})", Settings{}, parsed) && parsed.language == L"auto") << "empty language resets to auto";
    EXPECT_TRUE(Settings::FromJson(LR"({"language":"zh"})", Settings{}, parsed) && parsed.language == L"zh-Hans") << "zh normalizes to zh-Hans";
    EXPECT_TRUE(Settings::FromJson(LR"({"language":"zh-Hant"})", Settings{}, parsed) && parsed.language == L"zh-Hant") << "valid subtag survives";
    Settings tinted;
    tinted.tint = 0x112233;
    EXPECT_TRUE(Settings::FromJson(LR"({"tint":"# 12345"})", tinted, parsed) && parsed.tint == 0x112233)
        << "whitespace-padded tint is rejected and retains fallback";
    EXPECT_TRUE(Settings::FromJson(LR"({"tint":"#GGGGGG"})", tinted, parsed) && parsed.tint == 0x112233) << "non-hex tint is rejected and retains fallback";
    EXPECT_TRUE(Settings::FromJson(LR"({"tint":"#1a2B3c"})", tinted, parsed) && parsed.tint == 0x1A2B3C) << "strict ASCII hex tint parses";

    Settings updateOff;
    updateOff.autoUpdate = false;
    EXPECT_TRUE(Settings{}.autoUpdate && Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.autoUpdate) << "autoUpdate defaults to true";
    EXPECT_TRUE(Settings::FromJson(updateOff.ToJson(), Settings{}, parsed) && !parsed.autoUpdate) << "autoUpdate false persists across round trip";
    EXPECT_TRUE(Settings::FromJson(LR"({"autoUpdate":"bad"})", updateOff, parsed) && !parsed.autoUpdate) << "malformed autoUpdate retains current value";

    Settings taskStartup;
    taskStartup.startupMode = L"task";
    EXPECT_TRUE(Settings{}.startupMode == L"run" && Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.startupMode == L"run")
        << "startupMode defaults to run";
    EXPECT_TRUE(Settings::FromJson(taskStartup.ToJson(), Settings{}, parsed) && parsed.startupMode == L"task") << "startupMode task persists across round trip";
    EXPECT_TRUE(Settings::FromJson(LR"({"startupMode":"bogus"})", taskStartup, parsed) && parsed.startupMode == L"run")
        << "invalid startupMode normalizes to run";

    Settings spacing;
    EXPECT_TRUE(Settings::FromJson(LR"({"iconSpacing":1})", Settings{}, parsed) && parsed.iconSpacing == 2) << "iconSpacing clamps lower bound";
    EXPECT_TRUE(Settings::FromJson(LR"({"iconSpacing":99})", Settings{}, parsed) && parsed.iconSpacing == 40) << "iconSpacing clamps upper bound";
    spacing.iconSpacing = 12.5;
    EXPECT_TRUE(Settings::FromJson(spacing.ToJson(), Settings{}, parsed) && parsed.iconSpacing == 12.5) << "iconSpacing survives saving";
}

TEST(DisplaySettingsTest, ExtrasSettings)
{
    Settings defaults, parsed;
    EXPECT_TRUE(defaults.showLaunchpad && defaults.launchpadMaterial == L"bar" && defaults.launchpadLayout == L"window" && defaults.showNowPlaying &&
                defaults.nowPlayingShowPaused && defaults.nowPlayingMotion == L"normal" && defaults.nowPlayingAppMode == L"all" &&
                defaults.nowPlayingApps.empty() && !defaults.showFolderStacks && defaults.folderStackLayout == L"fan" && defaults.folderStackMax == 8 &&
                defaults.folderStacks.empty() && defaults.folderStackFiles.empty())
        << "extras settings have expected defaults";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.showLaunchpad && parsed.showNowPlaying && parsed.nowPlayingShowPaused &&
                parsed.nowPlayingMotion == L"normal" && parsed.nowPlayingAppMode == L"all" && parsed.nowPlayingApps.empty() && !parsed.showFolderStacks &&
                parsed.folderStackLayout == L"fan" && parsed.folderStackMax == 8 && parsed.folderStacks.empty() && parsed.folderStackFiles.empty())
        << "old settings receive extras defaults";

    Settings custom;
    custom.showLaunchpad = false;
    custom.launchpadMaterial = L"tint";
    custom.launchpadLayout = L"fullscreen";
    custom.showNowPlaying = false;
    custom.nowPlayingShowPaused = false;
    custom.nowPlayingMotion = L"vivid";
    custom.nowPlayingAppMode = L"allow";
    custom.nowPlayingApps = {L"spotify.exe", L"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic"};
    custom.showFolderStacks = true;
    custom.folderStackLayout = L"column";
    custom.folderStackMax = 24;
    custom.folderStacks = {L"C:\\Users\\Demo\\Desktop", L"D:\\Projects"};
    custom.folderStackFiles = {L"C:\\Users\\Demo\\Notes.pdf", L"D:\\Deck.pptx"};
    EXPECT_TRUE(Settings::FromJson(custom.ToJson(), Settings{}, parsed) && !parsed.showLaunchpad && parsed.launchpadMaterial == L"tint" &&
                parsed.launchpadLayout == L"fullscreen" && !parsed.showNowPlaying && !parsed.nowPlayingShowPaused && parsed.nowPlayingMotion == L"vivid" &&
                parsed.nowPlayingAppMode == L"allow" && parsed.nowPlayingApps == custom.nowPlayingApps && parsed.showFolderStacks &&
                parsed.folderStackLayout == L"column" && parsed.folderStackMax == 24 && parsed.folderStacks == custom.folderStacks &&
                parsed.folderStackFiles == custom.folderStackFiles)
        << "extras settings survive round trip";

    EXPECT_TRUE(Settings::FromJson(
                    LR"({"launchpadLayout":"bad","launchpadMaterial":"bad","nowPlayingMotion":"bad","nowPlayingAppMode":"bad","folderStackLayout":"bad"})",
                    custom, parsed) &&
                parsed.launchpadMaterial == L"bar" && parsed.launchpadLayout == L"window" && parsed.nowPlayingMotion == L"normal" &&
                parsed.nowPlayingAppMode == L"all" && parsed.folderStackLayout == L"fan")
        << "invalid extras enums normalize to defaults";
    EXPECT_TRUE(Settings::FromJson(LR"({"folderStackMax":1})", Settings{}, parsed) && parsed.folderStackMax == 4) << "folderStackMax clamps lower bound";
    EXPECT_TRUE(Settings::FromJson(LR"({"folderStackMax":99})", Settings{}, parsed) && parsed.folderStackMax == 24) << "folderStackMax clamps upper bound";
    EXPECT_TRUE(Settings::FromJson(LR"({"folderStackMax":"bad","showLaunchpad":"bad","nowPlayingApps":false,"folderStacks":123,"folderStackFiles":123})",
                                   custom, parsed) &&
                parsed.folderStackMax == 24 && !parsed.showLaunchpad && parsed.nowPlayingApps == custom.nowPlayingApps &&
                parsed.folderStacks == custom.folderStacks && parsed.folderStackFiles == custom.folderStackFiles)
        << "malformed extras keys retain fallback values";

    Settings many;
    many.nowPlayingApps.emplace_back(L"  \t\r\n ");
    for (int i = 0; i < 66; ++i)
        many.nowPlayingApps.emplace_back(L" app" + std::to_wstring(i) + L".exe ");
    many.folderStacks.emplace_back(L" \t\r\n\v\f ");
    many.folderStacks.emplace_back(L"\u3000C:\\Keep\u00A0");
    for (int i = 0; i < 35; ++i)
        many.folderStacks.emplace_back(L" D:\\Dir" + std::to_wstring(i) + L" ");
    many.folderStackFiles.emplace_back(L" \t\r\n\v\f ");
    for (int i = 0; i < 35; ++i)
        many.folderStackFiles.emplace_back(L" D:\\Doc" + std::to_wstring(i) + L".pdf ");
    many.Clamp();
    EXPECT_TRUE(many.nowPlayingApps.size() == 64 && many.nowPlayingApps.front() == L"app0.exe" && many.nowPlayingApps.back() == L"app63.exe")
        << "nowPlayingApps trims, drops empty, and caps at 64";
    EXPECT_TRUE(many.folderStacks.size() == 32 && many.folderStacks.front() == L"\u3000C:\\Keep\u00A0" && many.folderStacks.back() == L"D:\\Dir30")
        << "folderStacks trims ASCII whitespace only, drops empty, and caps at 32";
    EXPECT_TRUE(many.folderStackFiles.size() == 32 && many.folderStackFiles.front() == L"D:\\Doc0.pdf" && many.folderStackFiles.back() == L"D:\\Doc31.pdf")
        << "folderStackFiles trims, drops empty, and caps at 32";

    Settings modules;
    EXPECT_EQ(modules.controlRows, std::vector<std::wstring>{L"wide:stage"}) << "controlRows defaults to Stage Manager across a row";
    modules.controlRows = {L" left : darkmode , wifi ,stage", L"bogus:dnd", L"four:dnd,darkmode,nightlight", L"pair", L"right:airplane,hotspot,x,extra"};
    modules.Clamp();
    EXPECT_EQ(modules.controlRows, (std::vector<std::wstring>{L"left:darkmode,,stage", L"four:dnd,,,", L"pair:,", L"right:airplane,hotspot,"}))
        << "controlRows keeps known layouts, their places, known modules once";
    Settings modulesParsed;
    EXPECT_TRUE(Settings::FromJson(modules.ToJson(), Settings{}, modulesParsed) && modulesParsed.controlRows == modules.controlRows &&
                Settings::FromJson(LR"({"controlRows":[]})", Settings{}, modulesParsed) && modulesParsed.controlRows.empty())
        << "controlRows round-trips, empty included";
    EXPECT_TRUE(Settings::FromJson(LR"({"controlModules":["nightlight","stage","dnd","wifi","airplane","stage"]})", Settings{}, modulesParsed) &&
                modulesParsed.controlRows == (std::vector<std::wstring>{L"pair:darkmode,stage", L"pair:dnd,airplane"}))
        << "the list of modules before rows: two tiles a row";
    EXPECT_TRUE(Settings::FromJson(LR"({"controlModules":["stage","dnd","airplane"]})", Settings{}, modulesParsed) &&
                modulesParsed.controlRows == (std::vector<std::wstring>{L"pair:stage,dnd", L"wide:airplane"}))
        << "one left alone takes its row";

    int rowsDrawn = 0;
    const std::vector<ControlPlace> places =
        PlaceControlRows({L"left:stage,darkmode,airplane", L"four:,,,", L"four:dnd,,hotspot,", L"pair:,settings"}, &rowsDrawn);
    ASSERT_EQ(places.size(), 6u);
    EXPECT_EQ(rowsDrawn, 3) << "an empty row is not drawn";
    EXPECT_TRUE(places[0].form == ModuleForm::Tile && places[0].cell == 0 && places[0].span == 2 && places[2].form == ModuleForm::Circle &&
                places[2].cell == 3 && places[2].row == 0)
        << "a full row as laid out";
    EXPECT_TRUE(places[3].id == L"dnd" && places[3].form == ModuleForm::Tile && places[4].id == L"hotspot" && places[4].form == ModuleForm::Tile &&
                places[4].cell == 2 && places[4].row == 1)
        << "two of four places filled close up into two tiles";
    EXPECT_TRUE(places[5].id == L"settings" && places[5].form == ModuleForm::Wide && places[5].span == 4 && places[5].row == 2) << "one alone takes its row";
    const std::vector<ControlPlace> three = PlaceControlRows({L"four:dnd,stage,,airplane"});
    EXPECT_TRUE(three.size() == 3 && three[0].form == ModuleForm::Tile && three[1].form == ModuleForm::Circle && three[2].cell == 3)
        << "three of four: a tile and two buttons";

    Settings deduped;
    deduped.folderStacks = {L"C:\\", L"c:\\\\", L" D:\\Work\\ ", L"d:/work", L"\\\\server\\share\\"};
    deduped.Clamp();
    EXPECT_EQ(deduped.folderStacks, (std::vector<std::wstring>{L"C:\\", L"D:\\Work", L"\\\\server\\share"}))
        << "folderStacks strips non-root trailing slashes and deduplicates case-insensitively";
}

TEST(DisplaySettingsTest, DataDirArgument)
{
    std::wstring dir;
    bool specified = true;
    EXPECT_TRUE(ParseDataDirArgument({L"Atrium.exe", L"--development"}, dir, specified) && !specified && dir.empty())
        << "missing --data-dir leaves specified false";
    EXPECT_TRUE(ParseDataDirArgument({L"Atrium.exe", L"--data-dir", L"C:/temp/foo/../atrium-data/"}, dir, specified) && specified &&
                dir == L"C:\\temp\\atrium-data")
        << "valid drive-rooted --data-dir normalizes";
    EXPECT_TRUE(ParseDataDirArgument({L"Atrium.exe", L"--data-dir", L"\\\\server\\share\\atrium\\"}, dir, specified) && specified &&
                dir == L"\\\\server\\share\\atrium")
        << "valid UNC --data-dir normalizes";
    for (const auto& bad : std::vector<std::vector<std::wstring>>{
             {L"Atrium.exe", L"--data-dir"},
             {L"Atrium.exe", L"--data-dir", L""},
             {L"Atrium.exe", L"--data-dir", L"relative\\data"},
             {L"Atrium.exe", L"--data-dir", L"\\drive_relative"},
             {L"Atrium.exe", L"--data-dir", L"C:drive_relative"},
             {L"Atrium.exe", L"--data-dir", L"\\\\server"},
             {L"Atrium.exe", L"--data-dir", L"\\\\server\\"},
             {L"Atrium.exe", L"--data-dir", L"--development"},
         }) {
        EXPECT_TRUE(!ParseDataDirArgument(bad, dir, specified) && specified && dir.empty()) << "invalid --data-dir is rejected";
    }
}

TEST(DisplaySettingsTest, Displays)
{
    HMONITOR primary = MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY);
    auto* external = reinterpret_cast<HMONITOR>(INT_PTR(2));
    std::vector<DisplayInfo> displays{{primary, L"primary", {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, true},
                                      {external, L"external", {-2560, -200, 0, 1240}, {-2560, -200, 0, 1200}, false}};
    EXPECT_EQ(ResolveDisplay(displays, L"external"), external) << "select an external display with negative coordinates";
    EXPECT_EQ(ResolveDisplay(displays, L"unplugged"), primary) << "disconnected display falls back to system primary";
    displays.pop_back();
    EXPECT_EQ(ResolveDisplay(displays, L"external"), primary) << "unplug falls back without changing the saved ID";
    EXPECT_EQ(ResolveDisplay({}, L"external"), primary) << "empty display list falls back to system primary";
    displays.push_back({external, L"external", {}, {}, false});
    EXPECT_EQ(ResolveDisplay(displays, L"external"), external) << "reconnection restores the selected display";
    const auto actual = ConnectedDisplays();
    EXPECT_FALSE(actual.empty()) << "enumerate connected physical displays";
    for (const DisplayInfo& display : actual)
        EXPECT_TRUE(!display.id.empty() && ResolveDisplay(actual, display.id) == display.monitor) << "enumerated device IDs resolve to their monitor";
}

TEST(DisplaySettingsTest, TaskDistribution)
{
    auto* primary = reinterpret_cast<HMONITOR>(INT_PTR(1));
    auto* external = reinterpret_cast<HMONITOR>(INT_PTR(2));
    HWND first = reinterpret_cast<HWND>(INT_PTR(11));
    HWND second = reinterpret_cast<HWND>(INT_PTR(22));
    auto monitorOf = [&](HWND window) { return window == first ? primary : external; };
    TaskItem pinned, shared, other;
    pinned.key = L"pin";
    pinned.pinned = true;
    pinned.windows = {first};
    pinned.active = pinned.attention = true;
    pinned.badge = 5;
    shared.key = L"shared";
    shared.windows = {first, second};
    shared.active = true;
    other.key = L"external";
    other.windows = {second};
    const std::vector<TaskItem> items{pinned, shared, other};
    const auto all = TaskItemsForDisplay(items, L"all", false, external, first, monitorOf);
    EXPECT_TRUE(all.size() == 3 && all[1].windows.size() == 2) << "all taskbars include all app windows";
    const auto mainItems = TaskItemsForDisplay(items, L"primaryAndWindow", true, primary, first, monitorOf);
    EXPECT_TRUE(mainItems.size() == 3 && mainItems[1].windows.size() == 2) << "primary taskbar includes every app";
    auto local = TaskItemsForDisplay(items, L"primaryAndWindow", false, external, first, monitorOf);
    EXPECT_TRUE(local.size() == 3 && local[0].windows.empty() && !local[0].active && !local[0].attention && local[0].badge == 5)
        << "remote pins stay without running or active indicators, keeping their badge";
    EXPECT_TRUE(local.size() >= 2 && local[1].windows == std::vector<HWND>{second} && !local[1].active) << "window previews only include local windows";
    local = TaskItemsForDisplay(items, L"window", true, primary, first, monitorOf);
    EXPECT_TRUE(local.size() == 2 && local[1].windows == std::vector<HWND>{first} && local[1].active) << "window-only mode also filters the primary taskbar";
    const auto moved = TaskItemsForDisplay(items, L"window", false, external, second, [&](HWND) { return external; });
    EXPECT_TRUE(moved.size() == 3 && moved[0].windows.size() == 1 && moved[1].windows.size() == 2 && moved[1].active)
        << "moving windows across screens updates membership and active state";
    EXPECT_TRUE(items[1].windows.size() == 2 && items[0].active) << "per-display filtering leaves the shared model intact";
}

TEST(DisplaySettingsTest, FullscreenCoverage)
{
    auto* const primary = reinterpret_cast<HMONITOR>(INT_PTR(1));
    auto* const external = reinterpret_cast<HMONITOR>(INT_PTR(2));
    const RECT screen{0, 0, 1920, 1080};
    const RECT leftScreen{-2560, -200, 0, 1240};
    struct Window {
        HMONITOR monitor;
        RECT frame;
        bool maximized = false;
    };
    const Window fullscreen{primary, screen};
    const Window normal{primary, {100, 100, 900, 700}};
    const Window other{external, {-2400, 0, -1000, 900}};
    auto covered = [&](std::initializer_list<Window> windows) {
        return std::ranges::any_of(windows, [&](const Window& window) {
            return WindowCoverOnMonitor(window.monitor, window.frame, window.maximized, primary, screen).value_or(false);
        });
    };
    EXPECT_TRUE(covered({fullscreen})) << "focused full-screen app hides its bar";
    EXPECT_TRUE(covered({other, fullscreen})) << "focus on another monitor must not reveal the full-screen monitor's bar";
    EXPECT_TRUE(covered({{external, leftScreen}, fullscreen})) << "each full-screen monitor hides its own bar independently";
    EXPECT_TRUE(covered({normal, fullscreen})) << "a smaller window opened over a full-screen app keeps its bar hidden";
    EXPECT_TRUE(covered({other, normal, fullscreen})) << "an unrelated foreground monitor does not reveal the bar either";
    EXPECT_FALSE(covered({normal})) << "normal windows alone keep the bar";
    EXPECT_FALSE(covered({other})) << "minimizing or closing the local full-screen app restores its bar";
    EXPECT_TRUE(covered({other, {primary, {0, 0, 1920, 1040}, true}})) << "an inactive maximized local app keeps auto-hide";
    EXPECT_TRUE(covered({{primary, {}}, fullscreen})) << "empty frames do not override a full-screen app";
    const std::optional<bool> negCover = WindowCoverOnMonitor(external, leftScreen, false, external, leftScreen);
    if (!negCover) {
        ADD_FAILURE() << "full-screen detection supports negative display coordinates";
        return;
    }
    EXPECT_TRUE(*negCover) << "full-screen detection supports negative display coordinates";

    const RECT work{0, 0, 1920, 1032};
    const RECT padded{-8, -8, 1928, 1040};
    const RECT borderlessMax{-8, -8, 1928, 1088};
    EXPECT_TRUE(IsFullscreenWindowBounds(screen, screen, screen, work, WS_POPUP, false)) << "unmaximized fullscreen covers monitor";
    EXPECT_TRUE(IsFullscreenWindowBounds(borderlessMax, screen, screen, work, WS_POPUP | WS_MAXIMIZE, true))
        << "Edge F11 fullscreen entered from maximized without caption still counts as fullscreen";
    EXPECT_FALSE(IsFullscreenWindowBounds(screen, screen, screen, screen, WS_OVERLAPPEDWINDOW | WS_MAXIMIZE, true))
        << "ordinary captioned maximized window with full work area is not fullscreen";
    EXPECT_FALSE(IsFullscreenWindowBounds(padded, work, screen, work, WS_OVERLAPPEDWINDOW | WS_MAXIMIZE, true))
        << "captioned maximized window bounded by work area is not fullscreen";
    EXPECT_TRUE(IsFullscreenWindowBounds(screen, screen, screen, work, WS_OVERLAPPEDWINDOW | WS_MAXIMIZE, true))
        << "window extending past reduced work area with full extended frame is fullscreen";
    const RECT inset1{1, 1, 1919, 1079};
    EXPECT_TRUE(IsFullscreenWindowBounds(screen, inset1, screen, work, WS_OVERLAPPEDWINDOW | WS_MAXIMIZE, true))
        << "Win10 DWM 1px extended-frame inset on fullscreen Chromium/Electron app still counts as fullscreen";
    EXPECT_FALSE(IsFullscreenWindowBounds(screen, screen, screen, screen, WS_POPUP | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MAXIMIZE, true))
        << "maximized custom-chrome app (e.g. Word OpusApp without WS_CAPTION) with full work area is not fullscreen (#326)";
    EXPECT_FALSE(IsFullscreenWindowBounds(padded, work, screen, work, WS_POPUP | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MAXIMIZE, true))
        << "maximized custom-chrome app bounded by work area is not fullscreen (#326)";
    EXPECT_FALSE(IsFullscreenWindowBounds(normal.frame, normal.frame, screen, work, WS_OVERLAPPEDWINDOW, false)) << "normal window does not cover monitor";

    const RECT left{0, 0, 960, 1080};
    const RECT right{960, 0, 1920, 1080};
    const RECT gapRight{965, 0, 1920, 1080};
    EXPECT_TRUE(IsTile(left, screen, 8) && IsTile({960, 540, 1920, 1080}, screen, 8)) << "halves and quarters are tiles";
    EXPECT_TRUE(!IsTile({100, 100, 900, 700}, screen, 8) && !IsTile({-500, 0, 960, 1080}, screen, 8)) << "floating or off-screen windows are not tiles";
    EXPECT_TRUE(TilesFill({left, right}, screen, 8) && TilesFill({left, gapRight}, screen, 8)) << "two snapped halves fill the screen, a seam allowed";
    EXPECT_TRUE(!TilesFill({left}, screen, 8) && !TilesFill({left, {1200, 0, 1920, 1080}}, screen, 8)) << "a half or a gap leaves the screen open";
    EXPECT_TRUE(TilesFill({left, {960, 0, 1920, 540}, {960, 540, 1920, 1080}}, screen, 8)) << "a half and two quarters fill the screen";
    EXPECT_TRUE(TilesFill({{-2560, -200, -1280, 1240}, {-1280, -200, 0, 1240}}, leftScreen, 8)) << "tiles support negative display coordinates";

    EXPECT_TRUE(AtDisplayEdge(BarEdge::Bottom, {960, 1079}, screen) && AtDisplayEdge(BarEdge::Bottom, {960, 1078}, screen))
        << "the local bottom edge can still reveal the bar";
    EXPECT_TRUE(!AtDisplayEdge(BarEdge::Bottom, {960, 1080}, screen) && !AtDisplayEdge(BarEdge::Bottom, {960, 1600}, screen))
        << "a lower display must not repeatedly reveal the upper display's bar";
    EXPECT_TRUE(!AtDisplayEdge(BarEdge::Bottom, {1920, 1079}, screen) && !AtDisplayEdge(BarEdge::Bottom, {960, 1077}, screen))
        << "another display or a point above the edge does not reveal the bar";
    EXPECT_TRUE(AtDisplayEdge(BarEdge::Top, {960, 0}, screen) && AtDisplayEdge(BarEdge::Top, {960, 1}, screen) &&
                !AtDisplayEdge(BarEdge::Top, {960, 2}, screen) && !AtDisplayEdge(BarEdge::Top, {960, -1}, screen))
        << "top edge reveal covers only its two-pixel strip inside the display";
    EXPECT_TRUE(AtDisplayEdge(BarEdge::Left, {0, 540}, screen) && AtDisplayEdge(BarEdge::Left, {1, 540}, screen) &&
                !AtDisplayEdge(BarEdge::Left, {2, 540}, screen) && !AtDisplayEdge(BarEdge::Left, {-1, 540}, screen))
        << "left edge reveal covers only its two-pixel strip inside the display";
    EXPECT_TRUE(AtDisplayEdge(BarEdge::Right, {1919, 540}, screen) && AtDisplayEdge(BarEdge::Right, {1918, 540}, screen) &&
                !AtDisplayEdge(BarEdge::Right, {1917, 540}, screen) && !AtDisplayEdge(BarEdge::Right, {1920, 540}, screen))
        << "right edge reveal covers only its two-pixel strip inside the display";
    EXPECT_TRUE(AtDisplayEdge(BarEdge::Bottom, {-1280, 1239}, leftScreen) && AtDisplayEdge(BarEdge::Left, {-2560, 500}, leftScreen) &&
                AtDisplayEdge(BarEdge::Right, {-1, 500}, leftScreen) && !AtDisplayEdge(BarEdge::Right, {0, 500}, leftScreen) &&
                AtDisplayEdge(BarEdge::Top, {-1280, -200}, leftScreen))
        << "edge reveal supports negative display coordinates without spilling onto neighbours";

    // Follow-mode summon margins: 4px to arm, 16px hysteresis once armed.
    EXPECT_TRUE(FollowEdgeMargin(false) == 4 && FollowEdgeMargin(true) == 16) << "follow edge hysteresis margins are 4px arm and 16px hold";
    EXPECT_TRUE(!AtDisplayEdge(BarEdge::Bottom, {960, 1077}, screen) && AtDisplayEdge(BarEdge::Bottom, {960, 1076}, screen, FollowEdgeMargin(false)) &&
                !AtDisplayEdge(BarEdge::Bottom, {960, 1075}, screen, FollowEdgeMargin(false)))
        << "4px margin arms follow summon where 2px does not";
    EXPECT_TRUE(AtDisplayEdge(BarEdge::Bottom, {960, 1064}, screen, FollowEdgeMargin(true)) &&
                !AtDisplayEdge(BarEdge::Bottom, {960, 1063}, screen, FollowEdgeMargin(true)) &&
                !AtDisplayEdge(BarEdge::Bottom, {960, 1080}, screen, FollowEdgeMargin(true)))
        << "16px hold margin tolerates pointer jitter inside the display without spilling outside";
    EXPECT_TRUE(AtDisplayEdge(BarEdge::Top, {960, 3}, screen, 4) && !AtDisplayEdge(BarEdge::Top, {960, 4}, screen, 4) &&
                AtDisplayEdge(BarEdge::Top, {960, 15}, screen, 16) && !AtDisplayEdge(BarEdge::Top, {960, 16}, screen, 16) &&
                AtDisplayEdge(BarEdge::Left, {3, 540}, screen, 4) && AtDisplayEdge(BarEdge::Left, {15, 540}, screen, 16) &&
                AtDisplayEdge(BarEdge::Right, {1916, 540}, screen, 4) && AtDisplayEdge(BarEdge::Right, {1904, 540}, screen, 16))
        << "explicit edge margins work across all four screen edges";

    EXPECT_GE(FollowEdgeMargin(false, true, 1.0f), 6);
    EXPECT_GE(FollowEdgeMargin(false, true, 2.0f), 12);
    EXPECT_GE(FollowEdgeMargin(true, true, 1.0f), 12);
    EXPECT_GE(FollowEdgeMargin(true, true, 2.0f), 24);
}

TEST(DisplaySettingsTest, TaskbarReshowGuard)
{
    TaskbarReshowGuard guard;
    EXPECT_FALSE(guard.ShouldBackOff(1000)) << "fresh guard does not back off";
    for (ULONGLONG i = 0; i < 7; ++i)
        EXPECT_TRUE(!guard.Record(1000 + i * 200) && !guard.ShouldBackOff(1000 + i * 200)) << "seven rapid re-shows do not trip backoff";
    EXPECT_TRUE(guard.Record(2900) && guard.ShouldBackOff(2900)) << "eighth re-show within 2000ms trips backoff";
    EXPECT_TRUE(guard.ShouldBackOff(7899) && !guard.ShouldBackOff(7900)) << "backoff lasts 5000ms";
    EXPECT_TRUE(!guard.Record(3000) && !guard.ShouldBackOff(7900)) << "events during backoff do not extend the 5000ms window";
    for (ULONGLONG i = 0; i < 7; ++i)
        EXPECT_FALSE(guard.Record(7900 + i * 100)) << "guard recovers cleanly after backoff expires";
    EXPECT_TRUE(guard.Record(8600) && guard.ShouldBackOff(8600)) << "eight more rapid re-shows after recovery trip backoff again";
    guard.Reset();
    EXPECT_FALSE(guard.ShouldBackOff(8601)) << "explicit Reset clears active backoff immediately";
    for (ULONGLONG i = 0; i < 7; ++i)
        EXPECT_FALSE(guard.Record(9000 + i * 350)) << "spread-out re-shows stay below threshold";
    EXPECT_TRUE(!guard.Record(12000) && !guard.ShouldBackOff(12000)) << "evicting events older than 2000ms avoids false trip";
}

TEST(DisplaySettingsTest, NotificationLayout)
{
    const RECT work{0, 0, 1920, 1040};
    const auto single = notification::TopRightLayout(work, 1, 384, 112, 10, 12, 1);
    const auto burst = notification::TopRightLayout(work, 1, 384, 112, 10, 12, 5);
    EXPECT_TRUE(single.rect.right == 1908 && single.rect.top == 12) << "popup stays at the primary work area's top right";
    EXPECT_TRUE(EqualRect(&single.rect, &burst.rect)) << "new arrivals do not resize or move the popup viewport";
    EXPECT_EQ(burst.contentHeight, 5 * 112 + 4 * 10) << "all notifications have full-height slots separated by gaps";
    const float oldTop = notification::CardTop(0, 112, 10, 0);
    const float newTop = notification::CardTop(1, 112, 10, 0);
    const float moving = motion::Approach(oldTop, newTop, 16, 16);
    EXPECT_TRUE(oldTop == 0 && newTop == 122 && moving > oldTop && moving < newTop) << "a new top notification makes existing cards animate down";
    EXPECT_EQ(notification::CardTop(2, 112, 10, 122), 122.f) << "overflow scrolls older notifications upward into view";
    const auto many = notification::TopRightLayout(work, 1, 384, 112, 10, 12, 50);
    EXPECT_TRUE(many.contentHeight > many.viewHeight && many.rect.bottom <= work.bottom) << "notification bursts stay inside the work area and can scroll";
    const RECT negative{-2560, -200, 0, 1200};
    const auto scaled = notification::TopRightLayout(negative, 1.5f, 384, 112, 10, 12, 2);
    EXPECT_TRUE(scaled.rect.right == -18 && scaled.rect.top == -182 && scaled.rect.right - scaled.rect.left == 576)
        << "top-right placement supports negative coordinates and monitor DPI";
    const RECT tiny{0, 40, 320, 220};
    const auto narrow = notification::TopRightLayout(tiny, 2, 384, 112, 10, 12, 3);
    EXPECT_TRUE(narrow.rect.left >= tiny.left && narrow.rect.top >= tiny.top && narrow.rect.right <= tiny.right && narrow.rect.bottom <= tiny.bottom)
        << "tiny or highly scaled work areas clamp the notification viewport";

    const float controls = 44 + 10; // existing centre capsule and card gap
    const auto centre = notification::TopRightLayout(work, 1, 384, 112, 10, 12, 5, controls);
    EXPECT_TRUE(EqualRect(&centre.rect, &burst.rect)) << "the bell's notification centre uses the same top-right corner as popup notifications";
    EXPECT_TRUE(centre.contentTop == controls && centre.viewHeight + centre.contentTop == burst.viewHeight)
        << "the centre reserves visible controls above its list without leaving the primary work area";
    EXPECT_TRUE(centre.contentHeight == burst.contentHeight && burst.contentTop == 0)
        << "the notification centre shows every card while popup spacing stays unchanged";
    EXPECT_TRUE(centre.contentTop + notification::CardTop(0, 112, 10, 0) == controls &&
                centre.contentTop + notification::CardTop(1, 112, 10, 0) == controls + 122)
        << "the centre's newest notification starts below its controls and older notifications follow downward";
    const auto emptyCentre = notification::TopRightLayout(work, 1, 384, 112, 10, 12, 0, controls);
    EXPECT_TRUE(EqualRect(&emptyCentre.rect, &centre.rect) && emptyCentre.contentHeight == 0 && emptyCentre.contentTop == controls)
        << "an empty notification centre keeps its controls at the top-right corner";
    const auto longCentre = notification::TopRightLayout(work, 1, 384, 112, 10, 12, 50, controls);
    EXPECT_TRUE(longCentre.contentHeight > longCentre.viewHeight && longCentre.rect.bottom <= work.bottom)
        << "long centre lists scroll below the fixed top-right controls";
    const auto scaledCentre = notification::TopRightLayout(negative, 1.5f, 384, 112, 10, 12, 2, controls);
    EXPECT_TRUE(EqualRect(&scaledCentre.rect, &scaled.rect) && scaledCentre.contentTop == controls)
        << "the notification centre shares the popup's negative-coordinate and DPI placement";

    const auto topLeft = notification::CornerLayout(work, 1, 384, 112, 10, 12, 1, 0, true, false);
    EXPECT_TRUE(topLeft.rect.left == 12 && topLeft.rect.top == 12 && topLeft.rect.right == 396) << "the top left corner mirrors the top right one";
    const auto bottomRight = notification::CornerLayout(work, 1, 384, 112, 10, 12, 5, controls, false, true);
    EXPECT_TRUE(EqualRect(&bottomRight.rect, &burst.rect) && bottomRight.contentTop == 0 && bottomRight.viewHeight == centre.viewHeight)
        << "a bottom corner's centre keeps its controls below the cards, in the same room";
    const auto bottomLeft = notification::CornerLayout(negative, 1.5f, 384, 112, 10, 12, 2, 0, true, true);
    EXPECT_TRUE(bottomLeft.rect.left == -2542 && bottomLeft.rect.bottom == 1182 && bottomLeft.rect.right - bottomLeft.rect.left == 576)
        << "the bottom left corner supports negative coordinates and monitor DPI";
}

TEST(DisplaySettingsTest, ClearShortcutFollowsBellAndKeepsListScrollable)
{
    RECT work{0, 0, 3200, 2000};
    const RECT bell{2380, 1840, 2490, 1975};
    const RECT button = notification::AtBell({1492, 1741, 1708, 1813}, bell, work, BarEdge::Bottom, 27);
    EXPECT_EQ(button.left + button.right, bell.left + bell.right);
    EXPECT_EQ(button.bottom, 1813);
    const RECT column{2309, 27, 3173, 1973};
    EXPECT_TRUE(notification::ReserveQuickClear(work, column, button, false, 374, 27));
    EXPECT_EQ(work.bottom, button.top);
    const auto many = notification::TopRightLayout(work, 2.25f, 384, 112, 10, 12, 50, 54);
    EXPECT_EQ(many.rect.bottom, button.top - 27);
    EXPECT_GT(many.contentHeight, many.viewHeight);

    work.bottom = 2000;
    EXPECT_FALSE(notification::ReserveQuickClear(work, column, button, true, 374, 27));
    EXPECT_EQ(work.top, 0);
    const RECT secondary{-1920, -100, 0, 980};
    const auto side = notification::AtBell({-1850, 420, -1706, 468}, {-1920, 935, -1860, 979}, secondary, BarEdge::Left, 18);
    EXPECT_EQ(side.bottom, 962);
    EXPECT_TRUE(notification::ReserveQuickClear(work, column, side, false, 374, 18));
    EXPECT_EQ(work.bottom, 2000);
    const auto top = notification::AtBell({400, 110, 496, 142}, {0, 0, 48, 48}, work, BarEdge::Top, 12);
    EXPECT_EQ(top.left, 12);
    EXPECT_EQ(top.top, 110);
}

TEST(DisplaySettingsTest, NotificationQuietState)
{
    const QUERY_USER_NOTIFICATION_STATE states[] = {
        QUNS_ACCEPTS_NOTIFICATIONS, QUNS_APP, QUNS_BUSY, QUNS_RUNNING_D3D_FULL_SCREEN, QUNS_PRESENTATION_MODE, QUNS_NOT_PRESENT, QUNS_QUIET_TIME,
    };
    for (QUERY_USER_NOTIFICATION_STATE s : states) {
        for (int mask = 0; mask < 16; ++mask) {
            const bool ours = (mask & 1) != 0;
            const bool fs = (mask & 2) != 0;
            const bool opt = (mask & 4) != 0;
            const bool game = (mask & 8) != 0;
            const bool allowFs = !fs || (opt && !game);
            const bool expected = ((s == QUNS_QUIET_TIME && ours) || s == QUNS_ACCEPTS_NOTIFICATIONS || s == QUNS_APP || s == QUNS_BUSY) && allowFs;
            EXPECT_EQ(notification::AcceptsNotificationPopup(s, ours, fs, opt, game), expected) << "notification quiet-state decision matches rule";
        }
    }
}

TEST(DisplaySettingsTest, WidgetStacking)
{
    const RECT mon1{0, 0, 2560, 1440};
    const RECT mon2{2560, 0, 6400, 2160};
    const RECT both{0, 0, 6400, 2160};
    const StackWindow bar = MakeStackWin(1, L"AtriumBar", mon1, false, true);
    const StackWindow progman = MakeStackWin(2, L"Progman", both, false);
    const StackWindow bambu = MakeStackWin(3, L"BambuStudio", mon1);
    const StackWindow aux = MakeStackWin(4, L"WorkerW", mon1, false);
    StackWindow defViewW = MakeStackWin(5, L"WorkerW", both, false);
    defViewW.hasDefView = true;
    StackWindow menu = MakeStackWin(6, L"AtriumMenu", mon2, false);
    StackWindow widget = MakeStackWin(7, L"AtriumWidget", mon1, false);
    menu.ours = widget.ours = widget.widget = true;

    EXPECT_EQ(ComputeWidgetStackPlan({bar, bambu, progman}, mon1, bambu.hwnd, false, false).after, bambu.hwnd) << "normal: below app";
    auto p = ComputeWidgetStackPlan({bar, aux, bambu, progman}, mon1, progman.hwnd, false, false);
    EXPECT_TRUE(p.after == bambu.hwnd && !p.showDesktop) << "#145: helper WorkerW + desktop fg stays below app";
    EXPECT_EQ(ComputeWidgetStackPlan({bar, aux, bambu, progman}, mon1, menu.hwnd, true, false).after, bambu.hwnd) << "#145: helper WorkerW + ours fg";
    const StackWindow borderless = MakeStackWin(8, L"Borderless", RECT{100, 100, 300, 300}, false);
    EXPECT_EQ(ComputeWidgetStackPlan({bar, borderless, progman}, mon1, progman.hwnd, false, false).after, borderless.hwnd) << "captionless >=64x64";
    StackWindow tiny = MakeStackWin(9, L"Tiny", RECT{10, 10, 42, 42}, false);
    EXPECT_EQ(ComputeWidgetStackPlan({bar, tiny, progman}, mon1, progman.hwnd, false, false).lowestApp, nullptr) << "tiny untitled ignored";
    tiny.hasTitle = true;
    EXPECT_EQ(ComputeWidgetStackPlan({bar, tiny, progman}, mon1, progman.hwnd, false, false).after, tiny.hwnd) << "tiny titled counted";
    const std::vector<HWND> barOnly{bar.hwnd};
    p = ComputeWidgetStackPlan({bar, progman, bambu}, mon1, progman.hwnd, false, false);
    EXPECT_TRUE(p.showDesktop && p.topmostFloor && p.after == HWND_TOP && p.topmostAnchors == barOnly) << "Win+D Progman fg lifts on smaller monitor";
    p = ComputeWidgetStackPlan({bar, defViewW, bambu}, mon1, defViewW.hwnd, false, false);
    EXPECT_TRUE(p.showDesktop && p.topmostFloor && p.after == HWND_TOP && p.topmostAnchors == barOnly) << "Win+D DefView WorkerW fg lifts on smaller monitor";
    p = ComputeWidgetStackPlan({bar, progman, bambu}, mon1, widget.hwnd, true, true);
    EXPECT_TRUE(p.showDesktop && p.topmostFloor && p.after == HWND_TOP && p.topmostAnchors == barOnly) << "wasShowDesktop kept while fg is ours";
    EXPECT_FALSE(ComputeWidgetStackPlan({bar, progman, bambu}, mon1, bambu.hwnd, false, true).showDesktop) << "wasShowDesktop exits on app";
    EXPECT_FALSE(ComputeWidgetStackPlan({bar, progman, bambu}, mon1, menu.hwnd, true, false).showDesktop) << "Explorer restart race";
    EXPECT_EQ(ComputeWidgetStackPlan({bar, progman}, mon1, progman.hwnd, false, false).after, HWND_TOP) << "only topmost above desktop";
    EXPECT_EQ(ComputeWidgetStackPlan({bar, bambu}, mon1, bambu.hwnd, false, false).after, bambu.hwnd) << "no host with app";
    EXPECT_EQ(ComputeWidgetStackPlan({bar, widget}, mon1, nullptr, false, false).after, HWND_BOTTOM) << "no host no app -> HWND_BOTTOM";
    const StackWindow appMon2 = MakeStackWin(10, L"OtherMonApp", mon2);
    EXPECT_FALSE(ComputeWidgetStackPlan({bar, appMon2, progman}, mon1, appMon2.hwnd, false, false).lowestApp) << "two monitors independent";
}

TEST(DisplaySettingsTest, WidgetStacking251)
{
    const RECT mon1{0, 0, 2560, 1440};
    const RECT mon2{2560, 0, 6400, 2160};
    const RECT both{0, 0, 6400, 2160};
    const StackWindow bar = MakeStackWin(1, L"AtriumBar", mon1, false, true);
    const StackWindow bambu = MakeStackWin(3, L"BambuStudio", mon1);
    const StackWindow aux = MakeStackWin(4, L"WorkerW", mon1, false);
    const StackWindow progmanNoDefView = MakeStackWin(2, L"Progman", both, false);
    const StackWindow tray = MakeStackWin(22, L"Shell_TrayWnd", mon1, false, true);
    const StackWindow chrome = MakeStackWin(23, L"Chrome_WidgetWin_1", mon1);
    const StackWindow appMon2 = MakeStackWin(10, L"OtherMonApp", mon2);
    StackWindow progmanDefView = MakeStackWin(20, L"Progman", both, false);
    StackWindow defViewW = MakeStackWin(5, L"WorkerW", both, false);
    progmanDefView.hasDefView = defViewW.hasDefView = true;
    StackWindow widget = MakeStackWin(7, L"AtriumWidget", mon1, false, true);
    StackWindow sentinel{reinterpret_cast<HWND>(21), L"AtriumWidgetsLayerHelper", {}};
    widget.ours = widget.widget = sentinel.sentinel = true;
    const std::vector<HWND> barOnly{bar.hwnd};

    // 1. Win11 25H2 Win+D all apps minimized (#251): sentinel detects raised desktop regardless of fg.
    auto checkWinD = [&](HWND fg, bool ours, const char* msg) {
        const auto p = ComputeWidgetStackPlan({bar, progmanDefView, sentinel}, mon1, fg, ours, false);
        EXPECT_TRUE(p.desktopRaised && p.showDesktop && p.topmostFloor && p.topmostAnchors == barOnly) << msg;
    };
    checkWinD(progmanDefView.hwnd, false, "#251 Win+D fg=Progman");
    checkWinD(tray.hwnd, false, "#251 Win+D fg=Shell_TrayWnd");
    checkWinD(nullptr, false, "#251 Win+D fg=null");
    checkWinD(widget.hwnd, true, "#251 Win+D fg=widget");
    // 2-5. Normal w/ sentinel, 23H2 split WorkerW, app opens above raised desktop, exit transition race.
    auto p = ComputeWidgetStackPlan({bar, sentinel, progmanDefView}, mon1, progmanDefView.hwnd, false, false);
    EXPECT_TRUE(!p.desktopRaised && !p.showDesktop && !p.topmostFloor && p.after == HWND_TOP) << "normal no apps with sentinel above desktop";
    p = ComputeWidgetStackPlan({bar, defViewW, bambu, sentinel, aux, progmanNoDefView}, mon1, defViewW.hwnd, false, false);
    EXPECT_TRUE(p.desktopHost == defViewW.hwnd && p.desktopRaised && p.showDesktop && p.topmostFloor) << "23H2 split WorkerW DefView first";
    p = ComputeWidgetStackPlan({bar, progmanNoDefView, defViewW, bambu, sentinel}, mon1, defViewW.hwnd, false, false);
    EXPECT_TRUE(p.desktopHost == defViewW.hwnd && p.desktopRaised && p.showDesktop && p.topmostFloor) << "23H2 split WorkerW Progman before DefView";
    p = ComputeWidgetStackPlan({bar, chrome, progmanDefView, bambu, sentinel}, mon1, chrome.hwnd, false, true);
    EXPECT_TRUE(p.desktopRaised && !p.showDesktop && !p.topmostFloor && p.after == chrome.hwnd) << "app opens above raised desktop";
    p = ComputeWidgetStackPlan({bar, progmanDefView, bambu, sentinel}, mon1, bambu.hwnd, false, true);
    EXPECT_TRUE(p.desktopRaised && !p.showDesktop && !p.topmostFloor && p.after == bambu.hwnd) << "exit race fg app below raised desktop";
    // 6-8. topmostAnchors order/filter, multi-monitor Win+D, the anchor is whatever is right above the desktop.
    const StackWindow uiAccessWin = MakeStackWin(30, L"UIAccess", mon1, false, true);
    const StackWindow barInput = MakeStackWin(32, L"AtriumBar", mon1, false, true);
    const StackWindow pipWin = MakeStackWin(33, L"PiP", mon1, false, true);
    StackWindow barVisual = MakeStackWin(31, L"AtriumBarVisual", mon1, false, true);
    StackWindow cloakedTop = MakeStackWin(34, L"CloakedTop", mon1, false, true);
    StackWindow hiddenTop = MakeStackWin(35, L"HiddenTop", mon1, false, true);
    barVisual.clickThrough = cloakedTop.cloaked = true;
    hiddenTop.visible = false;
    p = ComputeWidgetStackPlan({uiAccessWin, barVisual, barInput, pipWin, cloakedTop, hiddenTop, widget, progmanDefView, sentinel}, mon1, progmanDefView.hwnd,
                               false, false);
    EXPECT_EQ(p.topmostAnchors, (std::vector<HWND>{pipWin.hwnd, barInput.hwnd, barVisual.hwnd, uiAccessWin.hwnd})) << "topmostAnchors order and filter";
    p = ComputeWidgetStackPlan({bar, appMon2, progmanDefView, sentinel}, mon1, appMon2.hwnd, false, false);
    EXPECT_TRUE(!p.topmostFloor && p.after == appMon2.hwnd) << "Win+D, fg an app on mon2: no topmost band, right above the desktop";
    StackWindow iconicApp = MakeStackWin(40, L"IconicApp", mon1);
    StackWindow toolWin = MakeStackWin(41, L"ToolWin", mon1, false);
    iconicApp.iconic = toolWin.toolwindow = true;
    p = ComputeWidgetStackPlan({bar, iconicApp, toolWin, aux, progmanDefView}, mon1, progmanDefView.hwnd, false, false);
    EXPECT_TRUE(!p.desktopRaised && !p.showDesktop && p.after == aux.hwnd) << "right above the desktop, whatever the window above it is";
}

// Minimizing / restoring windows: the widgets stay right above the desktop host, never over any window.
TEST(DisplaySettingsTest, ShowDesktopRestoresBothWidgets)
{
    // Real, off-screen tool windows. Simulate the shell hiding one widget and minimizing the other.
    struct TestWidget {
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, -30000, -30000, 16, 16, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
        TestWidget() = default;
        TestWidget(const TestWidget&) = delete;
        TestWidget& operator=(const TestWidget&) = delete;
        TestWidget(TestWidget&&) = delete;
        TestWidget& operator=(TestWidget&&) = delete;
        ~TestWidget() { DestroyWindow(hwnd); }
    } hidden, minimized;
    ASSERT_NE(hidden.hwnd, nullptr);
    ASSERT_NE(minimized.hwnd, nullptr);
    ShowWindow(minimized.hwnd, SW_SHOWMINNOACTIVE);
    const std::vector<HWND> widgets{hidden.hwnd, minimized.hwnd};
    const auto snapshot = CollectStackSnapshot(widgets);
    EXPECT_TRUE(std::ranges::any_of(snapshot, [&](const StackWindow& w) { return w.hwnd == hidden.hwnd && w.widget && !w.visible; }));

    WidgetStackPlan plan;
    plan.showDesktop = plan.topmostFloor = true;
    DWORD error = 0;
    bool restored = false;
    ApplyWidgetZOrder(widgets, plan, nullptr, error, &restored);
    EXPECT_EQ(error, 0u);
    EXPECT_TRUE(restored);
    for (HWND hw : widgets) {
        EXPECT_TRUE(IsWindowVisible(hw));
        EXPECT_FALSE(IsIconic(hw));
        EXPECT_NE(GetWindowLongPtrW(hw, GWL_EXSTYLE) & WS_EX_TOPMOST, 0);
    }

    plan.showDesktop = plan.topmostFloor = false;
    plan.after = HWND_TOP;
    ApplyWidgetZOrder(widgets, plan, nullptr, error);
    EXPECT_EQ(error, 0u);
    for (HWND hw : widgets)
        EXPECT_EQ(GetWindowLongPtrW(hw, GWL_EXSTYLE) & WS_EX_TOPMOST, 0);
}

TEST(DisplaySettingsTest, WidgetStackingMinimize)
{
    const RECT mon1{0, 0, 2560, 1440};
    const StackWindow bar = MakeStackWin(1, L"AtriumBar", mon1, false, true);
    StackWindow progman = MakeStackWin(20, L"Progman", mon1, false);
    StackWindow sentinel{reinterpret_cast<HWND>(21), L"AtriumWidgetsLayerHelper", {}};
    progman.hasDefView = sentinel.sentinel = true;
    StackWindow chrome = MakeStackWin(23, L"Chrome_WidgetWin_1", mon1);
    StackWindow tool = MakeStackWin(24, L"ToolApp", mon1);
    StackWindow restoring = chrome;
    StackWindow owned = MakeStackWin(25, L"OwnedApp", mon1);
    StackWindow hiddenTop = MakeStackWin(26, L"HiddenTop", mon1, false, true);
    tool.toolwindow = owned.owned = restoring.iconic = true;
    hiddenTop.visible = false;

    // Restoring from the strip: the foreground app is still iconic. Not Show desktop (log of 2026-11-30 11:37).
    auto p = ComputeWidgetStackPlan({bar, progman, restoring, sentinel}, mon1, restoring.hwnd, false, true);
    EXPECT_TRUE(!p.showDesktop && !p.topmostFloor && p.after == HWND_TOP) << "restoring app in front: no topmost band";
    p = ComputeWidgetStackPlan({bar, chrome, tool, sentinel, progman}, mon1, progman.hwnd, false, false);
    EXPECT_TRUE(!p.topmostFloor && p.after == tool.hwnd) << "tool window left on screen stays above the widgets";
    p = ComputeWidgetStackPlan({bar, owned, sentinel, progman}, mon1, progman.hwnd, false, false);
    EXPECT_TRUE(!p.topmostFloor && p.after == owned.hwnd) << "owned window left on screen stays above the widgets";
    // A hidden topmost window is never the anchor (the widget would become topmost).
    p = ComputeWidgetStackPlan({hiddenTop, chrome, sentinel, progman}, mon1, chrome.hwnd, false, false);
    EXPECT_TRUE(p.after == chrome.hwnd && p.aboveDesktop == std::vector<HWND>{chrome.hwnd}) << "hidden topmost window ends the candidates";
}

TEST(DisplaySettingsTest, WidgetRestackFilteringAndNoOpOrder)
{
    const RECT mon1{0, 0, 2560, 1440};
    const StackWindow bar = MakeStackWin(1, L"AtriumBar", mon1, false, true);
    StackWindow notepad = MakeStackWin(2, L"Notepad", mon1);
    StackWindow popup = MakeStackWin(3, L"Microsoft.UI.Content.PopupWindowSiteBridge", mon1);
    popup.owned = true;
    StackWindow widget = MakeStackWin(4, L"AtriumSurface", mon1);
    widget.widget = true;
    StackWindow progman = MakeStackWin(5, L"Progman", mon1, false);
    StackWindow sentinel{reinterpret_cast<HWND>(6), L"AtriumWidgetsLayerHelper", {}};
    progman.hasDefView = sentinel.sentinel = true;

    // #325: transient owned popups, tool windows, topmost windows, click-through layers, and Atrium's own windows do not retrigger Restack on
    // SHOW/HIDE/UNCLOAKED.
    EXPECT_FALSE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_SHOW, false, false, false, true, false)) << "owned WinUI popup SHOW must not trigger restack";
    EXPECT_FALSE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_HIDE, false, false, true, false, false)) << "tool window HIDE must not trigger restack";
    EXPECT_FALSE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_UNCLOAKED, false, true, false, false, false))
        << "topmost window UNCLOAKED must not trigger restack";
    EXPECT_FALSE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_SHOW, false, false, false, false, true))
        << "click-through overlay SHOW must not trigger restack";
    EXPECT_FALSE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_SHOW, true, false, false, false, false)) << "our own window SHOW ignored";
    EXPECT_TRUE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_SHOW, false, false, false, false, false)) << "top-level app window SHOW triggers restack";
    EXPECT_TRUE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_CLOAKED, false, false, false, false, false)) << "top-level app window CLOAKED triggers restack";
    EXPECT_TRUE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_SHOW, false, false, true, false, false, true))
        << "toolwindow SHOW while in show-desktop triggers restack";
    EXPECT_FALSE(ShouldWidgetWinEventTriggerRestack(EVENT_OBJECT_SHOW, false, false, false, false, true, true))
        << "click-through layer SHOW in show-desktop still ignored";
    EXPECT_TRUE(ShouldWidgetWinEventTriggerRestack(EVENT_SYSTEM_FOREGROUND, false, false, false, true, false)) << "foreground switch still triggers restack";

    // alreadyOrdered avoids redundant SetWindowPos churn when widgets already sit directly above Progman.
    const auto ordered = ComputeWidgetStackPlan({bar, notepad, popup, widget, progman, sentinel}, mon1, notepad.hwnd, false, false);
    EXPECT_TRUE(ordered.alreadyOrdered && ordered.sentinelAtBottom) << "widgets between apps/popups and Progman need no restack";

    const auto aboveApp = ComputeWidgetStackPlan({bar, widget, notepad, progman, sentinel}, mon1, notepad.hwnd, false, false);
    EXPECT_FALSE(aboveApp.alreadyOrdered) << "widget above app requires restack";

    const auto belowDesktop = ComputeWidgetStackPlan({bar, notepad, progman, widget, sentinel}, mon1, notepad.hwnd, false, false);
    EXPECT_FALSE(belowDesktop.alreadyOrdered) << "widget below Progman requires restack";

    StackWindow topmostWidget = widget;
    topmostWidget.topmost = true;
    const auto wrongTopmost = ComputeWidgetStackPlan({bar, notepad, topmostWidget, progman, sentinel}, mon1, notepad.hwnd, false, false);
    EXPECT_FALSE(wrongTopmost.alreadyOrdered) << "topmost widget during normal mode requires restack";
}

TEST(DisplaySettingsTest, WidgetLocationSettingsRoundTrip)
{
    Settings defaults, parsed;
    EXPECT_EQ(defaults.widgetLocationMode, L"auto") << "widgetLocationMode defaults to auto";
    EXPECT_TRUE(Settings::FromJson(LR"({})", Settings{}, parsed) && parsed.widgetLocationMode == L"auto" && parsed.widgetLocationCity.empty())
        << "empty JSON keeps auto location default";

    Settings manual;
    manual.widgetLocationMode = L"manual";
    manual.widgetLocationCountry = L"China";
    manual.widgetLocationRegion = L"Jiangsu";
    manual.widgetLocationCity = L"Nanjing";
    manual.widgetLocationCoords = L"32.0603,118.7969";
    manual.widgetLocationTimezone = L"China Standard Time";
    ASSERT_TRUE(Settings::FromJson(manual.ToJson(), Settings{}, parsed)) << "manual location JSON parses";
    EXPECT_EQ(parsed.widgetLocationMode, L"manual");
    EXPECT_EQ(parsed.widgetLocationCountry, L"China");
    EXPECT_EQ(parsed.widgetLocationRegion, L"Jiangsu");
    EXPECT_EQ(parsed.widgetLocationCity, L"Nanjing");
    EXPECT_EQ(parsed.widgetLocationCoords, L"32.0603,118.7969");
    EXPECT_EQ(parsed.widgetLocationTimezone, L"China Standard Time");

    EXPECT_TRUE(Settings::FromJson(LR"({"widgetLocationMode":"__bad__"})", manual, parsed) && parsed.widgetLocationMode == L"auto")
        << "unknown widgetLocationMode resets to auto";
}

TEST(DisplaySettingsTest, NotificationWithdrawAndMerge)
{
    Settings defaults;
    EXPECT_TRUE(!defaults.notifyAlways && defaults.notifyTimeout == 6) << "notifyAlways defaults to false";
    Settings always;
    always.notifyAlways = true;
    always.notifyTimeout = 15;
    Settings parsed;
    EXPECT_TRUE(Settings::FromJson(always.ToJson(), Settings{}, parsed) && parsed.notifyAlways && parsed.notifyTimeout == 15)
        << "notifyAlways and notifyTimeout survive round trip";
    EXPECT_TRUE(Settings::FromJson(LR"({})", always, parsed) && parsed.notifyAlways) << "partial update keeps notifyAlways";
    EXPECT_TRUE(Settings::FromJson(LR"({"notifyAlways":"bad"})", always, parsed) && parsed.notifyAlways) << "malformed notifyAlways keeps current value";

    Notice merged;
    merged.source = L"windows";
    merged.title = L"Alice";
    notification::AddExternalId(merged, 101);
    notification::AddExternalId(merged, 102);
    EXPECT_TRUE(notification::HasExternalId(merged, 101) && notification::HasExternalId(merged, 102) && !notification::HasExternalId(merged, 103))
        << "merged card tracks every externalId";

    Notice otherSource{0, L"wechat", L"", L"", L"Alice", L"", L"", 101, {}, 0, 1, false};
    EXPECT_FALSE(notification::WithdrawNotice(merged, otherSource)) << "withdraw from different source does not match";

    Notice w101{0, L"windows", L"", L"", L"", L"", L"", 101, {}, 0, 1, false};
    EXPECT_FALSE(notification::WithdrawNotice(merged, w101)) << "withdrawing one merged toast keeps the card";
    EXPECT_TRUE(!notification::HasExternalId(merged, 101) && notification::HasExternalId(merged, 102)) << "withdrawn id is removed while remaining id stays";

    Notice w102{0, L"windows", L"", L"", L"", L"", L"", 102, {}, 0, 1, false};
    EXPECT_TRUE(notification::WithdrawNotice(merged, w102)) << "withdrawing the last merged toast removes the card";

    Notice wechat{0, L"wechat", L"", L"", L"Bob", L"", L"", 0, {}, 0, 1, true};
    Notice wechatWithdraw{0, L"wechat", L"", L"", L"Bob", L"", L"", 0, {}, 0, 1, false};
    EXPECT_TRUE(notification::WithdrawNotice(wechat, wechatWithdraw)) << "title-based withdraw still removes matching card";
}

TEST(DisplaySettingsTest, EdgeSummonAndRevealThickness)
{
    const RECT mon{0, 0, 1920, 1080};
    const RECT negMon{-1920, 0, 0, 1080};
    // Summon strip across all four edges for thickness = 2 and thickness = 6 (remote auto-hide reveal).
    for (const RECT& m : {mon, negMon}) {
        const LONG midX = (m.left + m.right) / 2;
        const LONG midY = (m.top + m.bottom) / 2;
        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Bottom, POINT{midX, m.bottom - 2}, m, 2));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Bottom, POINT{midX, m.bottom - 3}, m, 2));
        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Bottom, POINT{midX, m.bottom - 6}, m, 6));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Bottom, POINT{midX, m.bottom - 7}, m, 6));

        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Top, POINT{midX, m.top + 1}, m, 2));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Top, POINT{midX, m.top + 2}, m, 2));
        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Top, POINT{midX, m.top + 5}, m, 6));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Top, POINT{midX, m.top + 6}, m, 6));

        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Left, POINT{m.left + 1, midY}, m, 2));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Left, POINT{m.left + 2, midY}, m, 2));
        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Left, POINT{m.left + 5, midY}, m, 6));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Left, POINT{m.left + 6, midY}, m, 6));

        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Right, POINT{m.right - 2, midY}, m, 2));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Right, POINT{m.right - 3, midY}, m, 2));
        EXPECT_TRUE(InEdgeSummonZone(BarEdge::Right, POINT{m.right - 6, midY}, m, 6));
        EXPECT_FALSE(InEdgeSummonZone(BarEdge::Right, POINT{m.right - 7, midY}, m, 6));
    }

    const RECT win{660, 990, 1260, 1070};
    const D2D1_RECT_F bar{20.f, 10.f, 580.f, 70.f};
    EXPECT_FALSE(InEdgeRevealZone(BarEdge::Bottom, POINT{100, 1074}, win, mon, bar, 2)) << "2px edge reveal zone rejects 6px-deep edge point outside bar span";
    EXPECT_TRUE(InEdgeRevealZone(BarEdge::Bottom, POINT{100, 1074}, win, mon, bar, 6))
        << "6px edge reveal zone accepts 6px-deep edge point across full monitor edge";
    EXPECT_FALSE(InEdgeRevealZone(BarEdge::Bottom, POINT{100, 1073}, win, mon, bar, 6)) << "6px edge reveal zone rejects 7px-deep point outside bar span";
    EXPECT_TRUE(InEdgeRevealZone(BarEdge::Bottom, POINT{960, 1030}, win, mon, bar, 2));
    EXPECT_TRUE(InEdgeRevealZone(BarEdge::Bottom, POINT{960, 1030}, win, mon, bar, 6));
}

TEST(DisplaySettingsTest, IgnoreTopmostOverlayWindowPolicy)
{
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"#32768", 0, 0, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"tooltips_class32", 0, 0, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"Shell_SecondaryTrayWnd", 0, 0, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"Progman", 0, 0, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"WorkerW", 0, 0, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"CustomOverlay", 0, WS_EX_TRANSPARENT | WS_EX_LAYERED, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"QtPopup", WS_POPUP | WS_BORDER, WS_EX_TOOLWINDOW, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"ImePopup", WS_POPUP, WS_EX_NOACTIVATE, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"Chrome_WidgetWin_1", WS_POPUP, 0, true, false, false));
    EXPECT_TRUE(ShouldIgnoreTopmostOverlayWindow(L"TrayMenu", WS_POPUP, 0, false, true));

    EXPECT_FALSE(ShouldIgnoreTopmostOverlayWindow(L"Chrome_WidgetWin_1", WS_POPUP, 0, true, false, true));
    EXPECT_FALSE(ShouldIgnoreTopmostOverlayWindow(L"ChatGptOverlay", WS_POPUP, WS_EX_TOOLWINDOW, true, false, true));
    EXPECT_FALSE(ShouldIgnoreTopmostOverlayWindow(L"Chrome_WidgetWin_1", WS_POPUP, 0, false, false));
    EXPECT_FALSE(ShouldIgnoreTopmostOverlayWindow(L"CustomDialog", WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_EX_TOOLWINDOW, true, true));
    EXPECT_FALSE(ShouldIgnoreTopmostOverlayWindow(L"CustomApp", WS_POPUP, WS_EX_APPWINDOW | WS_EX_TOOLWINDOW, true, true));
    EXPECT_FALSE(ShouldIgnoreTopmostOverlayWindow(L"SnippingOverlay", WS_OVERLAPPEDWINDOW, WS_EX_TOPMOST, true, true));
}

TEST(DisplaySettingsTest, WidgetStackingShellSurfacesAndEditHost)
{
    const RECT mon1{0, 0, 2560, 1440};
    const StackWindow bar = MakeStackWin(1, L"AtriumBar", mon1, false, true);
    StackWindow widget = MakeStackWin(2, L"AtriumSurface", mon1, false);
    widget.ours = widget.widget = true;
    StackWindow editHost = MakeStackWin(3, L"AtriumWidgetEditHost", RECT{100, 100, 460, 270}, false);
    editHost.ours = editHost.toolwindow = editHost.clickThrough = true;
    StackWindow progman = MakeStackWin(4, L"Progman", mon1, false);
    StackWindow sentinel{reinterpret_cast<HWND>(5), L"AtriumWidgetsLayerHelper", {}};
    progman.hasDefView = sentinel.sentinel = true;

    // AtriumWidgetEditHost must not count as an app, topmost anchor, or order breaker.
    const auto normalOrdered = ComputeWidgetStackPlan({bar, sentinel, editHost, widget, progman}, mon1, editHost.hwnd, true, false);
    EXPECT_TRUE(normalOrdered.alreadyOrdered && !normalOrdered.showDesktop && normalOrdered.lowestApp == nullptr)
        << "AtriumWidgetEditHost is ignored in normal stacking and ordering";

    for (const wchar_t* shellCls : {
             L"Windows.UI.Core.CoreWindow",
             L"ApplicationFrameWindow",
             L"XamlExplorerHostIslandWindow",
             L"TopLevelWindowForOverflowXamlIsland",
             L"Xaml_WindowedPopupClass",
             L"ForegroundStaging",
             L"MultitaskingViewFrame",
             L"Shell_InputSwitchTopLevelWindow",
             L"NotifyIconOverflowWindow",
         }) {
        StackWindow shell = MakeStackWin(10, shellCls, mon1, false, true);
        const auto plan = ComputeWidgetStackPlan({bar, shell, progman, sentinel}, mon1, shell.hwnd, false, false);
        EXPECT_TRUE(plan.desktopRaised && plan.showDesktop && plan.topmostFloor) << "Win+D keeps widgets raised when shell surface is foreground";
    }

    const auto editDuringShowDesktop = ComputeWidgetStackPlan({bar, editHost, progman, sentinel}, mon1, editHost.hwnd, true, true);
    EXPECT_TRUE(editDuringShowDesktop.desktopRaised && editDuringShowDesktop.showDesktop && editDuringShowDesktop.topmostFloor)
        << "editing via AtriumWidgetEditHost during Show Desktop preserves raised widget band";

    // A visible non-topmost ApplicationFrameWindow on the widget monitor is still an app window.
    const StackWindow uwpApp = MakeStackWin(20, L"ApplicationFrameWindow", mon1, true, false);
    const auto uwpPlan = ComputeWidgetStackPlan({bar, uwpApp, progman, sentinel}, mon1, uwpApp.hwnd, false, false);
    EXPECT_TRUE(!uwpPlan.showDesktop && uwpPlan.after == uwpApp.hwnd) << "visible UWP app on monitor keeps widgets below it";
}

} // namespace

int main(int argc, char** argv)
{
    winrt::init_apartment();
    if (std::any_of(argv + 1, argv + argc, [](const char* arg) { return std::string_view(arg) == "--normalize"; }))
        return RunNormalizer() ? 0 : 1;
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
