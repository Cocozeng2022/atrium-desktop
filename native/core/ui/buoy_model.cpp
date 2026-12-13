#include "ui/buoy_model.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace atrium {

namespace {
constexpr float kPi = std::numbers::pi_v<float>;

float Spring(float perp, float vel, float target, float period, float damping, float dt)
{
    const float omega = 2.0f * kPi / std::max(0.02f, period);
    const float a = -omega * omega * (perp - target) - 2.0f * damping * omega * vel;
    return vel + a * dt;
}
} // namespace

void BuoyModel::Begin(double now, uint32_t seed, const BuoyTuning& tuning)
{
    tuning_ = tuning;
    phase_ = BuoyPhase::Rise;
    riseStart_ = now;
    lastStep_ = now;
    contactAt_ = 0;
    interfaceStart_ = 0;
    oscillateStart_ = 0;
    stableStart_ = 0;
    stableEnd_ = 0;
    disappearStart_ = 0;
    fadeStart_ = 0;
    startPerp_ = -Half() - std::max(0.0f, tuning_.startDepth);
    perp_ = startPerp_;
    vel_ = 0;
    std::mt19937 rng(seed ? seed : 1u);
    std::uniform_real_distribution<float> angle(-tuning_.randomTiltDeg, tuning_.randomTiltDeg);
    randomAngle_ = angle(rng) * kPi / 180.0f;
    angle_ = randomAngle_;
    std::uniform_real_distribution<float> spin(-tuning_.riseInitialAngularSpeedDeg, tuning_.riseInitialAngularSpeedDeg);
    initialAngularSpeed_ = spin(rng) * kPi / 180.0f;
    angularVel_ = initialAngularSpeed_;
    splash_ = false;
    splashStrength_ = tuning_.initialSplashStrength;
    breakthrough_ = false;
}

void BuoyModel::Restart(double now)
{
    phase_ = BuoyPhase::Rise;
    riseStart_ = now;
    lastStep_ = now;
    contactAt_ = 0;
    interfaceStart_ = 0;
    oscillateStart_ = 0;
    stableStart_ = 0;
    stableEnd_ = 0;
    disappearStart_ = 0;
    fadeStart_ = 0;
    startPerp_ = -Half() - std::max(0.0f, tuning_.startDepth);
    perp_ = startPerp_;
    vel_ = 0;
    angle_ = randomAngle_;
    angularVel_ = initialAngularSpeed_;
    splash_ = false;
    splashStrength_ = tuning_.initialSplashStrength;
    breakthrough_ = false;
}

void BuoyModel::Trigger(double now)
{
    if (!Running())
        return;
    if (phase_ == BuoyPhase::Stable) {
        stableEnd_ = std::max(stableEnd_, now + tuning_.holdMs);
    } else if (phase_ == BuoyPhase::LowFloat || phase_ == BuoyPhase::Disappear) {
        Restart(now);
    }
}

void BuoyModel::Dismiss(double now)
{
    if (phase_ != BuoyPhase::Stable && phase_ != BuoyPhase::LowFloat)
        return;
    StartSink(now);
}

void BuoyModel::EnterStable(double now)
{
    phase_ = BuoyPhase::Stable;
    stableStart_ = now;
    stableEnd_ = now + std::max(0.0, tuning_.holdMs);
}

void BuoyModel::EnterLowFloat(double now)
{
    phase_ = BuoyPhase::LowFloat;
    stableEnd_ = now;
}

void BuoyModel::IntegrateRighting(double now, float waveSlope, float dt)
{
    const float tiltMax = std::max(0.0f, tuning_.tiltMaxDeg) * kPi / 180.0f;
    const float target = std::clamp(waveSlope * tuning_.tiltSlopeGain, -tiltMax, tiltMax);
    const float error = angle_ - target;
    const float threshold = std::max(0.0f, tuning_.rightingThresholdDeg) * kPi / 180.0f;
    const float active = std::abs(error) > threshold ? 1.0f : 0.0f;
    const float flow = tuning_.rightingFlowTorque * std::sin(float(now / 1000.0) * tuning_.rightingFlowFrequency + randomAngle_ * 3.1f);
    const float torque = -(active * tuning_.rightingStiffness + tuning_.passiveRightingStiffness) * error + flow;
    const float inertia = std::max(0.05f, tuning_.rightingInertia);
    angularVel_ += (torque - tuning_.rightingDamping * angularVel_) * dt / inertia;
    const float maxSpin = std::max(0.05f, tuning_.rightingMaxAngularSpeed);
    angularVel_ = std::clamp(angularVel_, -maxSpin, maxSpin);
    angle_ = std::clamp(angle_ + angularVel_ * dt, -std::max(tiltMax, tuning_.riseMaxTiltDeg * kPi / 180.0f),
                        std::max(tiltMax, tuning_.riseMaxTiltDeg * kPi / 180.0f));
}

void BuoyModel::StartSink(double now)
{
    phase_ = BuoyPhase::Disappear;
    disappearStart_ = now;
    fadeStart_ = 0;
    vel_ = -std::max(0.0f, tuning_.sinkInitialSpeed);
    splash_ = true;
    splashStrength_ = tuning_.sinkSplashStrength;
}

void BuoyModel::StepSink(double now, float dt, BuoyFrame& f)
{
    // Fall back through the sea. Gravity dominates the residual buoyancy,
    // water drag resists the motion, and the contact source keeps the same
    // height field coupled to the sinking icon. Opacity is untouched while
    // any part of the icon can still be seen; fading starts only after the
    // icon is completely below the screen edge.
    if (disappearStart_ <= 0)
        disappearStart_ = now;
    const float half = Half();
    const float eq = Equilibrium();
    const float submerged = std::clamp((half - perp_) / std::max(1.0f, 2.0f * half), 0.0f, 1.0f);
    const float accel = -tuning_.sinkGravity + tuning_.sinkBuoyancy * submerged - tuning_.sinkDrag * vel_;
    vel_ += accel * dt;
    perp_ += vel_ * dt;
    const float top = perp_ + half;
    const float startTop = eq + half;
    const float endTop = -std::max(0.0f, tuning_.sinkExitMargin);
    f.sinkProgress = std::clamp((startTop - top) / std::max(1.0f, startTop - endTop), 0.0f, 1.0f);
    if (fadeStart_ <= 0 && top <= endTop)
        fadeStart_ = now;
    f.sinkComplete = fadeStart_ > 0;
    float opacity = 1.0f;
    if (fadeStart_ > 0)
        opacity = float(std::clamp(1.0 - (now - fadeStart_) / std::max(1.0, tuning_.sinkFadeMs), 0.0, 1.0));
    f.scale = 1.0f;
    f.opacity = opacity;
    f.phase = phase_;
    if (fadeStart_ > 0 && now - fadeStart_ >= tuning_.sinkFadeMs) {
        phase_ = BuoyPhase::Done;
        f.active = false;
        f.phase = phase_;
    }
}

BuoyFrame BuoyModel::Step(double now, float waveHeight, float waveSlope)
{
    BuoyFrame f;
    if (!Running())
        return f;
    const float half = Half();
    const float eq = Equilibrium();
    const float dt = float(std::clamp((now - lastStep_) / 1000.0, 0.0, 0.05));
    lastStep_ = now;
    f.half = half;
    f.splash = false;

    if (phase_ == BuoyPhase::Rise) {
        const double duration = std::max(1.0, tuning_.riseMs);
        const float u = float(std::clamp((now - riseStart_) / duration, 0.0, 1.0));
        // Starts at rest, accelerates, then approaches the surface with a
        // terminal speed set by damping. The derivative is still positive at
        // the end, giving the interface stage its upward momentum.
        const float e = std::exp(-4.0f * u);
        const float s = 1.0f - e * (1.0f + 4.0f * u);
        const float previous = perp_;
        perp_ = startPerp_ + (-half - startPerp_) * s;
        if (dt > 0.0001f)
            vel_ = (perp_ - previous) / dt;
        // Physical rotation: the random starting pose is only the initial
        // condition. Righting torque, water drag and a deterministic flow torque
        // are integrated with the same dt as the vertical motion.
        const float submerged = std::clamp((half - perp_) / std::max(1.0f, 2.0f * half), 0.0f, 1.0f);
        const float tiltMax = std::max(0.0f, tuning_.riseMaxTiltDeg) * kPi / 180.0f;
        const float waveTilt = std::clamp(waveSlope * tuning_.riseWaveTiltGain, -tiltMax, tiltMax);
        const float flow =
            tuning_.riseFlowTorque * submerged * (1.0f - 0.7f * u) * std::sin(float(now / 1000.0) * tuning_.riseFlowFrequency + randomAngle_ * 3.1f);
        const float torque = -tuning_.riseRightingStiffness * (angle_ - waveTilt) * submerged + flow;
        const float inertia = std::max(0.05f, tuning_.riseInertia);
        const float surfaceSettle = std::clamp((u - 0.55f) / 0.45f, 0.0f, 1.0f);
        const float angularDamping = tuning_.riseAngularDamping + tuning_.riseSurfaceDamping * surfaceSettle * surfaceSettle;
        angularVel_ += (torque - angularDamping * angularVel_) * dt / inertia;
        const float maxSpin = std::max(0.05f, tuning_.riseMaxAngularSpeed);
        angularVel_ = std::clamp(angularVel_, -maxSpin, maxSpin);
        angle_ = std::clamp(angle_ + angularVel_ * dt, -tiltMax, tiltMax);
        if (u >= 1.0f) {
            perp_ = -half;
            vel_ = (half + startPerp_) / float(duration / 1000.0) * (16.0f * std::exp(-4.0f));
            phase_ = BuoyPhase::Interface;
            interfaceStart_ = now;
            contactAt_ = now;
            splash_ = true;
            splashStrength_ = tuning_.initialSplashStrength;
        }
        f.phase = phase_;
    } else if (phase_ == BuoyPhase::Interface || phase_ == BuoyPhase::Oscillate) {
        const float target = eq + tuning_.waveCoupling * waveHeight;
        vel_ = Spring(perp_, vel_, target, tuning_.interfacePeriod, tuning_.interfaceDamping, dt);
        perp_ += vel_ * dt;
        if (perp_ > half) {
            // The buoy must not jump clear of the water: cap the first
            // overshoot at the waterline and let the spring pull it back.
            perp_ = half;
            vel_ = std::min(vel_, 0.0f);
        }
        IntegrateRighting(now, waveSlope, dt);
        if (phase_ == BuoyPhase::Interface && !breakthrough_ && perp_ >= 0.0f) {
            breakthrough_ = true;
        }
        if (phase_ == BuoyPhase::Interface && now - interfaceStart_ >= tuning_.interfaceMs) {
            phase_ = BuoyPhase::Oscillate;
            oscillateStart_ = now;
        }
        if (phase_ == BuoyPhase::Oscillate && now - oscillateStart_ >= tuning_.oscillateMs) {
            EnterStable(now);
        }
        f.phase = phase_;
    } else if (phase_ == BuoyPhase::Stable) {
        // The stable buoy rides the same sampled wave height with the same
        // phase: no independent spring lag, so its waterline cannot drift away
        // from the neighbouring surface.
        const float target = eq + tuning_.waveCoupling * waveHeight;
        const float previous = perp_;
        perp_ = target;
        if (dt > 0.0001f)
            vel_ = (perp_ - previous) / dt;
        IntegrateRighting(now, waveSlope, dt);
        if (now >= stableEnd_) {
            if (tuning_.noAutoFall)
                EnterLowFloat(now);
            else
                StartSink(now);
        }
        f.phase = phase_;
    } else if (phase_ == BuoyPhase::LowFloat) {
        // The low float is a persistent, clickable rest state. Its centre sits
        // lower by the configured submerged fraction, the icon and sea are
        // faded by their configured opacities, and it never times out.
        const float lowBase = half * (1.0f - 2.0f * std::clamp(tuning_.lowFloatSubmerge, 0.0f, 1.0f));
        const float target = lowBase + tuning_.waveCoupling * waveHeight;
        vel_ = Spring(perp_, vel_, target, tuning_.lowFloatPeriod, tuning_.lowFloatDamping, dt);
        perp_ += vel_ * dt;
        IntegrateRighting(now, waveSlope, dt);
        f.opacity = std::clamp(tuning_.lowFloatIconOpacity, 0.0f, 1.0f);
        f.phase = phase_;
    } else if (phase_ == BuoyPhase::Disappear) {
        StepSink(now, dt, f);
        if (phase_ == BuoyPhase::Done)
            return f;
    } else {
        return f;
    }

    f.active = phase_ != BuoyPhase::Done;
    f.phase = phase_;
    f.perp = perp_;
    f.scale = f.scale;
    f.opacity = f.opacity;
    f.angle = angle_;
    f.clickable = phase_ == BuoyPhase::Stable || phase_ == BuoyPhase::LowFloat;
    f.contact = true; // submerged contact is active from the start
    f.contactDepth = std::clamp((half - perp_) / std::max(1.0f, 2.0f * half), 0.0f, 1.0f);
    const float speedN = std::clamp(vel_ / std::max(1.0f, tuning_.surfacePushSpeed), -1.0f, 1.0f);
    float push = tuning_.surfacePushGain * speedN * (tuning_.iconSize / 40.0f);
    if (phase_ == BuoyPhase::Stable)
        push *= tuning_.surfacePushStableScale;
    else if (phase_ == BuoyPhase::LowFloat)
        push *= tuning_.lowFloatSurfacePushScale;
    else if (phase_ == BuoyPhase::Rise)
        push *= 0.6f;
    else if (phase_ == BuoyPhase::Disappear)
        push *= 1.25f;
    f.surfacePush = std::clamp(push, -tuning_.surfacePushMax, tuning_.surfacePushMax);
    if (splash_) {
        f.splash = true;
        f.splashStrength = splashStrength_;
        splash_ = false;
    }
    if (breakthrough_) {
        f.breakthrough = true;
        const float speed = std::clamp(std::abs(vel_) / std::max(1.0f, tuning_.breakthroughSpeedRef), 0.35f, 2.0f);
        f.breakthroughStrength = tuning_.breakthroughStrength * speed;
        breakthrough_ = false;
    }
    return f;
}

void BuoyModel::Cancel() { phase_ = BuoyPhase::Done; }

} // namespace atrium
