#include "shell/monitor_brightness.h"

#include <gtest/gtest.h>

using namespace atrium;

TEST(MonitorBrightnessTest, NormalizesAndDenormalizesRanges)
{
    EXPECT_EQ(NormalizeBrightness(50, 0, 100), 50);
    EXPECT_EQ(NormalizeBrightness(150, 100, 200), 50);
    EXPECT_EQ(NormalizeBrightness(300, 100, 200), 100);
    EXPECT_EQ(NormalizeBrightness(10, 50, 50), -1);

    EXPECT_EQ(DenormalizeBrightness(50, 0, 100), 50u);
    EXPECT_EQ(DenormalizeBrightness(50, 100, 200), 150u);
    EXPECT_EQ(DenormalizeBrightness(-10, 20, 80), 20u);
    EXPECT_EQ(DenormalizeBrightness(150, 20, 80), 80u);
}

TEST(MonitorBrightnessTest, RejectsImplausibleDdcRanges)
{
    EXPECT_TRUE(IsReasonableDdcRange(50, 0, 100));
    EXPECT_TRUE(IsReasonableDdcRange(128, 0, 255));
    EXPECT_TRUE(IsReasonableDdcRange(500, 0, 1000));
    EXPECT_FALSE(IsReasonableDdcRange(50, 100, 100));
    EXPECT_FALSE(IsReasonableDdcRange(120, 0, 100));
    EXPECT_FALSE(IsReasonableDdcRange(50, 0, 65535));
    EXPECT_FALSE(IsReasonableDdcRange(0x6400, 0, 0x6400));
}

TEST(MonitorBrightnessTest, MatchesWmiInstanceToCcdDevicePath)
{
    EXPECT_TRUE(WmiInstanceMatchesDevicePath(L"DISPLAY\\LEN40A9\\4&12345678&0&UID123_0",
                                             L"\\\\?\\DISPLAY#LEN40A9#4&12345678&0&UID123#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}"));
    EXPECT_TRUE(
        WmiInstanceMatchesDevicePath(L"display\\del41c2\\5&abc&0&uid4356_0", L"\\\\?\\DISPLAY#DEL41C2#5&ABC&0&UID4356#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}"));
    EXPECT_FALSE(
        WmiInstanceMatchesDevicePath(L"DISPLAY\\LEN40A9\\4&1234&0&UID123_0", L"\\\\?\\DISPLAY#DEL41C2#5&ABC&0&UID4356#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}"));
    EXPECT_FALSE(WmiInstanceMatchesDevicePath(L"", L"\\\\?\\DISPLAY#LEN40A9#1&2#{guid}"));
}

TEST(MonitorBrightnessTest, DetectsGenericMonitorNames)
{
    EXPECT_TRUE(IsGenericMonitorName(L""));
    EXPECT_TRUE(IsGenericMonitorName(L"   "));
    EXPECT_TRUE(IsGenericMonitorName(L"Generic PnP Monitor"));
    EXPECT_TRUE(IsGenericMonitorName(L"Integrated Monitor"));
    EXPECT_FALSE(IsGenericMonitorName(L"DELL U2723QE"));
    EXPECT_FALSE(IsGenericMonitorName(L"LG UltraGear"));
}

TEST(MonitorBrightnessTest, AggregatesPrimaryFirstThenFirstValid)
{
    std::vector<DisplayBrightness> empty;
    EXPECT_EQ(AggregateBrightness(empty), -1);

    std::vector<DisplayBrightness> extOnly{
        {.id = L"ext1", .name = L"LG", .primary = false, .brightness = 64},
        {.id = L"ext2", .name = L"Dell", .primary = true, .brightness = 80},
    };
    EXPECT_EQ(AggregateBrightness(extOnly), 80);

    std::vector<DisplayBrightness> fallbackFirst{
        {.id = L"ext1", .name = L"LG", .primary = false, .brightness = 42},
        {.id = L"ext2", .name = L"Dell", .primary = true, .brightness = -1},
    };
    EXPECT_EQ(AggregateBrightness(fallbackFirst), 42);
}

TEST(MonitorBrightnessTest, NumbersDisplaysOfOneName)
{
    std::vector<DisplayBrightness> d(3);
    d[0].name = L"DELL U2720Q";
    d[1].name = L"Built-in display";
    d[2].name = L"DELL U2720Q";
    NumberSameNames(d);
    EXPECT_EQ(d[0].name, L"DELL U2720Q 1");
    EXPECT_EQ(d[1].name, L"Built-in display");
    EXPECT_EQ(d[2].name, L"DELL U2720Q 2");
}

TEST(MonitorBrightnessTest, TargetCacheTtlInvalidationAndGenerationGuard)
{
    DisplayBrightnessCache cache;
    EXPECT_FALSE(cache.HasFreshTargets(1000));

    std::vector<DisplayBrightness> initial{
        {.id = L"wmi0", .name = L"Built-in", .primary = true, .internal = true, .transport = BrightnessTransport::Wmi, .brightness = 40},
        {.id = L"ddc1", .name = L"External", .primary = false, .internal = false, .transport = BrightnessTransport::DdcCi, .brightness = -1},
    };
    const uint64_t gen0 = cache.generation;
    cache.Store(initial, 1000, gen0);
    EXPECT_TRUE(cache.HasFreshTargets(1000));
    EXPECT_TRUE(cache.HasFreshTargets(5999));
    EXPECT_FALSE(cache.HasFreshTargets(6000)) << "cache expires at TTL boundary";
    EXPECT_FALSE(cache.HasFreshTargets(900)) << "clock earlier than populatedAtMs is not treated as fresh";

    cache.UpdateBrightness(75);
    EXPECT_EQ(cache.targets[0].brightness, 75);
    EXPECT_EQ(cache.targets[1].brightness, -1) << "non-adjustable target stays -1";

    // Invalidation clears targets and bumps generation so an in-flight discovery cannot repopulate stale data.
    cache.Invalidate();
    EXPECT_FALSE(cache.HasFreshTargets(1500));
    EXPECT_TRUE(cache.targets.empty());
    cache.Store(initial, 1500, gen0);
    EXPECT_FALSE(cache.HasFreshTargets(1500)) << "stale generation store is ignored after Invalidate()";

    cache.Store(initial, 1500, cache.generation);
    EXPECT_TRUE(cache.HasFreshTargets(1500));
}
