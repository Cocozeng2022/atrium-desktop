#include "ui/menu_bar.h"

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace atrium {

struct MenuBarTestAccess {
    static void ConfigureHiddenLayout(MenuBar& bar, const std::vector<std::wstring>& items, const std::wstring& ime = L"")
    {
        bar.on_ = true;
        bar.scale_ = 1.0f;
        bar.rect_ = RECT{-4000, -4000, -2720, -3976};
        bar.shownItems_ = items;
        bar.ime_ = ime;
        bar.clock_ = L"12:00";
        bar.surface_.Move(bar.rect_, true);
        bar.Layout();
    }

    static HWND Hwnd(const MenuBar& bar) { return bar.surface_.Hwnd(); }
    static int Pressed(const MenuBar& bar) { return bar.pressed_; }

    static POINT ItemCenterScreen(const MenuBar& bar, const std::wstring& key)
    {
        for (const MenuBar::Item& it : bar.items_) {
            if (it.key == key) {
                const float cxDip = (it.left + it.right) * 0.5f;
                const float cyDip = 12.0f;
                return POINT{bar.rect_.left + static_cast<LONG>(std::lround(cxDip * bar.scale_)),
                             bar.rect_.top + static_cast<LONG>(std::lround(cyDip * bar.scale_))};
            }
        }
        return POINT{bar.rect_.left - 10, bar.rect_.top - 10};
    }

    static LPARAM ScreenToClientLParam(const MenuBar& bar, POINT screenPt)
    {
        const LONG x = screenPt.x - bar.rect_.left;
        const LONG y = screenPt.y - bar.rect_.top;
        return MAKELPARAM(x, y);
    }

    static void SetImeAndRelayout(MenuBar& bar, const std::wstring& ime)
    {
        bar.ime_ = ime;
        bar.Layout();
    }

    static void SetShownItemsAndRelayout(MenuBar& bar, const std::vector<std::wstring>& items)
    {
        bar.shownItems_ = items;
        bar.Layout();
    }

    static bool HasWeatherSource(const MenuBar& bar) { return bar.weatherSource_ != nullptr; }
    static bool HasRadioThread(const MenuBar& bar) { return bar.radioThread_.joinable(); }
    static void CallUpdateSources(MenuBar& bar) { bar.UpdateSources(); }
};

namespace {

struct CaptureStealerWindow {
    HWND hwnd = nullptr;
    ATOM atom = 0;
    HINSTANCE instance = GetModuleHandleW(nullptr);

    CaptureStealerWindow()
    {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = instance;
        wc.lpszClassName = L"AtriumCaptureStealerTest";
        atom = RegisterClassExW(&wc);
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    }

    ~CaptureStealerWindow()
    {
        if (hwnd)
            DestroyWindow(hwnd);
        if (atom)
            UnregisterClassW(reinterpret_cast<LPCWSTR>(static_cast<ULONG_PTR>(atom)), instance);
    }

    CaptureStealerWindow(const CaptureStealerWindow&) = delete;
    CaptureStealerWindow& operator=(const CaptureStealerWindow&) = delete;
};

} // namespace

TEST(MenuBarInteractionTest, LeftClickSurvivesReleaseCaptureSynchronously)
{
    MenuBar bar(GetModuleHandleW(nullptr));
    ASSERT_NE(MenuBarTestAccess::Hwnd(bar), nullptr);
    MenuBarTestAccess::ConfigureHiddenLayout(bar, {L"settings", L"clock"});

    int clockClicks = 0;
    bar.onClock = [&](RECT, RECT) { ++clockClicks; };

    const POINT clockPt = MenuBarTestAccess::ItemCenterScreen(bar, L"#clock");
    const LPARAM lp = MenuBarTestAccess::ScreenToClientLParam(bar, clockPt);
    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONDOWN, MK_LBUTTON, lp);
    EXPECT_EQ(GetCapture(), MenuBarTestAccess::Hwnd(bar));
    EXPECT_GE(MenuBarTestAccess::Pressed(bar), 0);

    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONUP, 0, lp);
    EXPECT_EQ(clockClicks, 1);
    EXPECT_EQ(GetCapture(), nullptr);
    EXPECT_EQ(MenuBarTestAccess::Pressed(bar), -1);
}

TEST(MenuBarInteractionTest, ExternalCaptureLossCancelsPendingClick)
{
    MenuBar bar(GetModuleHandleW(nullptr));
    ASSERT_NE(MenuBarTestAccess::Hwnd(bar), nullptr);
    MenuBarTestAccess::ConfigureHiddenLayout(bar, {L"settings", L"clock"});

    int clockClicks = 0;
    bar.onClock = [&](RECT, RECT) { ++clockClicks; };

    const POINT clockPt = MenuBarTestAccess::ItemCenterScreen(bar, L"#clock");
    const LPARAM lp = MenuBarTestAccess::ScreenToClientLParam(bar, clockPt);
    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONDOWN, MK_LBUTTON, lp);
    ASSERT_EQ(GetCapture(), MenuBarTestAccess::Hwnd(bar));

    CaptureStealerWindow stealer;
    ASSERT_NE(stealer.hwnd, nullptr);
    SetCapture(stealer.hwnd);
    EXPECT_EQ(MenuBarTestAccess::Pressed(bar), -1);

    ReleaseCapture();
    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONUP, 0, lp);
    EXPECT_EQ(clockClicks, 0);
}

TEST(MenuBarInteractionTest, RelayoutDuringCaptureRevalidatesShiftedAndRemovedItems)
{
    MenuBar bar(GetModuleHandleW(nullptr));
    ASSERT_NE(MenuBarTestAccess::Hwnd(bar), nullptr);
    MenuBarTestAccess::ConfigureHiddenLayout(bar, {L"ime", L"clock"}, L"EN");

    int imeClicks = 0;
    bar.onIme = [&] { ++imeClicks; };

    const int beforePressed = MenuBarTestAccess::Pressed(bar);
    EXPECT_EQ(beforePressed, -1);
    const POINT oldImePt = MenuBarTestAccess::ItemCenterScreen(bar, L"#ime");
    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONDOWN, MK_LBUTTON, MenuBarTestAccess::ScreenToClientLParam(bar, oldImePt));
    const int pressedBeforeShift = MenuBarTestAccess::Pressed(bar);
    ASSERT_GE(pressedBeforeShift, 0);

    // Insert a left-side item ("settings") and a right-side item ("control") so #ime changes both index and x-coordinate mid-press.
    MenuBarTestAccess::SetShownItemsAndRelayout(bar, {L"settings", L"control", L"ime", L"clock"});
    const int pressedAfterShift = MenuBarTestAccess::Pressed(bar);
    const POINT newImePt = MenuBarTestAccess::ItemCenterScreen(bar, L"#ime");
    EXPECT_NE(pressedAfterShift, pressedBeforeShift);
    EXPECT_NE(newImePt.x, oldImePt.x);

    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONUP, 0, MenuBarTestAccess::ScreenToClientLParam(bar, newImePt));
    EXPECT_EQ(imeClicks, 1);

    // Press #ime, then remove #ime during capture before releasing.
    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONDOWN, MK_LBUTTON, MenuBarTestAccess::ScreenToClientLParam(bar, newImePt));
    EXPECT_GE(MenuBarTestAccess::Pressed(bar), 0);
    MenuBarTestAccess::SetImeAndRelayout(bar, L"");
    EXPECT_EQ(MenuBarTestAccess::Pressed(bar), -1);
    SendMessageW(MenuBarTestAccess::Hwnd(bar), WM_LBUTTONUP, 0, MenuBarTestAccess::ScreenToClientLParam(bar, newImePt));
    EXPECT_EQ(imeClicks, 1);
}

TEST(MenuBarInteractionTest, DestructorReleasesActiveCapture)
{
    HWND hwnd = nullptr;
    {
        MenuBar bar(GetModuleHandleW(nullptr));
        hwnd = MenuBarTestAccess::Hwnd(bar);
        ASSERT_NE(hwnd, nullptr);
        MenuBarTestAccess::ConfigureHiddenLayout(bar, {L"clock"});
        const POINT clockPt = MenuBarTestAccess::ItemCenterScreen(bar, L"#clock");
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MenuBarTestAccess::ScreenToClientLParam(bar, clockPt));
        ASSERT_EQ(GetCapture(), hwnd);
    }
    EXPECT_EQ(GetCapture(), nullptr);
}

TEST(MenuBarInteractionTest, ResolveMenuBarDisplaysMatchesDockDisplayMode)
{
    auto* m1 = reinterpret_cast<HMONITOR>(uintptr_t(1));
    auto* m2 = reinterpret_cast<HMONITOR>(uintptr_t(2));
    auto* m3 = reinterpret_cast<HMONITOR>(uintptr_t(3));
    const std::vector<DisplayInfo> displays = {
        {m2, L"sec-left", RECT{-1920, 0, 0, 1080}, RECT{-1920, 0, 0, 1040}, false},
        {m1, L"primary", RECT{0, 0, 1920, 1080}, RECT{0, 0, 1920, 1040}, true},
        {m3, L"sec-right", RECT{1920, 0, 3840, 1080}, RECT{1920, 0, 3840, 1040}, false},
    };

    EXPECT_TRUE(ResolveMenuBarDisplays(false, displays, L"all", L"").empty());
    EXPECT_TRUE(ResolveMenuBarDisplays(true, {}, L"all", L"").empty());
    EXPECT_EQ(ResolveMenuBarDisplays(true, displays, L"primary", L"sec-left"), (std::vector<std::wstring>{L"primary"}));
    EXPECT_EQ(ResolveMenuBarDisplays(true, displays, L"fixed", L"sec-left"), (std::vector<std::wstring>{L"sec-left"}));
    EXPECT_EQ(ResolveMenuBarDisplays(true, displays, L"fixed", L"unplugged"), (std::vector<std::wstring>{L"primary"}));
    EXPECT_EQ(ResolveMenuBarDisplays(true, displays, L"fixed", L""), (std::vector<std::wstring>{L"primary"}));
    EXPECT_EQ(ResolveMenuBarDisplays(true, displays, L"all", L""), (std::vector<std::wstring>{L"primary", L"sec-left", L"sec-right"}));
    EXPECT_EQ(ResolveMenuBarDisplays(true, displays, L"follow", L""), (std::vector<std::wstring>{L"primary", L"sec-left", L"sec-right"}));

    const std::vector<DisplayInfo> single = {displays[1]};
    EXPECT_EQ(ResolveMenuBarDisplays(true, single, L"all", L""), (std::vector<std::wstring>{L"primary"}));
    EXPECT_EQ(ResolveMenuBarDisplays(true, single, L"follow", L""), (std::vector<std::wstring>{L"primary"}));
}

TEST(MenuBarInteractionTest, SecondaryMenuBarSkipsSourcesAndAcceptsPushedReadings)
{
    MenuBar secondary(GetModuleHandleW(nullptr), L"sec-display", false);
    EXPECT_EQ(secondary.DisplayOverride(), L"sec-display");
    EXPECT_FALSE(secondary.OwnsSources());
    MenuBarTestAccess::ConfigureHiddenLayout(secondary, {L"weather", L"bluetooth", L"clock"});
    MenuBarTestAccess::CallUpdateSources(secondary);
    EXPECT_FALSE(MenuBarTestAccess::HasWeatherSource(secondary));
    EXPECT_FALSE(MenuBarTestAccess::HasRadioThread(secondary));

    Weather w;
    w.ok = true;
    w.temp = 23.5f;
    w.code = 1;
    secondary.SetWeather(w);
    EXPECT_TRUE(secondary.CurrentWeather().ok);
    EXPECT_FLOAT_EQ(secondary.CurrentWeather().temp, 23.5f);

    secondary.SetRadio(true, true);
    EXPECT_TRUE(secondary.BtPresent());
    EXPECT_TRUE(secondary.BtOn());
}

TEST(MenuBarInkTest, VotesOnlyAcrossTheOccupiedRangeIncludingPartialCells)
{
    InkField field;
    EXPECT_FLOAT_EQ(field.DarkFraction(0, 10, 0.7f), 0.7f);
    field.w = 4;
    field.h = 2;
    field.cellX = 10;
    field.dark = {1, 1, 0, 0, 1, 0, 0, 0};
    EXPECT_FLOAT_EQ(field.DarkFraction(-5, 10, 0), 1);
    EXPECT_FLOAT_EQ(field.DarkFraction(5, 20, 0), 2.f / 3);
    EXPECT_FLOAT_EQ(field.DarkFraction(20, 48, 1), 0);
    EXPECT_FLOAT_EQ(field.DarkFraction(40, 48, 1), 1);
}

TEST(MenuBarInkTest, ReversingStatusFadeKeepsCurrentValueWithoutChangingPanelTiming)
{
    InkFade status{.durationMs = kStatusInkFadeMs};
    InkFade panel;
    for (auto* fade : {&status, &panel}) {
        fade->Target(0, 0);
        fade->Target(1, 10);
    }
    const float mid = status.Value(60);
    EXPECT_GT(mid, 0);
    EXPECT_LT(mid, 1);
    status.Target(0, 60);
    EXPECT_FLOAT_EQ(status.Value(60), mid);
    EXPECT_FALSE(status.Moving(60 + kStatusInkFadeMs));
    EXPECT_FLOAT_EQ(status.Value(60 + kStatusInkFadeMs), 0);
    EXPECT_TRUE(panel.Moving(60 + kStatusInkFadeMs));
}

} // namespace atrium
