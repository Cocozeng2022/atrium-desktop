#include "warp_harness.h"

#include "bar_edge.h"
#include "icon_image.h"
#include "render/bar_painter.h"
#include "render/continuous_corners.h"
#include "render/glass_renderer.h"
#include "render/ui_font.h"
#include "settings.h"
#include "status.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace atrium::render_test {

namespace {

constexpr int kDefaultWidth = 700;
constexpr int kDefaultHeight = 90;

struct PixelRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

PixelRect FullRect(const BgraImage& img) { return {0, 0, img.width, img.height}; }

PixelRect ToPixelRect(D2D1_RECT_F r, int pad = 0)
{
    return {
        static_cast<int>(std::floor(r.left)) - pad,
        static_cast<int>(std::floor(r.top)) - pad,
        static_cast<int>(std::ceil(r.right)) + pad,
        static_cast<int>(std::ceil(r.bottom)) + pad,
    };
}

PixelRect BadgeZone(D2D1_RECT_F iconArea, float scale)
{
    return ToPixelRect(D2D1::RectF(iconArea.right - 28.f * scale, iconArea.top - 10.f * scale, iconArea.right + 8.f * scale, iconArea.top + 18.f * scale));
}

bool ContainsPixel(const PixelRect& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

int CountNonZeroAlpha(const BgraImage& img, const PixelRect& rect)
{
    const int x0 = std::max(0, rect.left);
    const int y0 = std::max(0, rect.top);
    const int x1 = std::min(img.width, rect.right);
    const int y1 = std::min(img.height, rect.bottom);
    int count = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            if (img.At(x, y).a > 0)
                ++count;
    return count;
}

int CountBadgeRedPixels(const BgraImage& img, const PixelRect& rect)
{
    const int x0 = std::max(0, rect.left);
    const int y0 = std::max(0, rect.top);
    const int x1 = std::min(img.width, rect.right);
    const int y1 = std::min(img.height, rect.bottom);
    int count = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const BgraPixel p = img.At(x, y);
            if (p.a > 128 && p.r > 180 && static_cast<int>(p.r) > static_cast<int>(p.b) + 100)
                ++count;
        }
    return count;
}

double MeanRgbOverAlpha(const BgraImage& img, const PixelRect& rect)
{
    const int x0 = std::max(0, rect.left);
    const int y0 = std::max(0, rect.top);
    const int x1 = std::min(img.width, rect.right);
    const int y1 = std::min(img.height, rect.bottom);
    double sum = 0.0;
    int count = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const BgraPixel p = img.At(x, y);
            if (p.a > 0) {
                sum += (static_cast<double>(p.r) + static_cast<double>(p.g) + static_cast<double>(p.b)) / (3.0 * 255.0);
                ++count;
            }
        }
    }
    return count > 0 ? sum / count : 0.0;
}

double MeanAlphaWeightedY(const BgraImage& img)
{
    double weightedSum = 0.0;
    double alphaSum = 0.0;
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            const BgraPixel p = img.At(x, y);
            if (p.a > 0) {
                const double w = static_cast<double>(p.a);
                weightedSum += static_cast<double>(y) * w;
                alphaSum += w;
            }
        }
    }
    return alphaSum > 0.0 ? weightedSum / alphaSum : 0.0;
}

int CountDifferingPixels(const BgraImage& a, const BgraImage& b, const PixelRect& region, bool inside)
{
    int count = 0;
    for (int y = 0; y < a.height; ++y) {
        for (int x = 0; x < a.width; ++x) {
            if (ContainsPixel(region, x, y) != inside)
                continue;
            const BgraPixel pa = a.At(x, y);
            const BgraPixel pb = b.At(x, y);
            if (pa.b != pb.b || pa.g != pb.g || pa.r != pb.r || pa.a != pb.a)
                ++count;
        }
    }
    return count;
}

std::shared_ptr<const IconImage> CreateSyntheticIcon(int w, int h, uint8_t b, uint8_t g, uint8_t r, uint8_t a = 255)
{
    std::vector<uint8_t> data(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const bool border = x < 2 || x >= w - 2 || y < 2 || y >= h - 2;
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
            data[idx] = border ? static_cast<uint8_t>(b / 2) : b;
            data[idx + 1] = border ? static_cast<uint8_t>(g / 2) : g;
            data[idx + 2] = border ? static_cast<uint8_t>(r / 2) : r;
            data[idx + 3] = a;
        }
    }
    return std::make_shared<const IconImage>(w, h, std::move(data));
}

SystemStatus MakeSampleStatus()
{
    SystemStatus st;
    st.battery = true;
    st.batteryPercent = 78;
    st.charging = true;
    st.audio = true;
    st.volume = 64;
    st.muted = false;
    st.connected = true;
    st.online = true;
    st.wifi = true;
    st.signal = 85;
    st.brightness = 70;
    return st;
}

SceneItem MakeSlotItem(const std::wstring& key, float left, float width, float scale, const std::wstring& glyph = L"")
{
    SceneItem item;
    item.key = key;
    item.glyph = glyph;
    item.plate = D2D1::RectF((left - 5.f) * scale, 20.f * scale, (left + width + 5.f) * scale, 66.f * scale);
    item.icon = D2D1::RectF(left * scale, 25.f * scale, (left + width) * scale, 61.f * scale);
    return item;
}

BarScene MakeRichScene(BarEdge edge, float scale, bool statusIcons)
{
    BarScene scene;
    scene.edge = edge;
    scene.scale = scale;
    scene.windowW = static_cast<float>(kDefaultWidth) * scale;
    scene.windowH = static_cast<float>(kDefaultHeight) * scale;
    scene.bar = D2D1::RectF(14.f * scale, 16.f * scale, 686.f * scale, 74.f * scale);
    scene.plateRadius = 10.f * scale;
    scene.status = MakeSampleStatus();
    scene.statusIcons = statusIcons;
    scene.statusPitch = 36.f * scale;
    scene.imeGlyph = L"中";
    scene.imePrevGlyph = L"A";
    auto feed = std::make_shared<MusicFeed>();
    feed->playing.store(true);
    feed->peak.store(0.65f);
    feed->intensity.store(1.0f);
    scene.music = std::move(feed);
    scene.separatorX = 222.f * scale;
    scene.clock = D2D1::RectF(592.f * scale, 24.f * scale, 672.f * scale, 66.f * scale);
    scene.timePx = 14.f * scale;
    scene.datePx = 11.f * scale;

    SceneItem app1 = MakeSlotItem(L"app1", 120.f, 36.f, scale);
    app1.image = CreateSyntheticIcon(32, 32, 40, 120, 235);
    app1.imageId = 1;
    app1.running = true;
    app1.active = true;
    app1.badge = 5;

    SceneItem app2 = MakeSlotItem(L"app2", 168.f, 36.f, scale);
    app2.image = CreateSyntheticIcon(32, 32, 230, 170, 30);
    app2.imageId = 2;
    app2.running = true;
    app2.badge = 120;

    scene.items = {std::move(app1), std::move(app2)};

    SceneItem notify = MakeSlotItem(L"#notify", 544.f, 36.f, scale, L"\uEA8F");
    notify.badge = 12;

    scene.extras = {
        MakeSlotItem(L"#start", 24.f, 36.f, scale),
        MakeSlotItem(L"#launchpad", 72.f, 36.f, scale),
        MakeSlotItem(L"#music", 232.f, 36.f, scale),
        MakeSlotItem(L"#stacks", 280.f, 36.f, scale),
        MakeSlotItem(L"#ime", 328.f, 36.f, scale),
        MakeSlotItem(L"#status", 376.f, 108.f, scale),
        MakeSlotItem(L"#tray", 496.f, 36.f, scale, L"\uE70E"),
        std::move(notify),
    };
    return scene;
}

const SceneItem* FindExtra(const BarScene& scene, const std::wstring& key)
{
    for (const auto& item : scene.extras)
        if (item.key == key)
            return &item;
    return nullptr;
}

} // namespace

class BarPainterRenderTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        gpu_ = Gpu::ForWarp();
        InitSurface(kDefaultWidth, kDefaultHeight);
    }

    void TearDown() override
    {
        painter_.reset();
        if (surface_.d2d)
            ForgetContinuousMasks(surface_.d2d.get());
        surface_ = {};
        gpu_ = {};
    }

    void InitSurface(int width, int height)
    {
        painter_.reset();
        if (surface_.d2d)
            ForgetContinuousMasks(surface_.d2d.get());
        surface_ = CreateWarpD2dTarget(gpu_, width, height);
        painter_ = std::make_unique<BarPainter>(surface_.d2d.get(), surface_.dwrite.get());
    }

    BarAnimation AdvanceFrames(const BarScene& scene, double startMs, int count, double dtMs)
    {
        BarAnimation anim;
        for (int i = 0; i < count; ++i)
            anim = painter_->Animate(scene, startMs + static_cast<double>(i) * dtMs);
        return anim;
    }

    BgraImage DrawSceneToImage(const BarScene& scene, Ink ink, const std::wstring& time, const std::wstring& date, const std::wstring& contentKey,
                               BarAnimation anim, bool forceBody)
    {
        surface_.d2d->SetTarget(surface_.target.get());
        surface_.d2d->BeginDraw();
        surface_.d2d->SetTransform(D2D1::Matrix3x2F::Identity());
        surface_.d2d->Clear(D2D1::ColorF(0, 0, 0, 0));
        painter_->Draw(surface_.d2d.get(), scene, ink, time, date, contentKey, anim, forceBody);
        winrt::check_hresult(surface_.d2d->EndDraw());
        surface_.d2d->SetTarget(nullptr);
        return ReadbackBgra(gpu_, surface_.texture.get());
    }

    Gpu gpu_;
    WarpD2dSurface surface_;
    std::unique_ptr<BarPainter> painter_;
};

TEST_F(BarPainterRenderTest, StatusInkWeightsControlsAndKeepsThePreviousChoiceNearTheThreshold)
{
    BarScene scene;
    scene.windowW = 400;
    scene.windowH = 90;
    scene.bar = D2D1::RectF(0, 0, 400, 90);
    scene.extras = {MakeSlotItem(L"#start", 20, 60, 1), MakeSlotItem(L"#ime", 120, 60, 1)};
    scene.clock = D2D1::RectF(310, 20, 390, 66);
    Settings settings;
    settings.transparency = 1;
    Readback grid;
    grid.origin = {0, 0};
    grid.gridW = 4;
    grid.gridH = 1;
    grid.cellX = grid.cellY = 100;
    grid.luma = {0.95f, 0.95f, 0, 0.05f};
    EXPECT_TRUE(painter_->StatusInk(scene, grid, settings, false));
    grid.luma = {0.05f, 0.05f, 1, 0.95f};
    EXPECT_FALSE(painter_->StatusInk(scene, grid, settings, true));
    // Make the two dark entries narrower. The same bright clock now keeps the vote in the dead band.
    scene.extras[0].plate.right -= 20;
    scene.extras[1].plate.right -= 20;
    EXPECT_TRUE(painter_->StatusInk(scene, grid, settings, true));
    scene.clock = {};
    grid.luma = {0.46f, 0.46f, 0, 0};
    EXPECT_TRUE(painter_->StatusInk(scene, grid, settings, true));
    EXPECT_FALSE(painter_->StatusInk(scene, grid, settings, false));
    EXPECT_TRUE(painter_->StatusInk(scene, {}, settings, true));
}

TEST_F(BarPainterRenderTest, BackdropAloneWakesIdleLayerAndManualInkRemovesCorrection)
{
    BarScene scene;
    scene.windowW = 400;
    scene.windowH = 90;
    scene.bar = D2D1::RectF(0, 0, 400, 90);
    scene.extras = {MakeSlotItem(L"#ime", 20, 40, 1)};
    scene.clock = D2D1::RectF(310, 20, 390, 66);
    Settings settings;
    settings.transparency = 1;
    Readback grid;
    grid.origin = {0, 0};
    grid.gridW = 4;
    grid.gridH = 1;
    grid.cellX = grid.cellY = 100;
    grid.luma.assign(4, 0.95f);
    EXPECT_TRUE(painter_->StatusInk(scene, grid, settings, false));
    double now = 1000;
    auto step = [&] { return painter_->Animate(scene, now += 17, 1).body; };
    auto settle = [&] {
        for (int i = 0; i < 100; ++i)
            step();
        EXPECT_FALSE(step());
    };
    settle();
    grid.luma[0] = 0.05f;
    EXPECT_TRUE(painter_->StatusInk(scene, grid, settings, true));
    EXPECT_TRUE(step());
    settle();
    settings.textColor = L"light";
    painter_->StatusInk(scene, grid, settings, true);
    EXPECT_TRUE(step());
    settle();
}

TEST_F(BarPainterRenderTest, AllFourBarEdgesRenderNonEmptyValidPremultiplied)
{
    struct EdgeVariant {
        BarEdge edge;
        bool statusIcons;
    };
    const EdgeVariant variants[] = {
        {BarEdge::Bottom, false},
        {BarEdge::Top, true},
        {BarEdge::Left, false},
        {BarEdge::Right, true},
    };
    for (const auto& variant : variants) {
        const BarScene scene = MakeRichScene(variant.edge, 1.0f, variant.statusIcons);
        const int surfW = static_cast<int>(Vertical(variant.edge) ? scene.windowH : scene.windowW);
        const int surfH = static_cast<int>(Vertical(variant.edge) ? scene.windowW : scene.windowH);
        InitSurface(surfW, surfH);
        AdvanceFrames(scene, 1000.0, 50, 16.0);
        const BgraImage img = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"rich", BarAnimation{}, true);

        const EdgeFrame frame{variant.edge, D2D1::RectF(0.f, 0.f, static_cast<float>(surfW), static_cast<float>(surfH))};
        const SceneItem* status = FindExtra(scene, L"#status");
        ASSERT_NE(status, nullptr);

        EXPECT_TRUE(img.AllPremultipliedValid());
        EXPECT_GT(CountNonZeroAlpha(img, ToPixelRect(frame.ToArea(scene.items[0].icon))), 400);
        EXPECT_GT(CountBadgeRedPixels(img, BadgeZone(frame.ToArea(scene.items[1].icon), scene.scale)), 20);
        EXPECT_GT(CountNonZeroAlpha(img, ToPixelRect(frame.ToArea(status->icon))), 80);
        EXPECT_GT(CountNonZeroAlpha(img, ToPixelRect(frame.ToArea(scene.clock))), 80);
    }
}

TEST_F(BarPainterRenderTest, LightVsDarkInkContrastsClockPixels)
{
    const BarScene scene = MakeRichScene(BarEdge::Bottom, 1.0f, false);
    const BarAnimation settled = AdvanceFrames(scene, 1000.0, 60, 16.0);
    const BgraImage lightImg = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"ink-light", settled, false);
    const BgraImage darkImg = DrawSceneToImage(scene, Ink{1.0f, 1.0f}, L"12:34", L"04/12", L"ink-dark", settled, false);

    const PixelRect clockRect = ToPixelRect(scene.clock);
    EXPECT_TRUE(lightImg.AllPremultipliedValid());
    EXPECT_TRUE(darkImg.AllPremultipliedValid());
    EXPECT_GT(CountNonZeroAlpha(lightImg, clockRect), 80);
    EXPECT_GT(CountNonZeroAlpha(darkImg, clockRect), 80);
    EXPECT_GT(lightImg.RegionMeanLuma(clockRect.left, clockRect.top, clockRect.right, clockRect.bottom),
              darkImg.RegionMeanLuma(clockRect.left, clockRect.top, clockRect.right, clockRect.bottom) * 2.0);
    EXPECT_GT(MeanRgbOverAlpha(lightImg, clockRect), MeanRgbOverAlpha(darkImg, clockRect) + 0.25);
}

TEST_F(BarPainterRenderTest, ContentLayerCacheAndMusicClipPartialRedraw)
{
    BarScene scene = MakeRichScene(BarEdge::Bottom, 1.0f, false);
    const auto feed = std::make_shared<MusicFeed>();
    feed->playing.store(false);
    feed->peak.store(0.0f);
    scene.music = feed;

    const BarAnimation settled = AdvanceFrames(scene, 1000.0, 60, 16.0);
    ASSERT_FALSE(settled.body);
    ASSERT_FALSE(settled.glass);
    const BgraImage imgBefore = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"k1", settled, false);

    feed->playing.store(true);
    feed->peak.store(0.95f);
    feed->intensity.store(1.2f);
    const BarAnimation musicAnim = AdvanceFrames(scene, 2000.0, 6, 16.0);
    EXPECT_TRUE(musicAnim.music);
    EXPECT_FALSE(musicAnim.body);
    EXPECT_FALSE(musicAnim.glass);

    const BgraImage imgAfter = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"k1", musicAnim, false);
    const SceneItem* musicItem = FindExtra(scene, L"#music");
    ASSERT_NE(musicItem, nullptr);

    const PixelRect musicClip = ToPixelRect(musicItem->plate, 2);
    EXPECT_EQ(CountDifferingPixels(imgBefore, imgAfter, musicClip, false), 0);
    EXPECT_GT(CountDifferingPixels(imgBefore, imgAfter, ToPixelRect(musicItem->icon), true), 10);
}

TEST_F(BarPainterRenderTest, MagnificationWaveAndTuckedSlideDown)
{
    BarScene scene = MakeRichScene(BarEdge::Bottom, 1.0f, false);
    scene.items[0].badge = 0;
    scene.magnify = 1.6f;
    scene.magnifyRange = 80.f;
    scene.magnifyLift = 8.f;

    const BarAnimation idleAnim = AdvanceFrames(scene, 1000.0, 60, 16.0);
    EXPECT_FLOAT_EQ(painter_->Frame().waveHeight, 0.0f);
    const BgraImage idleImg = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"mag-idle", idleAnim, false);

    scene.pointerX = (scene.items[0].icon.left + scene.items[0].icon.right) * 0.5f;
    scene.pointerY = (scene.items[0].icon.top + scene.items[0].icon.bottom) * 0.5f;
    const BarAnimation magAnim = AdvanceFrames(scene, 2000.0, 45, 16.0);
    EXPECT_GT(painter_->Frame().waveHeight, 0.0f);
    const BgraImage magImg = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"mag-on", magAnim, true);

    const PixelRect aboveApp1{
        static_cast<int>(scene.items[0].icon.left) - 4,
        4,
        static_cast<int>(scene.items[0].icon.right) + 4,
        static_cast<int>(scene.items[0].icon.top) - 4,
    };
    EXPECT_EQ(CountNonZeroAlpha(idleImg, aboveApp1), 0);
    EXPECT_GT(CountNonZeroAlpha(magImg, aboveApp1), 40);

    scene.pointerX = -1.f;
    scene.pointerY = -1.f;
    scene.tucked = true;
    const BarAnimation tuckAnim = AdvanceFrames(scene, 3000.0, 11, 16.0);
    EXPECT_GT(painter_->Frame().slideY, 0.0f);
    const BgraImage tuckImg = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"tuck", tuckAnim, false);
    EXPECT_GT(MeanAlphaWeightedY(tuckImg), MeanAlphaWeightedY(idleImg) + 10.0);
}

TEST_F(BarPainterRenderTest, SlideThroughLargeEdgeMargin)
{
    BarScene scene = MakeRichScene(BarEdge::Bottom, 1.0f, false);
    const int height = BarWindowHeight(58, 16, 14, 45);
    scene.windowH = float(height);
    InitSurface(kDefaultWidth, height);
    AdvanceFrames(scene, 1000.0, 50, 16.0);
    scene.tucked = true;
    const auto halfway = AdvanceFrames(scene, 2000.0, 11, BarPainter::kSlideOutMs / 20);
    const auto image = DrawSceneToImage(scene, Ink{0.f, 0.f}, L"12:34", L"04/12", L"large-margin", halfway, true);
    // #416: the icons must still be visible past the old 14 px shadow boundary.
    EXPECT_GT(CountNonZeroAlpha(image, PixelRect{0, 74 + 14, kDefaultWidth, 74 + 45}), 0);
    AdvanceFrames(scene, 2000.0 + BarPainter::kSlideOutMs, 1, 16.0);
    EXPECT_FLOAT_EQ(painter_->Frame().shape.top, 74.f + 45.f);
}

TEST_F(BarPainterRenderTest, IconFontAndScale2xHighDpi)
{
    const wchar_t* const fontFamily = IconFontFamily();
    ASSERT_NE(fontFamily, nullptr);
    EXPECT_FALSE(std::wstring(fontFamily).empty());

    const BarScene scene = MakeRichScene(BarEdge::Bottom, 2.0f, true);
    InitSurface(static_cast<int>(scene.windowW), static_cast<int>(scene.windowH));
    AdvanceFrames(scene, 1000.0, 50, 16.0);
    const BgraImage img = DrawSceneToImage(scene, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"hidpi", BarAnimation{}, true);

    const SceneItem* tray = FindExtra(scene, L"#tray");
    const SceneItem* notify = FindExtra(scene, L"#notify");
    ASSERT_NE(tray, nullptr);
    ASSERT_NE(notify, nullptr);

    EXPECT_TRUE(img.AllPremultipliedValid());
    EXPECT_GT(CountNonZeroAlpha(img, ToPixelRect(tray->icon)), 100);
    EXPECT_GT(CountNonZeroAlpha(img, ToPixelRect(notify->plate, 8)), 150);
    EXPECT_GT(CountBadgeRedPixels(img, BadgeZone(scene.items[1].icon, scene.scale)), 80);
    EXPECT_GT(CountNonZeroAlpha(img, ToPixelRect(scene.clock)), 300);
}

TEST_F(BarPainterRenderTest, EdgeCasesEmptySceneAndTinyTarget)
{
    BarScene empty;
    empty.windowW = 200.f;
    empty.windowH = 60.f;
    empty.bar = D2D1::RectF(10.f, 10.f, 190.f, 50.f);
    const BarAnimation emptyAnim = AdvanceFrames(empty, 1000.0, 5, 16.0);
    const BgraImage emptyImg = DrawSceneToImage(empty, Ink{}, L"", L"", L"empty", emptyAnim, false);
    EXPECT_TRUE(emptyImg.AllPremultipliedValid());
    EXPECT_EQ(CountNonZeroAlpha(emptyImg, FullRect(emptyImg)), 0);

    InitSurface(16, 16);
    BarScene tiny;
    tiny.windowW = 16.f;
    tiny.windowH = 16.f;
    tiny.bar = D2D1::RectF(1.f, 1.f, 15.f, 15.f);
    tiny.separatorX = 8.f;
    tiny.clock = D2D1::RectF(8.f, 2.f, 15.f, 14.f);
    tiny.timePx = 8.f;
    tiny.datePx = 6.f;
    tiny.status = MakeSampleStatus();

    SceneItem app;
    app.key = L"tiny-app";
    app.plate = D2D1::RectF(1.f, 1.f, 9.f, 15.f);
    app.icon = D2D1::RectF(2.f, 3.f, 8.f, 13.f);
    app.image = CreateSyntheticIcon(8, 8, 200, 100, 50);
    app.imageId = 99;
    app.badge = 7;
    tiny.items.push_back(std::move(app));

    SceneItem status;
    status.key = L"#status";
    status.plate = D2D1::RectF(8.f, 1.f, 15.f, 15.f);
    status.icon = D2D1::RectF(9.f, 3.f, 14.f, 13.f);
    tiny.extras.push_back(std::move(status));

    const BarAnimation tinyAnim = AdvanceFrames(tiny, 1000.0, 5, 16.0);
    const BgraImage tinyImg = DrawSceneToImage(tiny, Ink{0.5f, 0.5f}, L"12:34", L"04/12", L"tiny", tinyAnim, true);
    EXPECT_EQ(tinyImg.width, 16);
    EXPECT_EQ(tinyImg.height, 16);
    EXPECT_TRUE(tinyImg.AllPremultipliedValid());
}

TEST_F(BarPainterRenderTest, DrawsSpotlightExtraMagnifier)
{
    const float scale = 1.f;
    BarScene withoutSpotlight;
    withoutSpotlight.edge = BarEdge::Bottom;
    withoutSpotlight.scale = scale;
    withoutSpotlight.windowW = static_cast<float>(kDefaultWidth);
    withoutSpotlight.windowH = static_cast<float>(kDefaultHeight);
    withoutSpotlight.bar = D2D1::RectF(14.f, 16.f, 300.f, 74.f);
    withoutSpotlight.plateRadius = 10.f;

    BarScene withSpotlight = withoutSpotlight;
    const SceneItem item = MakeSlotItem(L"#spotlight", 72.f, 36.f, scale);
    withSpotlight.extras.push_back(item);

    const BgraImage baseImg =
        DrawSceneToImage(withoutSpotlight, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"no-sp", AdvanceFrames(withoutSpotlight, 1000.0, 5, 16.0), true);
    InitSurface(kDefaultWidth, kDefaultHeight);
    const BgraImage spImg = DrawSceneToImage(withSpotlight, Ink{0.0f, 0.0f}, L"12:34", L"04/12", L"sp", AdvanceFrames(withSpotlight, 1000.0, 5, 16.0), true);
    EXPECT_TRUE(spImg.AllPremultipliedValid());
    const PixelRect slot = ToPixelRect(item.icon);
    EXPECT_GT(CountDifferingPixels(baseImg, spImg, slot, true), 20);
    EXPECT_EQ(CountDifferingPixels(baseImg, spImg, slot, false), 0);
}

} // namespace atrium::render_test
