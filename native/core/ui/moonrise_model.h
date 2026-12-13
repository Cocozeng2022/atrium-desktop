// The shared sea field for the buoy: spectrum, contact heights and specular
// sampling. No glass ball, halo, cloud or ball water lives here.
#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace atrium {

enum class MoonEdge { Bottom, Top, Left, Right };
// The thin sea's own spectrum and the contact height-field sources raised by
// buoy immersion. Shared by every buoy on a Dock.
// A one-dimensional deep-water spectrum: several gravity-capillary wave
// trains, each with its own wavelength, dispersion frequency and steepness.
// The horizontal Gerstner squeeze is small so a thin Dock sea keeps a stable
// polygon; height and slope are both returned so specular light follows water.
struct MoonSeaWave {
    float amp = 0;
    float length = 80;
    float k = 0.0785f;
    float phase = 0;
    float omega = 2;
    float direction = 1;
    float steepness = 0.2f;
};

struct MoonSeaTuning {
    int waveCount = 5;              // 2..6 spectral layers
    float wavelengthMin = 36;      // DIP, shortest ripple
    float wavelengthMax = 240;     // DIP, longest swell
    float gravity = 220.0f;        // DIP/s^2, deep-water dispersion
    float speed = 1.0f;            // frequency multiplier
    float steepness = 0.28f;       // 0..0.8 Gerstner choppiness
    float amplitude = 1.69f;       // previous 1.30 raised another +30%
    int samples = 56;              // surface samples across the Dock length
    int contours = 2;              // extra translucent crest bands
    // Real specular highlights: N from the same height/slope field, with
    // configurable light/view directions and Phong exponent. No line sprites.
    int specularDensity = 56;      // highlight samples across the sea
    float specularPower = 48.0f;
    float specularStrength = 0.62f;
    float specularThreshold = 0.08f;
    float specularSize = 2.4f;     // DIP
    float lightX = 0.35f;
    float lightY = 0.55f;
    float lightZ = 0.75f;
    float viewX = 0.0f;
    float viewY = 0.0f;
    float viewZ = 1.0f;
    // Contact impulse: a larger real-time wave field that sums per splash and
    // decays with both distance and age, returning to the ambient spectrum.
    float splashAmplitude = 3.2f;   // DIP at contact
    float splashSpread = 62.0f;     // DIP e-folding distance
    float splashLifeMs = 880.0f;
    float splashWavelength = 86.0f; // DIP
    float splashSpeed = 0.9f;       // phase speed multiplier
    // Continuous contact: a real depression at the ball's position, a raised
    // displaced rim, and a short afterglow so full immersion has its own stage.
    float contactDepression = 3.4f;      // DIP at full immersion
    float contactDepressionSpread = 24.0f;
    float contactRimAmplitude = 1.0f;
    float contactRimOffset = 17.0f;
    float contactFadeMs = 520.0f;
    float contactPushSpread = 28.0f; // sea bulge/depression from icon velocity
    float contactFoam = 0.0f;       // no standing foam from sustained displacement
    float splashFoam = 0.90f;       // foam from contact/breakthrough impulses
    float foamThreshold = 0.08f;
    float foamThickness = 2.2f;     // DIP band on the sea surface
    // Liquid-glass sea: neutral body, no blue water colour, and a faint flowing
    // rainbow band. Strength is intentionally low to avoid visual noise.
    float glassOpacity = 0.12f;
    float edgeFade = 40.0f; // DIP at both ends of the sea; 0 disables the soft ends
    float rainbowStrength = 0.055f;
    float rainbowSpeed = 0.10f;
    float rainbowCycles = 1.2f;
    float rainbowThickness = 1.8f;
    int contactAfterglowMs = 1200; // surface depression/rings outlive the ball
};

struct MoonSeaSample {
    float x = 0;       // horizontally squeezed surface x, DIP
    float height = 0;  // signed DIP offset, positive = into the screen
    float slope = 0;   // d(height)/d(x), for specular normal
    float foam = 0;    // 0..1 whitewater from the same sea state
};

struct MoonSplash {
    float along = 0; // DIP along the sea length
    double start = 0;
    uint32_t seed = 0;
    float strength = 1;
    bool contact = true;
};

// A continuous contact source owned by one falling ball. Its depth follows the
// ball's immersion (0 at first touch, 1 when fully under), and the surface
// depression, displaced rim and ripples are sampled from it every frame.
struct MoonContact {
    uint32_t id = 0;
    float along = 0;
    float depth = 0;
    float push = 0; // signed DIP, + raises, - depresses
    double start = 0;
    double last = 0;
    bool active = false;
};

class MoonSeaModel {
public:
    static constexpr int kMaxWaves = 6;
    static constexpr int kMaxSamples = 96;
    static constexpr int kContacts = 24; // independent contact impulses
    static constexpr int kContactSources = 24;
    void Begin(double now, uint32_t seed, const MoonSeaTuning& tuning = {});
    // `now` is the absolute frame time (ms), so contact waves are evaluated in
    // real time and every independent splash contributes at its own position.
    MoonSeaSample Sample(float along, float seconds, double now) const;
    const MoonSeaTuning& Tuning() const { return tuning_; }
    void AddSplash(float along, double now, uint32_t seed, float strength = 1.0f);
    // A continuous source for one ball: depth 0 at first touch, 1 fully under.
    void SetContact(uint32_t id, float along, float depth, bool active, double now, float push = 0.0f);

private:
    MoonSeaTuning tuning_{};
    std::array<MoonSeaWave, kMaxWaves> waves_{};
    std::array<MoonSplash, kContacts> contacts_{};
    std::array<MoonContact, kContactSources> contactSources_{};
    int waveCount_ = 0;
    int nextContact_ = 0;
    int nextContactSource_ = 0;
};

uint32_t MoonSeedFor(const std::wstring& key, uint64_t tick, uint32_t salt = 0);

} // namespace atrium
