#include "ui/moonrise_model.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace atrium {

uint32_t MoonSeedFor(const std::wstring& key, uint64_t tick, uint32_t salt)
{
    uint32_t h = 2166136261u;
    for (const wchar_t c : key) {
        h ^= uint32_t(c);
        h *= 16777619u;
    }
    h ^= uint32_t(tick);
    h *= 16777619u;
    h ^= uint32_t(tick >> 32);
    h ^= salt;
    h *= 16777619u;
    return h ? h : 1u;
}

void MoonSeaModel::Begin(double now, uint32_t seed, const MoonSeaTuning& tuning)
{
    (void)now;
    tuning_ = tuning;
    waveCount_ = std::clamp(tuning_.waveCount, 2, kMaxWaves);
    std::mt19937 rng(seed ? seed : 1u);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const auto draw = [&](float a, float b) { return a + (b - a) * unit(rng); };
    const float lmin = std::max(4.0f, tuning_.wavelengthMin);
    const float lmax = std::max(lmin + 1.0f, tuning_.wavelengthMax);
    for (int i = 0; i < waveCount_; ++i) {
        MoonSeaWave& w = waves_[size_t(i)];
        const float u = waveCount_ > 1 ? float(i) / float(waveCount_ - 1) : 0.0f;
        w.length = lmin * std::pow(lmax / lmin, u);
        w.k = 6.2831853f / w.length;
        w.omega = std::sqrt(std::max(0.01f, tuning_.gravity) * w.k) * std::clamp(tuning_.speed, 0.1f, 4.0f);
        w.amp = tuning_.amplitude * (0.46f - 0.055f * float(i));
        w.phase = draw(0.0f, 6.2831853f);
        w.direction = (i % 2 == 0) ? 1.0f : -1.0f;
        w.steepness = std::clamp(tuning_.steepness * (0.90f - 0.08f * float(i)), 0.0f, 0.8f);
    }
    contacts_ = {};
    contactSources_ = {};
    nextContact_ = 0;
    nextContactSource_ = 0;
}

MoonSeaSample MoonSeaModel::Sample(float along, float seconds, double now) const
{
    float height = 0;
    float slope = 0;
    float foam = 0;
    float dx = 0;
    for (int i = 0; i < waveCount_; ++i) {
        const MoonSeaWave& w = waves_[size_t(i)];
        const float phase = w.k * w.direction * along - w.omega * seconds + w.phase;
        const float s = std::sin(phase);
        const float c = std::cos(phase);
        height += w.amp * c;
        slope += -w.amp * w.k * s;
        dx += -w.steepness * w.amp / std::max(0.001f, w.k) * s;
    }
    // A continuous immersion source: the ball pushes the surface down while it
    // enters, with a raised rim conserving the displaced volume. It stays after
    // full immersion as a short decaying afterglow.
    if (tuning_.contactDepression > 0.01f && tuning_.contactDepressionSpread > 1.0f) {
        const float sigma = tuning_.contactDepressionSpread;
        const float sigmaR = std::max(2.0f, sigma * 0.55f);
        const float sigmaPush = std::max(2.0f, tuning_.contactPushSpread);
        for (const MoonContact& c : contactSources_) {
            if (c.start <= 0)
                continue;
            float depth = std::clamp(c.depth, 0.0f, 1.0f);
            float push = c.push;
            if (!c.active && c.last > 0) {
                const double after = std::max(0.0, now - c.last);
                const float fade = float(std::exp(-after / std::max(1.0f, tuning_.contactFadeMs)));
                depth *= fade;
                push *= fade;
            }
            if (depth <= 0.001f && std::abs(push) <= 0.001f)
                continue;
            const float d = along - c.along;
            const float g = std::exp(-(d * d) / (2.0f * sigma * sigma));
            height -= tuning_.contactDepression * depth * g;
            slope += tuning_.contactDepression * depth * g * d / (sigma * sigma);
            const float x = std::abs(d) - tuning_.contactRimOffset;
            const float rg = std::exp(-(x * x) / (2.0f * sigmaR * sigmaR));
            height += tuning_.contactRimAmplitude * depth * rg;
            const float sgn = d < 0 ? -1.0f : 1.0f;
            slope += -tuning_.contactRimAmplitude * depth * rg * x / (sigmaR * sigmaR) * sgn;
            // Signed water-surface push from the icon's vertical velocity:
            // upward motion raises the water, downward motion depresses it.
            if (std::abs(push) > 0.001f) {
                const float gp = std::exp(-(d * d) / (2.0f * sigmaPush * sigmaPush));
                height += push * gp;
                slope += -push * gp * d / (sigmaPush * sigmaPush);
            }
            foam += tuning_.contactFoam * depth * g;
        }
    }
    // Contact impulses: each splash contributes independently at its own DIP
    // position; the field decays with distance and age, so overlapping balls do
    // not erase one another's waves.
    if (tuning_.splashAmplitude > 0.01f && tuning_.splashSpread > 1.0f) {
        const float k = 6.2831853f / std::max(4.0f, tuning_.splashWavelength);
        for (const MoonSplash& s : contacts_) {
            if (!s.contact || s.start <= 0)
                continue;
            const double ageMs = now - s.start;
            if (ageMs < 0 || ageMs >= tuning_.splashLifeMs)
                continue;
            const float age = float(ageMs / std::max(1.0f, tuning_.splashLifeMs));
            const float d = along - s.along;
            const float envelope = std::exp(-std::abs(d) / tuning_.splashSpread) * (1.0f - age);
            const float seedPhase = float(s.seed % 628u) * 0.01f;
            const float phase = k * d - age * tuning_.splashSpeed * 6.2831853f + seedPhase;
            const float wave = std::cos(phase);
            height += tuning_.splashAmplitude * s.strength * envelope * wave;
            slope += -tuning_.splashAmplitude * s.strength * envelope * std::sin(phase) * k;
            foam += tuning_.splashFoam * s.strength * envelope;
        }
    }
    return MoonSeaSample{along + dx, height, slope, std::clamp(foam, 0.0f, 1.0f)};
}

void MoonSeaModel::AddSplash(float along, double now, uint32_t seed, float strength)
{
    MoonSplash& s = contacts_[size_t(nextContact_++ % kContacts)];
    s.along = std::max(0.0f, along);
    s.start = now;
    s.seed = seed;
    s.strength = std::clamp(strength, 0.1f, 2.0f);
    s.contact = true;
}

void MoonSeaModel::SetContact(uint32_t id, float along, float depth, bool active, double now, float push)
{
    MoonContact* found = nullptr;
    for (MoonContact& c : contactSources_) {
        if (c.start > 0 && c.id == id) {
            found = &c;
            break;
        }
    }
    if (!active) {
        if (found) {
            found->active = false;
            found->last = now;
        }
        return;
    }
    if (!found) {
        MoonContact& c = contactSources_[size_t(nextContactSource_++ % kContactSources)];
        c = {};
        c.id = id;
        found = &c;
    } else if (!found->active) {
        found->start = now;
        found->depth = 0;
    }
    if (found->start <= 0)
        found->start = now;
    found->along = along;
    found->depth = std::clamp(depth, 0.0f, 1.0f);
    found->push = std::clamp(push, -12.0f, 12.0f);
    found->last = now;
    found->active = true;
}

} // namespace atrium
