#include "ui/buoy_model.h"
#include "ui/moonrise_model.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace atrium;

namespace {

BuoyTuning ShortTuning()
{
    BuoyTuning tuning;
    tuning.riseMs = 100.0;
    tuning.interfaceMs = 50.0;
    tuning.oscillateMs = 50.0;
    tuning.holdMs = 80.0;
    tuning.initialSplashStrength = 0.0f;
    tuning.sinkSplashStrength = 0.0f;
    return tuning;
}

TEST(BuoyModelTest, RiseStableThenFall)
{
    const BuoyTuning tuning = ShortTuning();
    BuoyModel model;
    model.Begin(0.0, 7, tuning);
    bool sawStable = false;
    for (int i = 1; i <= 60; ++i) {
        model.Step(i * 16.0, 0.0f, 0.0f);
        sawStable = sawStable || model.Phase() == BuoyPhase::Stable;
    }
    EXPECT_TRUE(sawStable);
    EXPECT_TRUE(model.Phase() == BuoyPhase::Disappear || model.Phase() == BuoyPhase::Done);
}

TEST(BuoyModelTest, LowFloatStaysUntilClicked)
{
    BuoyTuning tuning = ShortTuning();
    tuning.noAutoFall = true;
    BuoyModel model;
    model.Begin(0.0, 11, tuning);
    BuoyFrame frame;
    for (int i = 1; i <= 70; ++i)
        frame = model.Step(i * 16.0, 0.0f, 0.0f);

    EXPECT_EQ(model.Phase(), BuoyPhase::LowFloat);
    EXPECT_TRUE(model.Clickable());
    EXPECT_NEAR(frame.opacity, tuning.lowFloatIconOpacity, 0.001f);
    EXPECT_NEAR(frame.contactDepth, tuning.lowFloatSubmerge, 0.08f);

    model.Dismiss(70.0 * 16.0);
    EXPECT_TRUE(model.Phase() == BuoyPhase::Disappear || model.Phase() == BuoyPhase::Done);
    EXPECT_FALSE(model.Clickable());
}

TEST(BuoyModelTest, RepeatTriggerExtendsStable)
{
    const BuoyTuning tuning = ShortTuning();
    BuoyModel model;
    model.Begin(0.0, 13, tuning);
    double stableAt = 0.0;
    for (int i = 1; i <= 50; ++i) {
        model.Step(i * 16.0, 0.0f, 0.0f);
        if (model.Phase() == BuoyPhase::Stable) {
            stableAt = i * 16.0;
            break;
        }
    }
    ASSERT_GT(stableAt, 0.0);

    model.Trigger(stableAt);
    model.Step(stableAt + 16.0, 0.0f, 0.0f);
    EXPECT_EQ(model.Phase(), BuoyPhase::Stable);
}

TEST(BuoyModelTest, RepeatDebounceIsMeasuredFromTheLastNotice)
{
    EXPECT_TRUE(BuoyRepeatAllowed(100.0, 0.0, 100.0));
    EXPECT_FALSE(BuoyRepeatAllowed(99.9, 0.0, 100.0));
    EXPECT_TRUE(BuoyRepeatAllowed(1000.0, 100.0, 100.0));
}

TEST(MoonSeaModelTest, SamplesStayFiniteAndSplashChangesTheField)
{
    MoonSeaTuning tuning;
    tuning.waveCount = 3;
    tuning.samples = 24;
    tuning.edgeFade = 40.0f;
    MoonSeaModel sea;
    sea.Begin(0.0, 17, tuning);
    const MoonSeaSample before = sea.Sample(120.0f, 0.2f, 200.0);
    EXPECT_TRUE(std::isfinite(before.height));
    EXPECT_TRUE(std::isfinite(before.slope));
    EXPECT_TRUE(std::isfinite(before.foam));
    EXPECT_GT(sea.Tuning().edgeFade, 0.0f);

    sea.AddSplash(120.0f, 200.0, 21, 1.0f);
    const MoonSeaSample after = sea.Sample(120.0f, 0.2f, 216.0);
    EXPECT_TRUE(std::isfinite(after.height));
    EXPECT_TRUE(std::isfinite(after.foam));
    EXPECT_NE(before.height, after.height);
}

} // namespace
