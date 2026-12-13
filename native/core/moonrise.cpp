#include "ui/moonrise.h"

#include "bar.h"
#include "bar_edge.h"
#include "clock.h"
#include "log.h"
#include "ui/popup_theme.h"
#include "ui/surface.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

namespace atrium {

namespace {

D2D1_POINT_2F BallLocal(MoonEdge edge, float along, float perp, float w, float h)
{
    switch (edge) {
    case MoonEdge::Top: return D2D1::Point2F(along, perp);
    case MoonEdge::Left: return D2D1::Point2F(perp, along);
    case MoonEdge::Right: return D2D1::Point2F(w - perp, along);
    case MoonEdge::Bottom:
    default: return D2D1::Point2F(along, h - perp);
    }
}

MoonEdge ToMoonEdge(BarEdge edge)
{
    switch (edge) {
    case BarEdge::Top: return MoonEdge::Top;
    case BarEdge::Left: return MoonEdge::Left;
    case BarEdge::Right: return MoonEdge::Right;
    case BarEdge::Bottom:
    default: return MoonEdge::Bottom;
    }
}

} // namespace

class Moonrise::Host {
public:
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    Host(Host&&) = delete;
    Host& operator=(Host&&) = delete;
    Host(Moonrise& owner, Bar& bar, HINSTANCE instance, const MoonConfig& config)
        : owner_(owner),
          bar_(bar),
          instance_(instance),
          config_(config),
          barEdge_(bar.Edge())
    {
        const RECT br = bar_.BarRect();
        const RECT fallback = bar_.WindowRect();
        barRect_ = (br.right > br.left && br.bottom > br.top) ? br : fallback;
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(bar_.Monitor(), &mi))
            return;
        monitor_ = bar_.Monitor();
        monitorRect_ = mi.rcMonitor;
        valid_ = true;
        UINT dpiX = 96, dpiY = 96;
        if (FAILED(GetDpiForMonitor(monitor_, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0)
            dpiX = 96;
        scale_ = float(dpiX) / 96.0f;

        edge_ = config_.followDock ? ToMoonEdge(barEdge_) : MoonEdge::Bottom;
        const bool horizontal = edge_ == MoonEdge::Bottom || edge_ == MoonEdge::Top;
        if (config_.followDock) {
            if (horizontal) {
                alongStart_ = barRect_.left;
                alongLen_ = barRect_.right - barRect_.left;
            } else {
                alongStart_ = barRect_.top;
                alongLen_ = barRect_.bottom - barRect_.top;
            }
        } else {
            alongLen_ = horizontal ? (barRect_.right - barRect_.left) : (barRect_.bottom - barRect_.top);
            alongStart_ = (monitorRect_.left + monitorRect_.right - alongLen_) / 2;
        }
        if (horizontal) {
            alongLen_ = std::min(alongLen_, int(monitorRect_.right - monitorRect_.left));
            alongStart_ = std::clamp(alongStart_, int(monitorRect_.left), int(monitorRect_.right) - alongLen_);
        } else {
            alongLen_ = std::min(alongLen_, int(monitorRect_.bottom - monitorRect_.top));
            alongStart_ = std::clamp(alongStart_, int(monitorRect_.top), int(monitorRect_.bottom) - alongLen_);
        }
        seaLenDip_ = float(alongLen_) / scale_;
        perpLen_ = std::max(48.0f, config_.buoy.iconSize + 24.0f);
        contentW_ = horizontal ? seaLenDip_ : perpLen_;
        contentH_ = horizontal ? perpLen_ : seaLenDip_;

        RECT rect{};
        const int perpPx = int(std::lround(perpLen_ * scale_));
        switch (edge_) {
        case MoonEdge::Top: rect = RECT{alongStart_, monitorRect_.top, alongStart_ + alongLen_, monitorRect_.top + perpPx}; break;
        case MoonEdge::Left: rect = RECT{monitorRect_.left, alongStart_, monitorRect_.left + perpPx, alongStart_ + alongLen_}; break;
        case MoonEdge::Right: rect = RECT{monitorRect_.right - perpPx, alongStart_, monitorRect_.right, alongStart_ + alongLen_}; break;
        case MoonEdge::Bottom:
        default: rect = RECT{alongStart_, monitorRect_.bottom - perpPx, alongStart_ + alongLen_, monitorRect_.bottom}; break;
        }
        overlayRect_ = rect;
        overlay_ = std::make_unique<Surface>(instance_, L"Atrium Moonrise", false, 0.0f, false, true);
        overlay_->paint = [this](Canvas& c) { Paint(c); };
        overlay_->message = [this](UINT m, WPARAM w, LPARAM, LRESULT& result) {
            if (m == WM_TIMER && w == kWatchTimer) {
                Watch();
                result = 0;
                return true;
            }
            return false;
        };
        std::vector<ShapeDip> gone{ShapeDip{D2D1::RectF(0, 0, 1, 1), 0}};
        gone[0].fade = 1;
        overlay_->SetShapes(gone);
    }

    ~Host() { Stop(); }

    HMONITOR Monitor() const { return monitor_; }
    Bar* OwnerBar() const { return &bar_; }
    bool Empty() const { return moons_.empty(); }
    bool Valid() const { return valid_ && alongLen_ > 0 && overlay_; }

    void Announce(const std::wstring& key, const IconImage& icon)
    {
        if (!Valid())
            return;
        const double now = ClockMs();
        for (auto& m : moons_) {
            if (m.key == key) {
                if (!BuoyRepeatAllowed(now, m.lastNotice, config_.buoy.repeatDebounceMs))
                    return; // the first edge and the same physical flash share one event
                m.lastNotice = now;
                m.model.Trigger(now);
                Log(L"moonrise: repeat %s", key.c_str());
                overlay_->Invalidate();
                return;
            }
        }
        const RECT entry = bar_.EntryRect(key);
        if (entry.right <= entry.left || entry.bottom <= entry.top)
            return;
        const bool horizontal = edge_ == MoonEdge::Bottom || edge_ == MoonEdge::Top;
        float along = 0;
        if (config_.followDock) {
            along = horizontal ? float(entry.left + entry.right) * 0.5f / scale_ - float(alongStart_) / scale_ :
                                 float(entry.top + entry.bottom) * 0.5f / scale_ - float(alongStart_) / scale_;
        } else if (barEdge_ == BarEdge::Left || barEdge_ == BarEdge::Right) {
            const float h = float(std::max<LONG>(1, barRect_.bottom - barRect_.top));
            along = (float(entry.top + entry.bottom) * 0.5f - float(barRect_.top)) / h * seaLenDip_;
        } else {
            const float w = float(std::max<LONG>(1, barRect_.right - barRect_.left));
            along = (float(entry.left + entry.right) * 0.5f - float(barRect_.left)) / w * seaLenDip_;
        }
        Moon moon;
        moon.key = key;
        moon.lastNotice = now;
        moon.contactId = nextContactId_++;
        moon.icon = icon;
        moon.iconPx = int(std::lround(config_.buoy.iconSize * scale_));
        moon.nextIconTry = 0;
        Log(L"moonrise: rise %s", key.c_str());
        moon.iconKey = L"moon:" + key;
        moon.along = std::clamp(along, 0.0f, std::max(0.0f, seaLenDip_));
        const bool first = !visible_;
        moon.startAt = first ? now + std::max(0.0, config_.buoy.seaFadeInMs) : now;
        if (first)
            seaFadeStart_ = now;
        moon.model.Begin(moon.startAt, MoonSeedFor(key, uint64_t(now), 0x4D4F4F4Eu), config_.buoy);
        moons_.push_back(std::move(moon));
        if (!visible_) {
            visible_ = true;
            active_ = true;
            seaStarted_ = true;
            stopPending_ = false;
            sea_.Begin(now, MoonSeedFor(L"sea", uint64_t(now), 0x534541u), config_.sea);
            overlay_->Show(overlayRect_, false, POINT{(overlayRect_.left + overlayRect_.right) / 2, overlayRect_.bottom}, false, true);
            StartTimer();
        }
        overlay_->Invalidate();
    }

    void Cancel() { Stop(); }
    void OnShown() { Stop(); }

    // A flash for an app that already has a ball. The first attention edge
    // creates it; this only extends/rises/spins an existing one.
    bool NotifyAgain(const std::wstring& key)
    {
        if (!Valid())
            return false;
        const double now = ClockMs();
        for (auto& m : moons_) {
            if (m.key != key)
                continue;
            if (!BuoyRepeatAllowed(now, m.lastNotice, config_.buoy.repeatDebounceMs))
                return true; // the same physical flash; do not count it twice
            m.lastNotice = now;
            m.model.Trigger(now);
            if (overlay_)
                overlay_->Invalidate();
            return true;
        }
        return false;
    }

private:
    static constexpr UINT_PTR kWatchTimer = 1;

    struct Moon {
        std::wstring key;
        std::wstring iconKey;
        IconImage icon;
        uint32_t contactId = 0;
        int iconPx = 0;
        double nextIconTry = 0;
        float along = 0;
        double startAt = 0;
        BuoyModel model;
        BuoyFrame frame{};
        double lastNotice = 0;
        std::unique_ptr<Surface> input;
        RECT lastInput{};
    };

    struct SplashParticle {
        float along0 = 0;
        float height0 = 0.5f;
        float vx = 0;
        float vy = 0;
        double start = 0;
        float life = 700;
        float lightLife = 1400;
        float size = 1;
        float phase = 0;
        float glowScale = 1;
        float glowFreq = 1;
        bool bubble = false;
    };

    D2D1_POINT_2F SurfacePoint(float along, float height) const
    {
        const D2D1_POINT_2F p = BallLocal(edge_, std::clamp(along, 0.0f, seaLenDip_), 0.0f, contentW_, contentH_);
        switch (edge_) {
        case MoonEdge::Bottom: return D2D1::Point2F(p.x, p.y - height);
        case MoonEdge::Top: return D2D1::Point2F(p.x, p.y + height);
        case MoonEdge::Left: return D2D1::Point2F(p.x + height, p.y);
        case MoonEdge::Right: return D2D1::Point2F(p.x - height, p.y);
        }
        return p;
    }

    void SpawnBreakthrough(const Moon& m, double now, float strength)
    {
        const int dropsMax = std::clamp(config_.buoy.breakthroughParticles, 0, 64);
        const int bubblesMax = std::clamp(config_.buoy.breakthroughBubbles, 0, 32);
        const float sizeScale = std::max(0.4f, config_.buoy.iconSize / 40.0f);
        uint32_t seed = MoonSeedFor(m.key, uint64_t(now), 0x42554C4Cu);
        auto next = [&seed] {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            return seed;
        };
        const float jitter = std::clamp(config_.buoy.breakthroughCountJitter, 0.0f, 0.9f);
        const int drops = int(std::lround(float(dropsMax) * (1.0f - jitter * float(next() & 1023u) / 1023.0f)));
        const int bubbles = int(std::lround(float(bubblesMax) * (1.0f - jitter * float(next() & 1023u) / 1023.0f)));
        for (int i = 0; i < drops + bubbles; ++i) {
            const bool bubble = i >= drops;
            const float u1 = float(next() & 1023u) / 1023.0f;
            const float u2 = float(next() & 1023u) / 1023.0f;
            const float u3 = float(next() & 1023u) / 1023.0f;
            const float u4 = float(next() & 1023u) / 1023.0f;
            const float u5 = float(next() & 1023u) / 1023.0f;
            const float u6 = float(next() & 1023u) / 1023.0f;
            const float side = u1 * 2.0f - 1.0f;
            SplashParticle p{};
            p.along0 = m.along + side * m.frame.half * 1.15f * (0.35f + u2 * 0.9f);
            p.height0 = 0.5f;
            p.vx = side * config_.buoy.particleSpeed * (0.30f + u3 * 0.95f) * strength;
            p.vy = config_.buoy.particleSpeed * (0.30f + u4 * 0.95f) * strength;
            p.start = now;
            p.life = float(config_.buoy.particleLifeMs * (0.55 + u5 * 0.75));
            p.lightLife = float(config_.buoy.particleLightFadeMs * (1.0 - std::clamp(config_.buoy.particleLightJitter, 0.0f, 0.8f) * (1.0f - u3)));
            p.size = config_.buoy.particleSize * sizeScale * (0.35f + u6 * 0.9f) * (bubble ? 0.55f : 1.0f);
            p.phase = u5 * 6.2831853f;
            p.glowScale = 0.55f + u6 * 0.8f;
            p.glowFreq = 0.7f + u4 * 0.7f;
            p.bubble = bubble;
            particles_.push_back(p);
        }
    }

    void DrawSplashParticles(Canvas& c, double now)
    {
        std::erase_if(particles_, [&](const SplashParticle& p) { return now - p.start >= std::max(p.life, p.lightLife); });
        const float drag = std::max(0.05f, config_.buoy.particleDrag);
        for (const SplashParticle& p : particles_) {
            const float age = float(std::clamp((now - p.start) / std::max(1.0f, p.life), 0.0, 1.0));
            const float travel = (1.0f - std::exp(-drag * age * 6.0f)) / drag;
            const float along = p.along0 + p.vx * travel;
            const float height = std::max(0.0f, p.height0 + p.vy * travel - 0.5f * config_.buoy.particleGravity * age * age);
            const D2D1_POINT_2F q = SurfacePoint(along, height);
            const float fade = 1.0f - age;
            if (age < 0.999f) {
                if (p.bubble) {
                    c.Circle(q.x, q.y, p.size * 0.7f, D2D1::ColorF(0.82f, 0.94f, 1.0f, fade * 0.55f));
                    c.Circle(q.x, q.y, p.size * 0.35f, D2D1::ColorF(0.98f, 1.0f, 1.0f, fade * 0.30f));
                } else {
                    c.Circle(q.x, q.y, p.size, D2D1::ColorF(0.86f, 0.96f, 1.0f, fade * 0.72f));
                }
            }
            if (config_.buoy.particleGlowEnabled && config_.buoy.particleGlow > 0.01f) {
                const float lightAge = float(std::clamp((now - p.start) / std::max(1.0f, p.lightLife), 0.0, 1.0));
                const float curve = std::max(0.1f, config_.buoy.particleLightFadeCurve);
                const float lightFade = std::pow(1.0f - lightAge, curve);
                const float flicker = 0.5f + 0.5f * std::sin(float(now / 1000.0) * std::max(0.1f, config_.buoy.particleGlowFrequency) * p.glowFreq + p.phase);
                const float glow = config_.buoy.particleGlow * p.glowScale * lightFade * flicker;
                if (height > 0.4f) {
                    c.Circle(q.x, q.y, p.size * 2.2f, D2D1::ColorF(0.72f, 0.92f, 1.0f, glow * 0.22f));
                } else {
                    const D2D1_POINT_2F s = SurfacePoint(along, 0.25f);
                    const float radius = p.size * std::max(0.5f, config_.buoy.particleSurfaceLightSize);
                    c.Circle(s.x, s.y, radius, D2D1::ColorF(0.78f, 0.94f, 1.0f, glow * std::max(0.0f, config_.buoy.particleSurfaceLightAlpha)));
                    c.Circle(s.x, s.y, radius * 0.45f, D2D1::ColorF(0.96f, 1.0f, 1.0f, glow * 0.12f));
                }
            }
        }
    }

    void StartTimer()
    {
        if (const HWND hwnd = overlay_ ? overlay_->Hwnd() : nullptr) {
            const int fps = std::clamp(config_.buoy.maxFps, 30, 240);
            SetTimer(hwnd, kWatchTimer, UINT(std::max(1, 1000 / fps)), nullptr);
        }
    }

    void StopTimer()
    {
        if (const HWND hwnd = overlay_ ? overlay_->Hwnd() : nullptr)
            KillTimer(hwnd, kWatchTimer);
    }

    void Stop()
    {
        StopTimer();
        for (auto& m : moons_) {
            if (m.input) {
                m.input->SetRegionNone();
                m.input->Hide(false);
                m.input.reset();
            }
            m.model.Cancel();
        }
        moons_.clear();
        particles_.clear();
        if (overlay_) {
            std::vector<ShapeDip> gone{ShapeDip{D2D1::RectF(0, 0, 1, 1), 0}};
            gone[0].fade = 1;
            overlay_->SetShapes(gone);
            overlay_->Hide(false);
        }
        visible_ = false;
        active_ = false;
        seaStarted_ = false;
        stopPending_ = false;
        seaFadeStart_ = 0;
        seaOutStart_ = 0;
    }

    void Watch()
    {
        if (!visible_)
            return;
        if (stopPending_ || moons_.empty()) {
            Stop();
            return;
        }
        overlay_->Invalidate();
    }

    float Along(const Moon& m) const { return m.along; }

    RECT BallScreen(const Moon& m) const
    {
        const D2D1_POINT_2F p = BallLocal(edge_, m.along, m.frame.perp, contentW_, contentH_);
        const int s = int(std::lround(m.frame.half * 2.0f * m.frame.scale * scale_));
        const int cx = overlayRect_.left + int(std::lround(p.x * scale_));
        const int cy = overlayRect_.top + int(std::lround(p.y * scale_));
        return RECT{cx - s / 2, cy - s / 2, cx + (s - s / 2), cy + (s - s / 2)};
    }

    void ShowInput(Moon& m)
    {
        if (config_.clickThrough || !overlay_)
            return;
        if (!m.frame.active)
            return;
        const RECT ball = BallScreen(m);
        const int w = std::max(8, int(ball.right - ball.left));
        const int h = std::max(8, int(ball.bottom - ball.top));
        if (!m.input) {
            m.input = std::make_unique<Surface>(instance_, L"Atrium Moonrise Input", false, 0.0f, false, false);
            m.input->SetGlassless(true);
            m.input->paint = [](Canvas&) {};
            m.input->message = [this, key = m.key](UINT msg, WPARAM, LPARAM, LRESULT& result) {
                if (msg == WM_LBUTTONDOWN) {
                    result = 0;
                    return true;
                }
                if (msg == WM_LBUTTONUP) {
                    if (owner_.onActivate)
                        owner_.onActivate(key, monitor_);
                    Dismiss(key);
                    result = 0;
                    return true;
                }
                return false;
            };
            m.input->onDismiss = [this, key = m.key] { Dismiss(key); };
        }
        m.lastInput = ball;
        m.input->SetRegion(D2D1::RectF(0, 0, float(w) / scale_, float(h) / scale_));
        m.input->Show(ball, false, POINT{(ball.left + ball.right) / 2, ball.bottom}, false, true);
    }

    void HideInput(Moon& m)
    {
        if (m.input) {
            m.input->SetRegionNone();
            m.input->Hide(false);
        }
    }

    void Dismiss(const std::wstring& key)
    {
        for (auto& m : moons_) {
            if (m.key == key) {
                m.model.Dismiss(ClockMs());
                HideInput(m);
                if (overlay_)
                    overlay_->Invalidate();
                return;
            }
        }
    }

    struct SeaSamples {
        int n = 0;
        float len = 0;
        float edgePerp = 0;
        float perpExtent = 0;
        std::array<float, MoonSeaModel::kMaxSamples + 1> x{};
        std::array<float, MoonSeaModel::kMaxSamples + 1> perp{};
        std::array<float, MoonSeaModel::kMaxSamples + 1> foam{};
    };

    D2D1_POINT_2F SeaPoint(float along, float perp) const
    {
        if (edge_ == MoonEdge::Bottom || edge_ == MoonEdge::Top)
            return D2D1::Point2F(along, perp);
        return D2D1::Point2F(perp, along);
    }

    float SeaSurfacePerp(float h) const
    {
        const float thickness = 6.0f;
        const float basePerp = edge_ == MoonEdge::Bottom ? contentH_ - thickness :
                               edge_ == MoonEdge::Top    ? thickness :
                               edge_ == MoonEdge::Left   ? thickness :
                                                           contentW_ - thickness;
        const float inward = edge_ == MoonEdge::Bottom ? basePerp - h :
                             edge_ == MoonEdge::Top    ? basePerp + h :
                             edge_ == MoonEdge::Left   ? basePerp + h :
                                                         basePerp - h;
        const float perpExtent = (edge_ == MoonEdge::Bottom || edge_ == MoonEdge::Top) ? contentH_ : contentW_;
        return std::clamp(inward, 0.0f, perpExtent);
    }

    void BuildSeaSamples(SeaSamples& s, float seconds, double now)
    {
        for (int i = 0; i <= s.n; ++i) {
            const float along = s.len * float(i) / float(s.n);
            const MoonSeaSample sample = sea_.Sample(along, seconds, now);
            s.x[i] = std::clamp(sample.x, 0.0f, s.len);
            s.perp[i] = SeaSurfacePerp(sample.height);
            s.foam[i] = sample.foam;
        }
    }

    float SeaEdgeFade(float along, float len) const
    {
        const float fade = std::clamp(sea_.Tuning().edgeFade, 0.0f, len * 0.45f);
        if (fade <= 0.01f)
            return 1.0f;
        const float u = std::clamp(std::min(along, len - along) / fade, 0.0f, 1.0f);
        return u * u * (3.0f - 2.0f * u);
    }

    void DrawSeaBody(Canvas& c, const SeaSamples& s) const
    {
        const float alpha = sea_.Tuning().glassOpacity;
        for (int i = 0; i < s.n; ++i) {
            const float along = s.len * (float(i) + 0.5f) / float(s.n);
            const D2D1_POINT_2F quad[4] = {SeaPoint(s.x[i], s.perp[i]), SeaPoint(s.x[i + 1], s.perp[i + 1]),
                                           SeaPoint(s.len * float(i + 1) / float(s.n), s.edgePerp), SeaPoint(s.len * float(i) / float(s.n), s.edgePerp)};
            c.Polygon(std::span<const D2D1_POINT_2F>(quad, 4), D2D1::ColorF(0.94f, 0.97f, 1.0f, alpha * SeaEdgeFade(along, s.len)), 0);
        }
    }

    void DrawSeaContours(Canvas& c, const SeaSamples& s) const
    {
        const MoonSeaTuning& st = sea_.Tuning();
        const int contours = std::clamp(st.contours, 0, 3);
        for (int k = 0; k <= contours; ++k) {
            const float band = 0.55f + 0.80f * float(k);
            const float alpha = k == 0 ? 0.30f : 0.145f / float(k);
            for (int i = 0; i < s.n; ++i) {
                const float p0 = edge_ == MoonEdge::Bottom ? s.perp[i] + band :
                                 edge_ == MoonEdge::Top    ? s.perp[i] - band :
                                 edge_ == MoonEdge::Left   ? s.perp[i] - band :
                                                             s.perp[i] + band;
                const float p1 = edge_ == MoonEdge::Bottom ? s.perp[i + 1] + band :
                                 edge_ == MoonEdge::Top    ? s.perp[i + 1] - band :
                                 edge_ == MoonEdge::Left   ? s.perp[i + 1] - band :
                                                             s.perp[i + 1] + band;
                const float along = s.len * (float(i) + 0.5f) / float(s.n);
                const D2D1_POINT_2F quad[4] = {SeaPoint(s.x[i], s.perp[i]), SeaPoint(s.x[i + 1], s.perp[i + 1]),
                                               SeaPoint(s.x[i + 1], std::clamp(p1, 0.0f, s.perpExtent)), SeaPoint(s.x[i], std::clamp(p0, 0.0f, s.perpExtent))};
                c.Polygon(std::span<const D2D1_POINT_2F>(quad, 4), D2D1::ColorF(0.96f, 0.99f, 1.0f, alpha * SeaEdgeFade(along, s.len)), 0);
            }
        }
    }

    void DrawSeaFoam(Canvas& c, const SeaSamples& s) const
    {
        const MoonSeaTuning& st = sea_.Tuning();
        if (st.foamThickness <= 0.05f)
            return;
        const float dir = edge_ == MoonEdge::Bottom ? 1.0f : edge_ == MoonEdge::Top ? -1.0f : edge_ == MoonEdge::Left ? -1.0f : 1.0f;
        for (int i = 0; i < s.n; ++i) {
            const float f = 0.5f * (s.foam[i] + s.foam[i + 1]);
            if (f <= st.foamThreshold)
                continue;
            const float foamBand = st.foamThickness * (0.55f + 0.65f * f);
            const float p0 = std::clamp(s.perp[i] + dir * foamBand, 0.0f, s.perpExtent);
            const float p1 = std::clamp(s.perp[i + 1] + dir * foamBand, 0.0f, s.perpExtent);
            const D2D1_POINT_2F quad[4] = {SeaPoint(s.x[i], s.perp[i]), SeaPoint(s.x[i + 1], s.perp[i + 1]), SeaPoint(s.x[i + 1], p1), SeaPoint(s.x[i], p0)};
            const float along = s.len * (float(i) + 0.5f) / float(s.n);
            c.Polygon(std::span<const D2D1_POINT_2F>(quad, 4), D2D1::ColorF(0.90f, 0.98f, 1.0f, std::min(0.85f, f * 1.15f) * SeaEdgeFade(along, s.len)), 0);
        }
    }

    void DrawSeaRainbow(Canvas& c, const SeaSamples& s, float seconds) const
    {
        const MoonSeaTuning& st = sea_.Tuning();
        if (st.rainbowStrength <= 0.001f || st.rainbowThickness <= 0.05f)
            return;
        const float dir = edge_ == MoonEdge::Bottom ? 1.0f : edge_ == MoonEdge::Top ? -1.0f : edge_ == MoonEdge::Left ? -1.0f : 1.0f;
        auto hueColor = [](float h, float a) {
            h -= std::floor(h);
            const float r = std::clamp(std::abs(h * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
            const float g = std::clamp(2.0f - std::abs(h * 6.0f - 2.0f), 0.0f, 1.0f);
            const float b = std::clamp(2.0f - std::abs(h * 6.0f - 4.0f), 0.0f, 1.0f);
            return D2D1::ColorF(r, g, b, a);
        };
        for (int i = 0; i < s.n; ++i) {
            const float hue = float(i) / float(s.n) * st.rainbowCycles + seconds * st.rainbowSpeed;
            const float p0 = std::clamp(s.perp[i] + dir * st.rainbowThickness, 0.0f, s.perpExtent);
            const float p1 = std::clamp(s.perp[i + 1] + dir * st.rainbowThickness, 0.0f, s.perpExtent);
            const D2D1_POINT_2F quad[4] = {SeaPoint(s.x[i], s.perp[i]), SeaPoint(s.x[i + 1], s.perp[i + 1]), SeaPoint(s.x[i + 1], p1), SeaPoint(s.x[i], p0)};
            const float along = s.len * (float(i) + 0.5f) / float(s.n);
            c.Polygon(std::span<const D2D1_POINT_2F>(quad, 4), hueColor(hue, st.rainbowStrength * SeaEdgeFade(along, s.len)), 0);
        }
    }

    void DrawSeaSpecular(Canvas& c, const SeaSamples& s, float seconds, double now) const
    {
        const MoonSeaTuning& st = sea_.Tuning();
        const float lLen = std::sqrt(st.lightX * st.lightX + st.lightY * st.lightY + st.lightZ * st.lightZ);
        const float vLen = std::sqrt(st.viewX * st.viewX + st.viewY * st.viewY + st.viewZ * st.viewZ);
        if (lLen <= 0.001f || vLen <= 0.001f)
            return;
        const float lx = st.lightX / lLen, ly = st.lightY / lLen, lz = st.lightZ / lLen;
        const float vx = st.viewX / vLen, vy = st.viewY / vLen, vz = st.viewZ / vLen;
        float hx = lx + vx, hy = ly + vy, hz = lz + vz;
        const float hLen = std::sqrt(hx * hx + hy * hy + hz * hz);
        if (hLen <= 0.001f)
            return;
        hx /= hLen;
        hz /= hLen;
        const int density = std::clamp(st.specularDensity, 8, MoonSeaModel::kMaxSamples);
        const float power = std::clamp(st.specularPower, 2.0f, 256.0f);
        const float threshold = std::clamp(st.specularThreshold, 0.0f, 0.95f);
        const float strength = std::clamp(st.specularStrength, 0.0f, 1.5f);
        for (int i = 0; i < density; ++i) {
            const float along = s.len * (float(i) + 0.5f) / float(density);
            const MoonSeaSample sample = sea_.Sample(along, seconds, now);
            const float nLen = std::sqrt(sample.slope * sample.slope + 1.0f);
            const float nx = -sample.slope / nLen;
            const float nz = 1.0f / nLen;
            const float ndoth = std::max(0.0f, nx * hx + nz * hz);
            const float spec = std::pow(ndoth, power);
            if (spec < threshold)
                continue;
            const float alpha = std::min(0.82f, strength * spec) * SeaEdgeFade(along, s.len);
            if (alpha <= 0.002f)
                continue;
            const D2D1_POINT_2F p = SeaPoint(std::clamp(sample.x, 0.0f, s.len), SeaSurfacePerp(sample.height));
            const float patch = std::clamp(st.specularSize * (0.55f + 0.85f * spec), 0.7f, 8.0f);
            c.Fill(D2D1::RectF(p.x - patch, p.y - patch, p.x + patch, p.y + patch), patch, D2D1::ColorF(0.99f, 0.995f, 1.0f, alpha));
        }
    }

    void DrawSea(Canvas& c, double now)
    {
        if (!seaStarted_)
            return;
        SeaSamples s;
        s.n = std::clamp(sea_.Tuning().samples, 16, MoonSeaModel::kMaxSamples);
        s.len = (edge_ == MoonEdge::Bottom || edge_ == MoonEdge::Top) ? contentW_ : contentH_;
        s.perpExtent = (edge_ == MoonEdge::Bottom || edge_ == MoonEdge::Top) ? contentH_ : contentW_;
        s.edgePerp = edge_ == MoonEdge::Bottom ? contentH_ : edge_ == MoonEdge::Top ? 0.0f : edge_ == MoonEdge::Left ? 0.0f : contentW_;
        if (s.len <= 1)
            return;
        BuildSeaSamples(s, float(now / 1000.0), now);
        DrawSeaBody(c, s);
        DrawSeaContours(c, s);
        DrawSeaFoam(c, s);
        DrawSeaRainbow(c, s, float(now / 1000.0));
        DrawSeaSpecular(c, s, float(now / 1000.0), now);
    }

    void DrawBuoyPart(Canvas& c, Moon& m, bool above)
    {
        const BuoyFrame& f = m.frame;
        if (!f.active)
            return;
        const float half = std::max(1.0f, f.half * f.scale);
        if (!m.icon.pixels || m.icon.pixels->empty() || m.icon.width <= 0 || m.icon.height <= 0 || half <= 0.8f)
            return;
        const D2D1_POINT_2F center = BallLocal(edge_, m.along, f.perp, contentW_, contentH_);
        const float left = center.x - half;
        const float top = center.y - half;
        const float right = center.x + half;
        const float bottom = center.y + half;
        float visLeft = left;
        float visTop = top;
        float visRight = right;
        float visBottom = bottom;
        float submerged = 0.0f;
        if (above) {
            switch (edge_) {
            case MoonEdge::Bottom: visBottom = std::min(bottom, contentH_); break;
            case MoonEdge::Top: visTop = std::max(top, 0.0f); break;
            case MoonEdge::Left: visLeft = std::max(left, 0.0f); break;
            case MoonEdge::Right: visRight = std::min(right, contentW_); break;
            }
        } else {
            switch (edge_) {
            case MoonEdge::Bottom:
                visTop = std::max(top, contentH_);
                submerged = std::clamp((bottom - contentH_) / std::max(1.0f, bottom - top), 0.0f, 1.0f);
                break;
            case MoonEdge::Top:
                visBottom = std::min(bottom, 0.0f);
                submerged = std::clamp((0.0f - top) / std::max(1.0f, bottom - top), 0.0f, 1.0f);
                break;
            case MoonEdge::Left:
                visRight = std::min(right, 0.0f);
                submerged = std::clamp((0.0f - left) / std::max(1.0f, right - left), 0.0f, 1.0f);
                break;
            case MoonEdge::Right:
                visLeft = std::max(left, contentW_);
                submerged = std::clamp((right - contentW_) / std::max(1.0f, right - left), 0.0f, 1.0f);
                break;
            }
        }
        if (visRight - visLeft <= 0.2f || visBottom - visTop <= 0.2f)
            return;
        float alpha = f.opacity;
        if (!above) {
            // Seawater extinction: deep pixels are much fainter than the part
            // just under the surface, so the emerging silhouette appears before
            // the icon visibly pops above the waterline.
            const float extinction = std::max(0.0f, config_.buoy.underwaterExtinction);
            alpha *= std::clamp(std::exp(-extinction * submerged), config_.buoy.underwaterMinAlpha, 1.0f);
        }
        if (alpha <= 0.002f)
            return;

        c.BeginGroup(alpha, 1.0f, center.x, center.y, 0, 0, f.angle);
        if (visLeft == left && visTop == top && visRight == right && visBottom == bottom) {
            c.Image(m.iconKey, m.icon, D2D1::RectF(left, top, right, bottom), 1.0f);
        } else {
            const float iw = float(m.icon.width);
            const float ih = float(m.icon.height);
            const D2D1_RECT_F src = D2D1::RectF(iw * (visLeft - left) / (right - left), ih * (visTop - top) / (bottom - top),
                                                iw * (visRight - left) / (right - left), ih * (visBottom - top) / (bottom - top));
            const D2D1_POINT_2F quad[4] = {D2D1::Point2F(visLeft, visTop), D2D1::Point2F(visRight, visTop), D2D1::Point2F(visRight, visBottom),
                                           D2D1::Point2F(visLeft, visBottom)};
            c.ImageQuad(m.iconKey, m.icon, src, {quad[0], quad[1], quad[2], quad[3]}, 1.0f);
        }
        c.EndGroup();
    }
    void StepMoons(double now)
    {
        const float seconds = float(now / 1000.0);
        for (auto& m : moons_) {
            if (now < m.startAt) {
                m.frame = {};
                continue; // sea fades in first; the buoy has not started yet
            }
            const MoonSeaSample wave = sea_.Sample(m.along, seconds, now);
            m.frame = m.model.Step(now, wave.height, wave.slope);
            if (m.frame.contact)
                sea_.SetContact(m.contactId, m.along, m.frame.contactDepth, true, now, m.frame.surfacePush);
            else
                sea_.SetContact(m.contactId, m.along, 0.0f, false, now, 0.0f);
            if (m.frame.splash) {
                const uint32_t seed = MoonSeedFor(m.key, uint64_t(now), 0x53504Cu);
                sea_.AddSplash(m.along, now, seed, m.frame.splashStrength);
            }
            if (!m.frame.breakthrough)
                continue;
            const float strength = std::max(0.1f, m.frame.breakthroughStrength);
            const float side = std::max(1.0f, config_.buoy.breakthroughSideRadii * m.frame.half * 2.0f);
            uint32_t asymSeed = MoonSeedFor(m.key, uint64_t(now), 0x4153594Du);
            asymSeed ^= asymSeed << 13;
            asymSeed ^= asymSeed >> 17;
            const float asym = (float(asymSeed & 1023u) / 1023.0f * 2.0f - 1.0f) * std::clamp(config_.buoy.breakthroughAsymmetry, 0.0f, 0.8f);
            sea_.AddSplash(m.along - side, now, MoonSeedFor(m.key, uint64_t(now), 0x4C454654u), strength * (1.0f + asym));
            sea_.AddSplash(m.along + side, now, MoonSeedFor(m.key, uint64_t(now), 0x52474854u), strength * (1.0f - asym));
            SpawnBreakthrough(m, now, strength);
        }
        std::erase_if(moons_, [](const Moon& m) { return !m.model.Running(); });
    }

    bool PaintSeaOnly(Canvas& c, double now)
    {
        if (!seaStarted_ || seaOutStart_ <= 0 || now - seaOutStart_ >= config_.buoy.seaFadeOutMs)
            return false;
        const float cap = std::clamp(config_.buoy.seaFadeOutCap, 0.0f, 1.0f);
        const float t = float(std::clamp((now - seaOutStart_) / std::max(1.0, config_.buoy.seaFadeOutMs), 0.0, 1.0));
        const float e = t * t * (3.0f - 2.0f * t);
        const float seaOnlyAlpha = (1.0f - cap) * (1.0f - e);
        if (seaOnlyAlpha <= 0.001f)
            return false;
        std::vector<ShapeDip> gone{ShapeDip{D2D1::RectF(0, 0, 1, 1), 0}};
        gone[0].fade = 1;
        overlay_->SetShapes(gone, false);
        c.BeginGroup(seaOnlyAlpha, 1.0f, 0, 0);
        DrawSea(c, now);
        c.EndGroup();
        overlay_->StopFramePump();
        return true;
    }

    float TargetSeaAlpha(double now)
    {
        float seaAlpha = 1.0f;
        if (seaFadeStart_ > 0) {
            const float t = float(std::clamp((now - seaFadeStart_) / std::max(1.0, config_.buoy.seaFadeInMs), 0.0, 1.0));
            seaAlpha = t * t * (3.0f - 2.0f * t);
        }
        bool anySolid = false;
        bool anySink = false;
        bool anyLowFloat = false;
        bool allSinkComplete = true;
        float minSinkProgress = 1.0f;
        for (const auto& m : moons_) {
            if (!m.frame.active)
                continue;
            if (m.frame.phase == BuoyPhase::Disappear) {
                anySink = true;
                minSinkProgress = std::min(minSinkProgress, m.frame.sinkProgress);
                allSinkComplete = allSinkComplete && m.frame.sinkComplete;
            } else {
                anySolid = true;
                anyLowFloat = anyLowFloat || m.frame.phase == BuoyPhase::LowFloat;
            }
        }
        const float cap = std::clamp(config_.buoy.seaFadeOutCap, 0.0f, 1.0f);
        if (anySolid) {
            seaOutStart_ = 0;
        } else if (anySink) {
            if (allSinkComplete) {
                if (seaOutStart_ <= 0)
                    seaOutStart_ = now;
                const float t = float(std::clamp((now - seaOutStart_) / std::max(1.0, config_.buoy.seaFadeOutMs), 0.0, 1.0));
                const float e = t * t * (3.0f - 2.0f * t);
                seaAlpha *= (1.0f - cap) * (1.0f - e);
            } else {
                seaOutStart_ = 0;
                seaAlpha *= 1.0f - cap * minSinkProgress;
            }
        }
        if (anyLowFloat)
            seaAlpha *= std::clamp(config_.buoy.lowFloatSeaOpacity, 0.0f, 1.0f);
        return std::clamp(seaAlpha, 0.0f, 1.0f);
    }

    void SyncInputs()
    {
        for (auto& m : moons_) {
            if (!config_.clickThrough && m.frame.active && m.frame.clickable) {
                if (!m.input || !m.input->Visible())
                    ShowInput(m);
                else {
                    const RECT icon = BallScreen(m);
                    if (!EqualRect(&icon, &m.lastInput)) {
                        m.input->Move(icon, false);
                        m.lastInput = icon;
                    }
                }
            } else {
                HideInput(m);
            }
        }
    }

    void Paint(Canvas& c)
    {
        if (!visible_)
            return;
        const double now = ClockMs();
        StepMoons(now);
        if (moons_.empty()) {
            if (!PaintSeaOnly(c, now))
                stopPending_ = true;
            return;
        }

        const float seaAlpha = TargetSeaAlpha(now);

        // The overlay stays glassless. Underwater icon parts are painted before
        // the sea, attenuated by depth; above-water parts are painted after it.
        // Foam is part of DrawSea. Breakthrough droplets/bubbles are physical
        // splash particles, not an independent ripple layer; the sea waves stay
        // in the same height field.
        std::vector<ShapeDip> gone{ShapeDip{D2D1::RectF(0, 0, 1, 1), 0}};
        gone[0].fade = 1;
        overlay_->SetShapes(gone, false);

        for (auto& m : moons_) {
            if ((!m.icon.pixels || m.icon.pixels->empty() || m.icon.width <= 0 || m.icon.height <= 0) && owner_.iconProvider && now >= m.nextIconTry) {
                m.icon = owner_.iconProvider(m.key, m.iconPx);
                m.nextIconTry = now + 120.0;
            }
            DrawBuoyPart(c, m, false);
        }
        if (seaAlpha > 0.001f) {
            c.BeginGroup(seaAlpha, 1.0f, 0, 0);
            DrawSea(c, now);
            c.EndGroup();
        }
        for (auto& m : moons_)
            DrawBuoyPart(c, m, true);
        DrawSplashParticles(c, now);
        SyncInputs();
        overlay_->StopFramePump(); // the 60 fps timer owns the next frame
    }

    Moonrise& owner_;
    Bar& bar_;
    HINSTANCE instance_ = nullptr;
    MoonConfig config_{};
    HMONITOR monitor_ = nullptr;
    RECT monitorRect_{};
    RECT barRect_{};
    RECT overlayRect_{};
    BarEdge barEdge_ = BarEdge::Bottom;
    MoonEdge edge_ = MoonEdge::Bottom;
    float scale_ = 1;
    int alongStart_ = 0;
    int alongLen_ = 0;
    float contentW_ = 0;
    float contentH_ = 0;
    float perpLen_ = 0;
    float seaLenDip_ = 0;
    bool valid_ = false;
    bool visible_ = false;
    bool active_ = false;
    bool seaStarted_ = false;
    bool stopPending_ = false;
    double seaFadeStart_ = 0;
    double seaOutStart_ = 0;
    uint32_t nextContactId_ = 1;
    std::unique_ptr<Surface> overlay_;
    std::vector<Moon> moons_;
    std::vector<SplashParticle> particles_;
    MoonSeaModel sea_;
};

Moonrise::Moonrise(HINSTANCE instance) : instance_(instance) {}

Moonrise::~Moonrise() { CancelAll(); }

void Moonrise::SetConfig(const MoonConfig& config)
{
    config_ = config;
    CancelAll(); // a live sea keeps its own geometry/tuning; the next event uses the new one
}

void Moonrise::Announce(Bar& bar, const std::wstring& key)
{
    Host* host = nullptr;
    for (auto& h : hosts_) {
        if (h->OwnerBar() == &bar) {
            host = h.get();
            break;
        }
    }
    if (!host) {
        hosts_.push_back(std::make_unique<Host>(*this, bar, instance_, config_));
        host = hosts_.back().get();
    }
    UINT dpiX = 96, dpiY = 96;
    if (FAILED(GetDpiForMonitor(bar.Monitor(), MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0)
        dpiX = 96;
    const float scale = float(dpiX) / 96.0f;
    const int iconPx = int(std::lround(config_.buoy.iconSize * scale));
    const IconImage icon = iconProvider ? iconProvider(key, iconPx) : IconImage{};
    host->Announce(key, icon);
}

void Moonrise::NotifyAgain(Bar& bar, const std::wstring& key)
{
    for (auto& h : hosts_) {
        if (h->OwnerBar() == &bar) {
            h->NotifyAgain(key);
            return;
        }
    }
}

void Moonrise::CancelFor(Bar& bar)
{
    std::erase_if(hosts_, [&](const std::unique_ptr<Host>& h) { return h->OwnerBar() == &bar; });
}

void Moonrise::CancelAll() { hosts_.clear(); }

void Moonrise::OnBarShown(Bar& bar) { CancelFor(bar); }

} // namespace atrium
