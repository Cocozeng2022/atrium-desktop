// The buoy: the app icon itself, floating up out of the sea. No glass ball,
// halo, cloud or ball water. A vertical spring/damper with buoyancy, gravity
// and drag drives the five stages; the sea is read only through its height and
// slope, and the same sea height field receives the contact depression.
#pragma once

#include <cstdint>
#include <string>

namespace atrium {

enum class BuoyPhase { Hidden, Rise, Interface, Oscillate, Stable, LowFloat, Disappear, Done };

struct BuoyTuning {
    float iconSize = 40.0f;       // DIP, the Dock icon itself
    bool noAutoFall = false;      // setting: stable end enters LowFloat instead of sinking
    float lowFloatSubmerge = 0.50f;   // fraction of the icon below the waterline
    float lowFloatIconOpacity = 0.55f;
    float lowFloatSeaOpacity = 0.60f;
    float lowFloatPeriod = 0.55f;     // spring response into the low float
    float lowFloatDamping = 0.82f;
    float lowFloatSurfacePushScale = 0.20f;
    float draft = 5.0f;           // stable centre below the waterline
    float startDepth = 24.0f;     // extra distance below the screen/sea at start
    double riseMs = 1100.0;
    double interfaceMs = 240.0;
    double oscillateMs = 650.0;
    double holdMs = 3200.0;       // stable floating time (settings override)
    // Sinking departure: after the stable float the buoy falls back through
    // the sea. Gravity dominates buoyancy, drag grows in water, and opacity is
    // not touched until the icon is completely below the screen.
    float sinkGravity = 520.0f;      // DIP/s^2 downward
    float sinkBuoyancy = 90.0f;      // DIP/s^2 upward at full submersion
    float sinkDrag = 4.0f;           // 1/s velocity damping
    float sinkInitialSpeed = 4.0f;   // DIP/s downward at release
    float sinkExitMargin = 8.0f;     // fully below the sea/screen by this much
    double sinkFadeMs = 180.0;       // only after completely off-screen
    float sinkSplashStrength = 0.75f; // water entry impulse at release
    // Spring/damper for interface, oscillation and stable floating.
    float interfacePeriod = 0.42f; // seconds
    float interfaceDamping = 0.62f;
    float stablePeriod = 0.30f;
    float stableDamping = 0.72f;
    float waveCoupling = 1.0f;     // stable rides the same sea height, same phase
    float surfacePushGain = 4.5f;  // water pushed up by upward icon speed
    float surfacePushSpeed = 140.0f; // DIP/s reference
    float surfacePushMax = 7.0f;   // DIP
    float surfacePushStableScale = 0.35f;
    float underwaterExtinction = 2.2f;
    float underwaterMinAlpha = 0.10f;
    // Rise rotation: integrated angle/angular velocity from righting, drag and
    // flow torque. The initial random pose is only the initial state.
    float riseInertia = 1.0f;
    float riseAngularDamping = 3.5f;
    float riseSurfaceDamping = 8.0f; // extra settle as the buoy reaches the surface
    float riseRightingStiffness = 8.0f;
    float riseFlowTorque = 2.0f;
    float riseFlowFrequency = 2.2f;
    float riseWaveTiltGain = 0.8f;
    float riseInitialAngularSpeedDeg = 15.0f;
    float riseMaxAngularSpeed = 4.0f;
    float riseMaxTiltDeg = 70.0f;
    float tiltMaxDeg = 15.0f;
    float randomTiltDeg = 35.0f;
    float tiltSlopeGain = 0.55f;   // wave slope to tilt (rad per rad)
    // Wave righting during interface/oscillation/stable. Active righting is
    // skipped when the angle is already within the wave-state threshold.
    float rightingThresholdDeg = 3.0f;
    float rightingStiffness = 10.0f;
    float passiveRightingStiffness = 1.2f;
    float rightingDamping = 2.5f;
    float rightingInertia = 1.0f;
    float rightingFlowTorque = 0.6f;
    float rightingFlowFrequency = 1.7f;
    float rightingMaxAngularSpeed = 2.5f;
    float breakthroughStrength = 1.8f;
    float breakthroughSpeedRef = 160.0f;
    double seaFadeInMs = 450.0;
    double seaFadeOutMs = 700.0;
    float seaFadeOutCap = 0.80f;
    float breakthroughAsymmetry = 0.35f;
    float breakthroughSideRadii = 0.6f;
    int breakthroughParticles = 18;
    int breakthroughBubbles = 7;
    float breakthroughCountJitter = 0.45f;
    double particleLifeMs = 700.0;
    float particleGravity = 260.0f;
    float particleDrag = 1.6f;
    float particleSpeed = 120.0f;
    float particleSize = 1.2f;
    float particleGlow = 0.55f;
    double particleLightFadeMs = 1400.0;
    float particleLightFadeCurve = 1.6f;
    float particleLightJitter = 0.35f;
    float particleSurfaceLightSize = 2.6f;
    float particleSurfaceLightAlpha = 0.22f;
    bool particleGlowEnabled = true;
    float particleGlowFrequency = 18.0f;
    float initialSplashStrength = 0.55f;
    double repeatDebounceMs = 1000.0;
    int maxFps = 60;
};

struct BuoyFrame {
    bool active = false;
    BuoyPhase phase = BuoyPhase::Hidden;
    float perp = 0;        // centre distance inward from the sea, DIP
    float half = 0;        // icon half size, DIP
    float scale = 1;
    float opacity = 1;
    float angle = 0;       // radians, clockwise, integrated during rise
    bool contact = false;  // the icon touches the sea
    float contactDepth = 0; // 0 above water, 1 fully under at first contact
    bool splash = false;   // one frame at a contact impulse
    float splashStrength = 1;
    bool breakthrough = false; // one frame as the icon breaks the surface
    float breakthroughStrength = 1.0f;
    bool clickable = false;
    float surfacePush = 0; // signed DIP: + raises, - depresses the sea
    float sinkProgress = 0; // 0 at release, 1 when fully below screen
    bool sinkComplete = false;
};

inline bool BuoyRepeatAllowed(double now, double lastNotice, double debounceMs) { return now - lastNotice >= debounceMs; }

class BuoyModel {
public:
    void Begin(double now, uint32_t seed, const BuoyTuning& tuning);
    void Trigger(double now); // a newer notification: extend stable, or restart from below
    void Dismiss(double now); // click: disappear only while stable or low-floating
    BuoyFrame Step(double now, float waveHeight, float waveSlope);
    void Cancel();

    bool Running() const { return phase_ != BuoyPhase::Done && phase_ != BuoyPhase::Hidden; }
    bool Clickable() const { return phase_ == BuoyPhase::Stable || phase_ == BuoyPhase::LowFloat; }
    BuoyPhase Phase() const { return phase_; }
    const BuoyTuning& GetTuning() const { return tuning_; }

private:
    void Restart(double now);
    void StartSink(double now);
    void StepSink(double now, float dt, BuoyFrame& f);
    void EnterLowFloat(double now);
    float Half() const { return tuning_.iconSize * 0.5f; }
    float Equilibrium() const { return Half() - tuning_.draft; }
    void EnterStable(double now);
    void IntegrateRighting(double now, float waveSlope, float dt);

    BuoyTuning tuning_{};
    BuoyPhase phase_ = BuoyPhase::Hidden;
    double riseStart_ = 0;
    double contactAt_ = 0;
    double interfaceStart_ = 0;
    double oscillateStart_ = 0;
    double stableStart_ = 0;
    double stableEnd_ = 0;
    double disappearStart_ = 0;
    double fadeStart_ = 0;
    double lastStep_ = 0;
    float startPerp_ = 0;
    float perp_ = 0;
    float vel_ = 0;
    float randomAngle_ = 0;
    float angle_ = 0;
    float angularVel_ = 0;
    float initialAngularSpeed_ = 0;
    bool splash_ = false;
    float splashStrength_ = 1;
    bool breakthrough_ = false;
};

} // namespace atrium
