#include "bar_painter.h"
#include "battery_glyph.h"
#include "continuous_corners.h"

#include "ime_glyph.h"
#include "round_stroke.h"
#include "ui_font.h"
#include "wifi_glyph.h"
#include "../log.h"
#include "../motion.h"
#include "../settings.h"
#include "glass_renderer.h"
#include "panel_glass_host.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>

namespace atrium {

namespace {

// Positions (items, the bar's edges) ease towards new places at this rate per second (about 0.3 s).
constexpr float kSlideRate = 14;
// An app asking for attention: its plate pulses kAlertPulseMs (once each kAlertPeriodMs), then stays lit.
constexpr double kAlertPulseMs = 4000, kAlertPeriodMs = 1000;
// One hop: launch feedback, and kAlertHops of them for an app asking for attention.
constexpr double kHopMs = 480;
constexpr int kAlertHops = 3;

D2D1_COLOR_F BarInkColor(float dark) { return D2D1::ColorF(1.f - 0.93f * dark, 1.f - 0.93f * dark, 1.f - 0.91f * dark, 0.96f - 0.04f * dark); }

EdgeFrame BarFrameFor(const BarScene& scene)
{
    return {scene.edge, Vertical(scene.edge) ? D2D1::RectF(0, 0, scene.windowH, scene.windowW) : D2D1::RectF(0, 0, scene.windowW, scene.windowH)};
}

D2D1_POINT_2F BarVectorToArea(const EdgeFrame& frame, float du, float dv)
{
    const auto m = frame.FromAreaMatrix();
    return {du * m._11 + dv * m._12, du * m._21 + dv * m._22};
}

D2D1_COLOR_F FadeColor(D2D1_COLOR_F c, float a)
{
    c.a *= a;
    return c;
}

void DrawConnectionSymbol(ID2D1DeviceContext2* d2d, IDWriteTextFormat* glyphFmt, ID2D1SolidColorBrush* brush, const SystemStatus& st, float cx, float cy,
                          float fanRadius, D2D1_COLOR_F ink, D2D1_RECT_F textBox, WifiGlyphCache* wifiCache)
{
    const wchar_t* glyph = st.airplane && !st.connected ? L"\uE709" : st.connected && !st.wifi ? L"\uE839" : nullptr;
    if (glyph) {
        if (glyphFmt) {
            brush->SetColor(ink);
            d2d->DrawText(glyph, 1, glyphFmt, textBox, brush);
        }
        return;
    }
    const int lit = !st.connected ? -1 : WifiSteps(st.signal);
    DrawWifiFan(d2d, brush, cx, cy, fanRadius, lit, ink, FadeColor(ink, lit < 0 ? 0.32f : 0.24f), wifiCache);
}

void DrawStatusGlyph(ID2D1DeviceContext2* d2d, IDWriteTextFormat* fmt, ID2D1SolidColorBrush* brush, const wchar_t* glyph, D2D1_RECT_F box, D2D1_COLOR_F ink)
{
    if (!fmt)
        return;
    brush->SetColor(ink);
    d2d->DrawText(glyph, 1, fmt, box, brush);
}

void DrawAppBadge(ID2D1DeviceContext2* d2d, IDWriteFactory3* dwrite, IDWriteTextFormat* f, ID2D1SolidColorBrush* brush, const BarScene& scene,
                  const D2D1_RECT_F& iconArea, float size, int count, float appear)
{
    const float s = scene.scale;
    const float h = std::max(13.f * s, size * 0.44f);
    const std::wstring n = count >= 100 ? L"99+" : std::to_wstring(count);
    float w = h;
    if (count >= 10) {
        winrt::com_ptr<IDWriteTextLayout> layout;
        if (SUCCEEDED(dwrite->CreateTextLayout(n.c_str(), UINT32(n.size()), f, 200.f, h, layout.put()))) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(layout->GetMetrics(&tm)))
                w = std::max(h, tm.width + h * 0.50f);
        }
    }
    const float right = iconArea.right + h * 0.20f, top = iconArea.top - h * 0.30f;
    D2D1_RECT_F badge = D2D1::RectF(right - w, top, right, top + h);
    D2D1_MATRIX_3X2_F xform{};
    d2d->GetTransform(&xform);
    if (xform._11 > 0.01f && xform._22 > 0.01f) {
        const float areaW = Vertical(scene.edge) ? scene.windowH : scene.windowW;
        const float areaH = Vertical(scene.edge) ? scene.windowW : scene.windowH;
        const float pad = 1.f * s;
        const float tx0 = badge.left * xform._11 + xform._31;
        const float ty0 = badge.top * xform._22 + xform._32;
        const float tx1 = badge.right * xform._11 + xform._31;
        const float ty1 = badge.bottom * xform._22 + xform._32;
        float dx = 0, dy = 0;
        if (tx0 < pad)
            dx = pad - tx0;
        else if (tx1 > areaW - pad)
            dx = (areaW - pad) - tx1;
        if (ty0 < pad)
            dy = pad - ty0;
        else if (ty1 > areaH - pad)
            dy = (areaH - pad) - ty1;
        badge.left += dx / xform._11;
        badge.right += dx / xform._11;
        badge.top += dy / xform._22;
        badge.bottom += dy / xform._22;
    }
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(badge, h / 2, h / 2);
    brush->SetColor(D2D1::ColorF(0xFF3B30, appear));
    d2d->FillRoundedRectangle(rr, brush);
    brush->SetColor(D2D1::ColorF(0, 0, 0, 0.18f * appear));
    d2d->DrawRoundedRectangle(rr, brush, 0.75f * s);
    brush->SetColor(D2D1::ColorF(1, 1, 1, appear));
    DrawUiText(d2d, dwrite, n, f, badge, brush);
}

void DrawNotifyBadge(ID2D1DeviceContext2* d2d, IDWriteFactory3* dwrite, IDWriteTextFormat* f, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& iconArea, float d,
                     int count)
{
    const float bxr = iconArea.right - d * 0.35f, by = iconArea.top + d * 0.15f;
    brush->SetColor(D2D1::ColorF(0.04f, 0.52f, 1.0f, 1.0f));
    d2d->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bxr, by), d / 2, d / 2), brush);
    const std::wstring n = count > 9 ? L"9+" : std::to_wstring(count);
    if (f) {
        brush->SetColor(D2D1::ColorF(1, 1, 1, 1));
        DrawUiText(d2d, dwrite, n, f, D2D1::RectF(bxr - d, by - d / 2, bxr + d, by + d / 2), brush);
    }
}

void DrawStatusArc(ID2D1DeviceContext2* d2d, ID2D1Factory* factory, ID2D1StrokeStyle* round, ID2D1SolidColorBrush* brush, float ox, float oy, float rad,
                   float a0, float sweep, D2D1_COLOR_F c, float width, winrt::com_ptr<ID2D1PathGeometry>& cachedPath, float& cachedSweep)
{
    if (sweep <= 0.01f || c.a <= 0.003f || rad <= 0.001f)
        return;
    constexpr float kDeg = std::numbers::pi_v<float> / 180.f;
    if (!cachedPath || cachedSweep != sweep) {
        cachedPath = nullptr;
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (FAILED(factory->CreatePathGeometry(cachedPath.put())) || FAILED(cachedPath->Open(sink.put()))) {
            cachedPath = nullptr;
            return;
        }
        const float a1 = a0 + sweep;
        sink->BeginFigure(D2D1::Point2F(std::cos(a0 * kDeg), std::sin(a0 * kDeg)), D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(std::cos(a1 * kDeg), std::sin(a1 * kDeg)), D2D1::SizeF(1, 1), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                      sweep > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (FAILED(sink->Close())) {
            cachedPath = nullptr;
            return;
        }
        cachedSweep = sweep;
    }
    brush->SetColor(c);
    D2D1_MATRIX_3X2_F previous;
    d2d->GetTransform(&previous);
    d2d->SetTransform(D2D1::Matrix3x2F::Scale(rad, rad) * D2D1::Matrix3x2F::Translation(ox, oy) * previous);
    d2d->DrawGeometry(cachedPath.get(), brush, width / rad, round);
    d2d->SetTransform(previous);
}

void DrawChargingBolt(ID2D1DeviceContext2* d2d, ID2D1Factory* factory, ID2D1SolidColorBrush* brush, float cx, float cy, float h, D2D1_COLOR_F ink, float alpha,
                      winrt::com_ptr<ID2D1PathGeometry>& cached)
{
    if (alpha <= 0.003f || h <= 0.001f)
        return;
    if (!cached) {
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (FAILED(factory->CreatePathGeometry(cached.put())) || FAILED(cached->Open(sink.put()))) {
            cached = nullptr;
            return;
        }
        const D2D1_POINT_2F pts[] = {{0.18f, -0.5f}, {-0.4f, 0.08f}, {-0.02f, 0.08f}, {-0.18f, 0.5f}, {0.4f, -0.08f}, {0.02f, -0.08f}};
        auto at = [](D2D1_POINT_2F p) { return D2D1::Point2F(p.x * 0.17f, 0.44f + p.y * 0.26f); };
        sink->BeginFigure(at(pts[0]), D2D1_FIGURE_BEGIN_FILLED);
        for (int i = 1; i < 6; ++i)
            sink->AddLine(at(pts[i]));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (FAILED(sink->Close())) {
            cached = nullptr;
            return;
        }
    }
    D2D1_MATRIX_3X2_F previous;
    d2d->GetTransform(&previous);
    d2d->SetTransform(D2D1::Matrix3x2F::Scale(h, h) * D2D1::Matrix3x2F::Translation(cx, cy) * previous);
    brush->SetColor(FadeColor(ink, alpha));
    d2d->FillGeometry(cached.get(), brush);
    d2d->SetTransform(previous);
}

void DrawStatusBacking(ID2D1DeviceContext2* d2d, ID2D1SolidColorBrush* brush, D2D1_RECT_F plate, float radius, float opacity)
{
    if (std::fabs(opacity) < 0.001f)
        return;
    brush->SetColor(D2D1::ColorF(opacity > 0 ? 0xFFFFFF : 0x000000, std::fabs(opacity)));
    FillContinuousRect(d2d, plate, radius, brush);
}

void DrawItemPlates(ID2D1DeviceContext2* d2d, const BarScene& scene, ID2D1SolidColorBrush* brush, D2D1_COLOR_F wash, const D2D1_RECT_F& plateArea,
                    D2D1_POINT_2F plateAnchor, D2D1_POINT_2F plateShift, float grow, bool magnifying, float hover, float lift, float alert, float appear,
                    double alertSince, double lastMs)
{
    if (alert > 0.001f) {
        float pulse = 0;
        if (alertSince >= 0 && lastMs - alertSince < kAlertPulseMs)
            pulse = 0.5f - 0.5f * std::cos(2 * std::numbers::pi_v<float> * float((lastMs - alertSince) / kAlertPeriodMs));
        const float clear = magnifying ? std::clamp(1.f - (grow - 1.f) * 8.f, 0.f, 1.f) : 1.f;
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, (0.34f + 0.22f * pulse) * alert * appear * clear));
        d2d->SetTransform(D2D1::Matrix3x2F::Scale(grow, grow, plateAnchor) * D2D1::Matrix3x2F::Translation(plateShift.x, plateShift.y));
        FillContinuousRect(d2d, plateArea, scene.plateRadius, brush);
    }
    const float plateA = (magnifying ? 0.f : hover) + 0.4f * lift;
    if (plateA > 0.001f) {
        D2D1_COLOR_F c = wash;
        c.a *= std::min(plateA, 1.6f);
        brush->SetColor(c);
        d2d->SetTransform(D2D1::Matrix3x2F::Scale(grow, grow, plateAnchor) * D2D1::Matrix3x2F::Translation(plateShift.x, plateShift.y));
        FillContinuousRect(d2d, plateArea, scene.plateRadius, brush);
    }
}

// motion::Approach, landing on `target` once the rest is invisible: 0..1 values.
float Approach(float v, float target, double dtMs, float rate)
{
    v = motion::Approach(v, target, dtMs, rate);
    return std::fabs(target - v) < 0.002f ? target : v;
}

// The same for positions in px.
float ApproachPx(float v, float target, double dtMs, float rate)
{
    v = motion::Approach(v, target, dtMs, rate);
    return std::fabs(target - v) < 0.25f ? target : v;
}

D2D1_COLOR_F BarMixColor(float dark, D2D1_COLOR_F d, D2D1_COLOR_F l)
{
    return D2D1::ColorF(l.r + (d.r - l.r) * dark, l.g + (d.g - l.g) * dark, l.b + (d.b - l.b) * dark, l.a + (d.a - l.a) * dark);
}

D2D1_COLOR_F BarHaloColor(float dark) { return BarMixColor(dark, D2D1::ColorF(1, 1, 1, 0.35f), D2D1::ColorF(0, 0, 0, 0.32f)); }

D2D1_COLOR_F BarWashColor(float dark) { return BarMixColor(dark, D2D1::ColorF(0, 0, 0, 0.10f), D2D1::ColorF(1, 1, 1, 0.20f)); }

bool StepItemHop(const BarScene& scene, const SceneItem& item, double alertSince, double nowMs, float& hop)
{
    hop = 0;
    bool moving = false;
    // Launch: one soft hop (v0.9.8; it was up to four, each lower). It leaves and lands
    // without a jolt (sin², no speed at either end), whatever the app does meanwhile.
    if (item.bounceMs > 0) {
        const double t = nowMs - item.bounceMs;
        if (t >= 0 && t < kHopMs) {
            const float sn = std::sin(std::numbers::pi_v<float> * float(t / kHopMs));
            hop = sn * sn;
            moving = true;
        }
    }
    // Asking for attention: a few hops of the same kind when it starts (not under the pointer).
    if (item.attention && scene.alertBounce && alertSince >= 0 && scene.hoverKey != item.key && scene.dragKey != item.key) {
        const double t = nowMs - alertSince;
        if (t >= 0 && t < kAlertHops * kHopMs) {
            const float sn = std::sin(std::numbers::pi_v<float> * float(std::fmod(t, kHopMs) / kHopMs));
            hop = std::max(hop, sn * sn);
            moving = true;
        }
    }
    return moving;
}

template<class StatusMotionT> bool StepStatusRing(StatusMotionT& s, const SystemStatus& st, double nowMs, double dt)
{
    constexpr double kLevelShowMs = 1500;
    bool moving = false;
    if (s.seen && st.audio && (st.volume != s.volume || st.muted != s.muted)) {
        s.volumeUntilMs = nowMs + kLevelShowMs;
        s.brightUntilMs = 0;
    }
    if (s.seen && st.brightness >= 0 && s.brightness >= 0 && st.brightness != s.brightness) {
        s.brightUntilMs = nowMs + kLevelShowMs;
        s.volumeUntilMs = 0;
    }
    s.volume = st.volume;
    s.muted = st.muted;
    s.brightness = st.brightness;
    const bool showVolume = st.audio && nowMs < s.volumeUntilMs, showBright = st.brightness >= 0 && nowMs < s.brightUntilMs;
    moving |= showVolume || showBright;
    const float mix = Approach(s.volumeMix, showVolume ? 1.f : 0.f, dt, 12);
    const float bmix = Approach(s.brightMix, showBright ? 1.f : 0.f, dt, 12);
    moving |= mix != s.volumeMix || bmix != s.brightMix;
    s.volumeMix = mix;
    s.brightMix = bmix;
    const float volume = st.muted ? 0.f : float(st.volume) / 100.f;
    const float target = showBright                  ? float(st.brightness) / 100.f :
                         (showVolume || !st.battery) ? volume :
                                                       float(std::clamp(st.batteryPercent, 0, 100)) / 100.f;
    if (!s.seen) {
        s.fill = target;
        s.seen = true;
    }
    motion::kSmooth.Step(s.fill, s.speed, target, float(dt) / 1000.f);
    if (motion::Spring::AtRest(s.fill, s.speed, target)) {
        s.fill = target;
        s.speed = 0;
        return moving;
    }
    return true;
}

} // namespace

BarPainter::BarPainter(ID2D1DeviceContext2* d2d, IDWriteFactory3* dwrite)
{
    dwrite_.copy_from(dwrite);
    winrt::check_hresult(d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), contentBrush_.put()));
    winrt::check_hresult(d2d->CreateEffect(CLSID_D2D1Shadow, shadow_.put()));
}

IDWriteTextFormat* BarPainter::Format(float px, DWRITE_FONT_WEIGHT weight, const wchar_t* family)
{
    if (!dwrite_)
        return nullptr;
    const auto key = std::make_tuple(int(std::lround(px * 4)), int(weight), std::wstring(family ? family : L""));
    auto& f = formats_[key];
    if (!f) {
        if (family)
            dwrite_->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"", f.put());
        else
            UiTextFormat(dwrite_.get(), px, weight, f.put());
        if (f) {
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    return f.get();
}

ID2D1Bitmap1* BarPainter::BitmapFor(ID2D1DeviceContext2* d2d, const SceneItem& item)
{
    if (!item.image || item.image->Empty())
        return nullptr;
    const IconImage& img = *item.image;
    const size_t rowBytes = static_cast<size_t>(img.width) * 4;
    if (img.width <= 0 || img.height <= 0 || img.ByteSize() < rowBytes * static_cast<size_t>(img.height))
        return nullptr;
    auto& bmp = bitmaps_[item.imageId];
    if (!bmp) {
        D2D1_BITMAP_PROPERTIES1 bp =
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        d2d->CreateBitmap(D2D1::SizeU(UINT32(img.width), UINT32(img.height)), img.Data(), UINT32(rowBytes), &bp, bmp.put());
    }
    return bmp.get();
}

float BarPainter::MapX(float u) const { return wave_.MapX(u); }

void BarPainter::StepWave(const BarScene& scene, double dt, BarAnimation& anim)
{
    const float prevRise = wave_.Height(1.f);
    const float prevCentre = wave_.Centre();
    const float prevWidth = wave_.Width();
    const float prevHeight = wave_.Height(scene.magnifyLift);
    const float prevMag = wave_.Scale(prevCentre, 1.f);
    if (!wave_.Update(scene, dt))
        return;
    const float curRise = wave_.Height(1.f);
    const float curCentre = wave_.Centre();
    const float curWidth = wave_.Width();
    const float curHeight = wave_.Height(scene.magnifyLift);
    const float curMag = wave_.Scale(curCentre, 1.f);
    if (curRise != prevRise || curHeight != prevHeight || curMag != prevMag || (curRise > 0.f && (curCentre != prevCentre || curWidth != prevWidth)))
        anim.glass = true;
    if (curMag != prevMag || curMag > 1.0001f)
        anim.body = true;
}

bool BarPainter::StepSingleItemMotion(const BarScene& scene, const std::wstring& key, const SceneItem* item, double nowMs, double dt, bool snap)
{
    Motion& m = motion_[key];
    m.inScene = true;
    const float backing = snap ? m.backingTarget : Approach(m.backing, m.backingTarget, dt, 22);
    const float h = Approach(m.hover, scene.hoverKey == key || scene.dragKey == key ? 1.f : 0.f, dt, 18);
    const float p = Approach(m.press, scene.pressedKey == key && scene.dragKey != key ? 1.f : 0.f, dt, 30);
    const float a = Approach(m.appear, 1.f, dt, 10);
    const float l = Approach(m.lift, scene.dragKey == key ? 1.f : 0.f, dt, 22);
    const float d = Approach(m.dot, item && item->running ? 1.f : 0.f, dt, 12);
    const bool asks = item && item->attention;
    // Not under the pointer: the icon grows there and would cover part of the lit plate.
    const bool lit = asks && scene.alertLight && scene.hoverKey != key && scene.dragKey != key;
    const float al = Approach(m.alert, lit ? 1.f : 0.f, dt, 8);
    if (asks && m.alertSince < 0)
        m.alertSince = nowMs;
    else if (!asks)
        m.alertSince = -1;
    // The lit plate pulses softly for its first seconds, then stays lit until the app is opened.
    bool moving = lit && nowMs - m.alertSince < kAlertPulseMs;
    moving |= backing != m.backing;
    m.backing = backing;
    moving |= h != m.hover || p != m.press || a != m.appear || l != m.lift || d != m.dot || al != m.alert;
    m.alert = al;
    m.hover = h;
    m.press = p;
    m.appear = a;
    m.lift = l;
    m.dot = d;
    m.leaving = false; // back again
    if (!item)
        return moving;
    const float x = (item->plate.left + item->plate.right) / 2;
    if (!m.placed || snap || scene.dragKey == key) {
        m.x = x;
        m.placed = true;
    } else {
        const float nx = ApproachPx(m.x, x, dt, kSlideRate);
        moving |= nx != m.x;
        m.x = nx;
    }
    moving |= StepItemHop(scene, *item, m.alertSince, nowMs, m.hop);
    return moving;
}

bool BarPainter::StepItemMotions(const BarScene& scene, double nowMs, double dt, bool snap)
{
    for (auto& [key, m] : motion_)
        m.inScene = false;
    bool moving = false;
    for (const auto& it : scene.items)
        moving |= StepSingleItemMotion(scene, it.key, &it, nowMs, dt, snap);
    for (const auto& it : scene.extras)
        moving |= StepSingleItemMotion(scene, it.key, &it, nowMs, dt, snap);
    moving |= StepSingleItemMotion(scene, L"#clock", nullptr, nowMs, dt, snap);
    return moving;
}

bool BarPainter::PruneLeavingItems(const BarScene& scene, double dt, bool snap, bool rebuildLastApps)
{
    bool moving = false;
    for (auto it = motion_.begin(); it != motion_.end();) {
        Motion& m = it->second;
        if (m.inScene) {
            ++it;
            continue;
        }
        auto last = lastApps_.find(it->first);
        if (!m.leaving && last != lastApps_.end() && !snap) {
            m.leaving = true;
            m.ghost = last->second;
            m.hover = m.press = m.lift = 0;
            m.hop = 0;
        }
        lastApps_.erase(it->first);
        if (m.leaving) {
            m.appear = Approach(m.appear, 0.f, dt, 11);
            m.dot = Approach(m.dot, 0.f, dt, 14);
        }
        if (!m.leaving || m.appear < 0.02f || snap) {
            it = motion_.erase(it);
        } else {
            moving = true;
            ++it;
        }
    }
    if (rebuildLastApps) {
        for (const auto& it : scene.items)
            lastApps_[it.key] = it;
    }
    return moving;
}

bool BarPainter::StepRipple(const BarScene& scene, double nowMs)
{
    frame_.rippleA = 0;
    if (scene.rippleMs <= 0)
        return false;
    constexpr double kRippleMs = 720;
    const double t = nowMs - scene.rippleMs;
    if (t < 0 || t >= kRippleMs)
        return false;
    const float u = float(t / kRippleMs);
    frame_.rippleX = MapX(scene.rippleX);
    frame_.rippleY = scene.rippleY + frame_.slideY;
    frame_.rippleR = (scene.bar.bottom - scene.bar.top) * 1.5f * motion::EaseOut(u);
    frame_.rippleA = 0.9f * (1 - u) * (1 - u);
    return true;
}

BarAnimation BarPainter::Animate(const BarScene& scene, double nowMs, uint64_t sceneGen)
{
    const double dt = lastMs_ == 0 ? 16 : std::clamp(nowMs - lastMs_, 0.0, 100.0);
    lastMs_ = nowMs;
    BarAnimation anim;
    // A new window geometry: items jump to their places instead of sliding
    // across from coordinates of the old window. (The window keeps its width
    // when apps come and go; then the bar's edges and the items slide.)
    const bool snap = scene.edge != lastEdge_ || scene.windowW != lastWindowW_ || scene.bar.top != lastTop_ || scene.bar.bottom != lastBottom_;
    if (!snap && sceneGen != 0 && sceneGen == lastSceneGen_ && !lastAnimActive_) {
        anim.music = AnimateMusic(scene, dt);
        return anim;
    }
    const bool rebuildLastApps = (sceneGen == 0 || sceneGen != lastSceneGen_);
    lastEdge_ = scene.edge;
    lastWindowW_ = scene.windowW;
    lastTop_ = scene.bar.top;
    lastBottom_ = scene.bar.bottom;
    auto slide = [&](float& v, float target, bool& channel) {
        if (snap) {
            v = target;
            return;
        }
        const float n = ApproachPx(v, target, dt, kSlideRate);
        channel |= n != v;
        v = n;
    };
    slide(barL_, scene.bar.left, anim.glass);
    slide(barR_, scene.bar.right, anim.glass);
    if (scene.separatorX < 0 || sepX_ < 0)
        sepX_ = scene.separatorX;
    else
        slide(sepX_, scene.separatorX, anim.body);
    slide(clockX_, (scene.clock.left + scene.clock.right) / 2, anim.body);

    // Magnification: follows the pointer at once, grows and settles smoothly. A pointer
    // resting just above the bar is answered ahead of time too, each on its own switch:
    // the glass rises to it (riseNear, with hoverRise) and the icons magnify (magnifyNear).
    StepWave(scene, dt, anim);

    anim.body |= StepItemMotions(scene, nowMs, dt, snap);
    anim.body |= PruneLeavingItems(scene, dt, snap, rebuildLastApps);
    anim.body |= StepStatusRing(statusMotion_, scene.status, nowMs, dt);

    constexpr double kImeFadeMs = 180;
    const float prevImeFade = imeFade_;
    imeFade_ = scene.imeMs > 0 ? float(std::clamp((nowMs - scene.imeMs) / kImeFadeMs, 0.0, 1.0)) : 1.f;
    anim.body |= imeFade_ < 1.f || prevImeFade < 1.f;

    anim.glass |= AnimateSlide(scene, nowMs);
    anim.music |= AnimateMusic(scene, dt);

    // What the glass shows this frame: the stretched shape and the ripple.
    frame_.shape = D2D1::RectF(MapX(barL_), scene.bar.top + frame_.slideY, MapX(barR_), scene.bar.bottom + frame_.slideY);
    frame_.waveX = wave_.Centre();
    frame_.waveWidth = wave_.Width();
    frame_.waveHeight = wave_.Height(scene.magnifyLift);
    anim.glass |= StepRipple(scene, nowMs);
    lastSceneGen_ = sceneGen;
    lastAnimActive_ = anim.glass || anim.body;
    return anim;
}

D2D1_ELLIPSE BarPainter::RunningDot(const BarScene& scene, const SceneItem& item, const Motion& motion) const
{
    float dx = motion.placed ? motion.x - (item.plate.left + item.plate.right) / 2 : 0;
    float x = MapX((item.icon.left + item.icon.right) / 2 + dx);
    float y = (item.icon.bottom + scene.bar.bottom) / 2;
    float radius = (item.active ? 2.3f : 1.9f) * scene.scale;
    return D2D1::Ellipse(D2D1::Point2F(x, y), radius, radius);
}

// The now-playing bars, while the bar shows them; true while they move.
bool BarPainter::AnimateMusic(const BarScene& scene, double dt)
{
    if (!scene.music || std::ranges::none_of(scene.extras, [](const SceneItem& it) { return it.key == L"#music"; }))
        return false;
    const float peak = scene.music->EffectivePeak();
    const bool playing = scene.music->playing.load();
    const float intensity = scene.music->intensity.load();
    const bool moving = music_.Step(peak, playing, intensity, dt);
    if (!moving && playing && intensity > 0.f)
        scene.music->needWake.store(true, std::memory_order_release);
    return moving;
}

// Auto-hide: the slide down off the screen and back up; true while it moves.
bool BarPainter::AnimateSlide(const BarScene& scene, double nowMs)
{
    bool moving = false;
    if (scene.tucked != slideDown_) {
        slideDown_ = scene.tucked;
        slideFrom_ = slide_;
        slideStartMs_ = nowMs;
        Log(L"bar: slide %s", slideDown_ ? L"down" : L"up");
    }
    {
        const float target = slideDown_ ? 1.f : 0.f;
        if (slide_ != target) {
            double length = slideDown_ ? kSlideOutMs : kSlideInMs;
            float u = float(std::clamp((nowMs - slideStartMs_) / length, 0.0, 1.0));
            float e;
            if (slideDown_) {
                e = 0.5f - 0.5f * std::cos(std::numbers::pi_v<float> * u); // eases in and out
            } else {
                e = motion::EaseOutBack(u, 1.2f); // a slight overshoot
            }
            slide_ = u >= 1 ? target : slideFrom_ + (target - slideFrom_) * e;
            moving = true;
        }
    }
    frame_.slideY = slide_ * std::max(0.f, scene.windowH - scene.bar.top);
    return moving;
}

// Sample just the occupied plates. A bright clock or a dark wallpaper gap must not
// decide the ink of the other controls on its own. Readback is already on the CPU.
bool BarPainter::StatusInk(const BarScene& scene, const Readback& backdrop, const Settings& settings, bool previous)
{
    const EdgeFrame frame = BarFrameFor(scene);
    const bool automatic = settings.textColor == L"auto" && !backdrop.luma.empty();
    float total = 0, width = 0;
    auto sample = [&](const std::wstring& key, const D2D1_RECT_F& plate) {
        if (!automatic || plate.right <= plate.left)
            return;
        const auto r = frame.ToArea(plate);
        const float x = float(backdrop.origin.x), y = float(backdrop.origin.y);
        const float lum = GlassLuma(settings, backdrop.RegionLuma(r.left + x, r.top + y, r.right + x, r.bottom + y), MaterialSurface::Taskbar);
        const float weight = plate.right - plate.left;
        total += weight * lum;
        width += weight;
        motion_[key].backingTarget = lum;
    };
    sample(L"#clock", scene.clock);
    for (const auto& entry : scene.extras)
        sample(entry.key, entry.plate);
    const bool dark = total > width * kDarkInkAbove ? true : total < width * kLightInkBelow ? false : previous;
    auto balance = [&](const std::wstring& key, const D2D1_RECT_F& plate) {
        auto& m = motion_[key];
        auto& target = m.backingTarget;
        const float amount = !automatic || plate.right <= plate.left ? 0.f :
                             dark                                    ? std::max(0.f, kLightInkBelow - target) :
                                                                       std::min(0.f, kDarkInkAbove - target);
        // Quantize slight backdrop noise so the cached content layer can settle.
        target = std::round(std::clamp(amount, -0.4f, 0.4f) * 20.f) / 20.f;
        lastAnimActive_ |= m.backing != target; // Wake the idle layer even if only the backdrop changed.
    };
    balance(L"#clock", scene.clock);
    for (const auto& entry : scene.extras)
        balance(entry.key, entry.plate);
    return dark;
}

bool BarPainter::UpdateDotInk(const BarScene& scene, const Readback& backdrop, const Settings& settings, double nowMs)
{
    const Material material = settings.MaterialFor(MaterialSurface::Taskbar);
    float mix = float(1 - material.transparency);
    float tint = (0.2126f * float((material.tint >> 16) & 255) + 0.7152f * float((material.tint >> 8) & 255) + 0.0722f * float(material.tint & 255)) / 255.f;
    const EdgeFrame frame = BarFrameFor(scene);
    bool moving = false;
    for (const auto& item : scene.items) {
        auto& m = motion_[item.key];
        if (!item.running && m.dot < 0.01f)
            continue;
        if (!backdrop.luma.empty()) {
            auto dot = RunningDot(scene, item, m);
            D2D1_POINT_2F p = frame.ToArea(D2D1::Point2F(dot.point.x, dot.point.y + std::round(frame_.slideY)));
            float x = p.x + GlassRenderer::kPad, y = p.y + GlassRenderer::kPad;
            float luma = backdrop.RegionLuma(x - dot.radiusX, y - dot.radiusY, x + dot.radiusX, y + dot.radiusY) * (1 - mix) + tint * mix;
            if (!m.darkDot && luma > 0.50f)
                m.darkDot = true;
            else if (m.darkDot && luma < 0.42f)
                m.darkDot = false;
        }
        bool dark = settings.textColor == L"dark" || (settings.textColor == L"auto" && m.darkDot);
        float before = m.dotInk.Value(nowMs);
        m.dotInk.Target(dark ? 1.f : 0.f, nowMs);
        moving |= before != m.dotInk.Value(nowMs) || m.dotInk.Moving(nowMs);
    }
    return moving;
}

bool BarPainter::TryDrawMusicClip(ID2D1DeviceContext2* d2d, const BarScene& scene, Ink ink, const std::wstring& contentKey, ID2D1Image* target,
                                  D2D1_SIZE_U size)
{
    const auto itExtra = std::ranges::find_if(scene.extras, [](const SceneItem& it) { return it.key == L"#music"; });
    if (itExtra == scene.extras.end() || itExtra->running || itExtra->attention || itExtra->badge > 0)
        return false;
    const auto itMotion = motion_.find(L"#music");
    if (itMotion == motion_.end())
        return false;
    const Motion& m = itMotion->second;
    const float plateCx = (itExtra->plate.left + itExtra->plate.right) / 2;
    const float plateW = std::max(1.f, itExtra->plate.right - itExtra->plate.left);
    if (m.hover != 0.f || m.press != 0.f || m.lift != 0.f || m.alert != 0.f || m.hop != 0.f || m.leaving || m.appear < 0.999f ||
        (m.placed && std::fabs(m.x - plateCx) > 0.01f))
        return false;
    if (wave_.Height(1.f) > 0.001f || std::fabs(wave_.MapX(plateCx) - plateCx) > 0.01f || std::fabs(wave_.Scale(plateCx, plateW) - 1.f) > 0.001f)
        return false;
    const D2D1_RECT_F areaRect = BarFrameFor(scene).ToArea(itExtra->plate);
    const D2D1_RECT_F clip =
        D2D1::RectF(std::max(0.f, std::floor(areaRect.left - 1.f)), std::max(0.f, std::floor(areaRect.top - 1.f)),
                    std::min(float(size.width), std::ceil(areaRect.right + 1.f)), std::min(float(size.height), std::ceil(areaRect.bottom + 1.f)));
    if (clip.right <= clip.left || clip.bottom <= clip.top)
        return false;
    d2d->SetTarget(layer_.get());
    d2d->SetTransform(D2D1::Matrix3x2F::Identity());
    d2d->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    d2d->Clear(D2D1::ColorF(0, 0, 0, 0));
    d2d->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    const D2D1_COLOR_F rightInk = BarInkColor(ink.darkClock);
    contentBrush_->SetColor(rightInk);
    DrawItem(d2d, scene, *itExtra, contentBrush_.get(), rightInk, BarWashColor(ink.darkClock));
    d2d->PopAxisAlignedClip();
    d2d->SetTarget(target);
    layerKey_ = contentKey;
    layerEdge_ = scene.edge;
    return true;
}

void BarPainter::Draw(ID2D1DeviceContext2* d2d, const BarScene& scene, Ink ink, const std::wstring& time, const std::wstring& date,
                      const std::wstring& contentKey, BarAnimation anim, bool forceBody)
{
    winrt::com_ptr<ID2D1Image> target;
    d2d->GetTarget(target.put());
    const auto size = d2d->GetPixelSize();
    if (layer_ && (layer_->GetPixelSize().width != size.width || layer_->GetPixelSize().height != size.height))
        layer_ = nullptr;
    if (!layer_) {
        D2D1_BITMAP_PROPERTIES1 bp =
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(d2d->CreateBitmap(size, nullptr, 0, &bp, layer_.put()))) {
            DrawContent(d2d, scene, ink, time, date); // no layer: draw directly
            return;
        }
        layerKey_.clear();
    }
    const bool keyMismatch = contentKey != layerKey_ || scene.edge != layerEdge_;
    if (anim.body || anim.music || forceBody || keyMismatch) {
        const bool musicOnly = anim.music && !anim.body && !anim.glass && !forceBody && !keyMismatch;
        if (!musicOnly || !TryDrawMusicClip(d2d, scene, ink, contentKey, target.get(), size)) {
            d2d->SetTarget(layer_.get());
            d2d->Clear(D2D1::ColorF(0, 0, 0, 0));
            DrawContent(d2d, scene, ink, time, date);
            d2d->SetTarget(target.get());
            layerKey_ = anim.body ? std::wstring() : contentKey;
            layerEdge_ = scene.edge;
        }
    }
    d2d->SetTransform(D2D1::Matrix3x2F::Identity());
    const D2D1_POINT_2F at = BarVectorToArea(BarFrameFor(scene), 0, std::round(frame_.slideY));
    d2d->DrawImage(layer_.get(), &at, nullptr, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
}

void BarPainter::DrawContent(ID2D1DeviceContext2* d2d, const BarScene& scene, Ink inks, const std::wstring& time, const std::wstring& date)
{
    const float s = scene.scale;
    // Ink colours: white on dark glass, near-black on light glass, per region.
    // `dark` is the amount of dark ink: colours in between while the ink fades.
    auto inkFor = BarInkColor;
    float darkText = inks.darkClock;
    D2D1_COLOR_F ink = inkFor(inks.darkApps);
    D2D1_COLOR_F halo = BarHaloColor(darkText);
    D2D1_COLOR_F wash = BarWashColor(inks.darkApps);
    const auto& brush = contentBrush_;
    brush->SetColor(ink);
    d2d->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE); // premultiplied target: no ClearType

    usedBitmaps_.clear();
    for (const auto& it : scene.extras)
        DrawItem(d2d, scene, it, brush.get(), inkFor(darkText), BarWashColor(darkText));
    for (const auto& [key, m] : motion_)
        if (m.leaving)
            DrawItem(d2d, scene, m.ghost, brush.get(), ink, wash);
    for (const auto& it : scene.items)
        if (it.key != scene.dragKey)
            DrawItem(d2d, scene, it, brush.get(), ink, wash);
    for (const auto& it : scene.items)
        if (it.key == scene.dragKey)
            DrawItem(d2d, scene, it, brush.get(), ink, wash); // on top of the others
    // Drop bitmaps of icons that are gone or were replaced.
    for (auto it = bitmaps_.begin(); it != bitmaps_.end();)
        it = std::ranges::find(usedBitmaps_, it->first) != usedBitmaps_.end() ? std::next(it) : bitmaps_.erase(it);

    const EdgeFrame frame = BarFrameFor(scene);
    if (sepX_ >= 0) {
        D2D1_COLOR_F c = inkFor(darkText);
        c.a = 0.30f + (0.18f - 0.30f) * darkText;
        brush->SetColor(c);
        float h = (scene.bar.bottom - scene.bar.top) * 0.46f, mid = (scene.bar.top + scene.bar.bottom) / 2, x = MapX(sepX_);
        d2d->FillRectangle(frame.ToArea(D2D1::RectF(x - 0.5f * s, mid - h / 2, x + 0.5f * s, mid + h / 2)), brush.get());
    }

    if (scene.clock.right > scene.clock.left) {
        const Motion& m = motion_[L"#clock"];
        ink = inkFor(darkText);
        // The clock does not grow; it moves with the stretched bar.
        float shift = MapX(clockX_) - (scene.clock.left + scene.clock.right) / 2;
        const D2D1_RECT_F clock = frame.ToArea(scene.clock);
        const D2D1_POINT_2F clockShift = BarVectorToArea(frame, shift, 0);
        d2d->SetTransform(D2D1::Matrix3x2F::Translation(clockShift.x, clockShift.y));
        DrawStatusBacking(d2d, brush.get(), clock, scene.plateRadius, m.backing);
        if (m.hover > 0.001f) {
            D2D1_COLOR_F c = BarWashColor(darkText);
            c.a *= motion::EaseOut(m.hover);
            brush->SetColor(c);
            float r = scene.plateRadius;
            FillContinuousRect(d2d, clock, r, brush.get());
        }
        float timePx = scene.timePx, datePx = scene.datePx;
        if (Vertical(scene.edge)) {
            const float slot = clock.right - clock.left;
            if (float w = MeasureUiText(dwrite_.get(), time, timePx, DWRITE_FONT_WEIGHT_SEMI_BOLD); w > slot && slot > 0)
                timePx *= slot / w;
            if (float w = MeasureUiText(dwrite_.get(), date, datePx, DWRITE_FONT_WEIGHT_NORMAL); w > slot && slot > 0)
                datePx *= slot / w;
        }
        float lineT = timePx * 1.22f, lineD = datePx * 1.25f;
        float top = (clock.top + clock.bottom) / 2 - (lineT + lineD) / 2;
        auto text = [&](const std::wstring& str, IDWriteTextFormat* f, float y0, float y1) {
            if (!f)
                return;
            float o = std::max(1.0f, s * 0.6f);
            brush->SetColor(halo);
            DrawUiText(d2d, dwrite_.get(), str, f, D2D1::RectF(clock.left, y0 + o, clock.right, y1 + o), brush.get());
            brush->SetColor(ink);
            DrawUiText(d2d, dwrite_.get(), str, f, D2D1::RectF(clock.left, y0, clock.right, y1), brush.get());
        };
        text(time, Format(timePx, DWRITE_FONT_WEIGHT_SEMI_BOLD), top, top + lineT);
        text(date, Format(datePx, DWRITE_FONT_WEIGHT_NORMAL), top + lineT, top + lineT + lineD);
        d2d->SetTransform(D2D1::Matrix3x2F::Identity());
    }
}

void BarPainter::DrawItem(ID2D1DeviceContext2* d2d, const BarScene& scene, const SceneItem& it, ID2D1SolidColorBrush* brush, D2D1_COLOR_F ink,
                          D2D1_COLOR_F wash)
{
    const float s = scene.scale;
    const Motion& m = motion_[it.key];
    const bool magnifying = scene.magnify > 1.001f;
    const float dx = m.placed ? m.x - (it.plate.left + it.plate.right) / 2 : 0;
    const D2D1_RECT_F plate = D2D1::RectF(it.plate.left + dx, it.plate.top, it.plate.right + dx, it.plate.bottom);
    const D2D1_RECT_F icon = D2D1::RectF(it.icon.left + dx, it.icon.top, it.icon.right + dx, it.icon.bottom);
    const float size = icon.right - icon.left, bx = (icon.left + icon.right) / 2, bottom = icon.bottom;
    const float grow = wave_.Scale(bx, std::max(1.f, plate.right - plate.left)), cx = MapX(bx);
    const float hover = motion::EaseOut(m.hover), lift = motion::EaseOut(m.lift);
    const EdgeFrame frame = BarFrameFor(scene);
    const D2D1_RECT_F plateArea = frame.ToArea(plate), iconArea = frame.ToArea(icon);
    const D2D1_POINT_2F plateAnchor = frame.ToArea(D2D1::Point2F(bx, plate.bottom));
    const D2D1_POINT_2F plateShift = BarVectorToArea(frame, cx - bx, 0);

    if (m.backing != 0) {
        d2d->SetTransform(D2D1::Matrix3x2F::Scale(grow, grow, plateAnchor) * D2D1::Matrix3x2F::Translation(plateShift.x, plateShift.y));
        DrawStatusBacking(d2d, brush, plateArea, scene.plateRadius, m.backing * m.appear);
    }
    DrawItemPlates(d2d, scene, brush, wash, plateArea, plateAnchor, plateShift, grow, magnifying, hover, lift, m.alert, m.appear, m.alertSince, lastMs_);

    const float k = grow * (magnifying ? 1.f : 1 + 0.06f * hover) * (1 + 0.08f * lift) * (1 - 0.08f * m.press) * (0.85f + 0.15f * m.appear) *
                    (m.leaving ? 0.45f + 0.55f * m.appear : 1.f);
    const float up = m.hop * 0.32f * size + (magnifying ? 0.f : 1.5f * s * hover) + 2.0f * s * lift;
    const D2D1_POINT_2F iconAnchor = frame.ToArea(D2D1::Point2F(bx, bottom));
    const D2D1_POINT_2F iconShift = BarVectorToArea(frame, cx - bx, -up);
    d2d->SetTransform(D2D1::Matrix3x2F::Scale(k, k, iconAnchor) * D2D1::Matrix3x2F::Translation(iconShift.x, iconShift.y));
    if (it.key == L"#ime") {
        IDWriteTextFormat* f = Format((iconArea.bottom - iconArea.top) * 0.64f, DWRITE_FONT_WEIGHT_NORMAL);
        const float e = motion::EaseOut(imeFade_);
        DrawImeGlyph(d2d, dwrite_.get(), f, scene.imePrevGlyph, iconArea, brush, ink, (1 - e) * m.appear, &imeCache_);
        DrawImeGlyph(d2d, dwrite_.get(), f, scene.imeGlyph, iconArea, brush, ink, e * m.appear, &imeCache_);
        d2d->SetTransform(D2D1::Matrix3x2F::Identity());
        return;
    }
    if (it.key == L"#status") {
        const bool darkInk = ink.r < 0.5f;
        if (scene.statusIcons)
            DrawStatusIcons(d2d, scene.status, iconArea, scene.statusPitch, brush, ink);
        else
            DrawStatus(d2d, scene.status, iconArea, brush, ink, darkInk);
        d2d->SetTransform(D2D1::Matrix3x2F::Identity());
        return;
    }
    if (it.key == L"#desktop") {
        D2D1_COLOR_F c = ink;
        c.a = ((ink.r < 0.5f ? 0.18f : 0.30f) + 0.35f * hover) * m.appear;
        brush->SetColor(c);
        const float h = (scene.bar.bottom - scene.bar.top) * 0.46f, mid = (scene.bar.top + scene.bar.bottom) / 2, x = (icon.left + icon.right) / 2;
        d2d->SetTransform(D2D1::Matrix3x2F::Translation(plateShift.x, plateShift.y));
        d2d->FillRectangle(frame.ToArea(D2D1::RectF(x - 0.5f * s, mid - h / 2, x + 0.5f * s, mid + h / 2)), brush);
        d2d->SetTransform(D2D1::Matrix3x2F::Identity());
        return;
    }
    if (extras_.Draw(it.key, d2d, iconArea, brush, ink, m.appear, music_)) {
    } else if (!it.glyph.empty()) {
        if (IDWriteTextFormat* f = Format(size * 0.62f, DWRITE_FONT_WEIGHT_NORMAL, IconFontFamily())) {
            brush->SetColor(ink);
            d2d->DrawText(it.glyph.c_str(), UINT32(it.glyph.size()), f, iconArea, brush);
        }
    } else if (ID2D1Bitmap1* bmp = BitmapFor(d2d, it)) {
        usedBitmaps_.push_back(it.imageId);
        shadow_->SetInput(0, bmp);
        shadow_->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, (1.6f + 1.6f * lift + 1.2f * m.hop) * s);
        shadow_->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, (0.38f + 0.12f * lift) * m.appear));
        const auto px = bmp->GetPixelSize();
        D2D1_MATRIX_3X2_F t;
        d2d->GetTransform(&t);
        d2d->SetTransform(D2D1::Matrix3x2F::Scale(size / float(px.width), size / float(px.height)) *
                          D2D1::Matrix3x2F::Translation(iconArea.left, iconArea.top + (1.2f + 1.5f * lift) * s) * t);
        d2d->DrawImage(shadow_.get(), D2D1_INTERPOLATION_MODE_LINEAR);
        d2d->SetTransform(t);
        d2d->DrawBitmap(bmp, iconArea, m.appear, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    } else {
        D2D1_COLOR_F c = wash;
        c.a *= 1.4f * m.appear;
        brush->SetColor(c);
        FillContinuousRect(d2d, iconArea, size * 0.22f, brush);
    }
    if (it.badge > 0) {
        if (it.key == L"#notify") {
            const float d = std::max(9.f * s, size * 0.46f);
            DrawNotifyBadge(d2d, dwrite_.get(), Format(d * 0.62f, DWRITE_FONT_WEIGHT_SEMI_BOLD), brush, iconArea, d, it.badge);
        } else {
            const float h = std::max(13.f * s, size * 0.44f);
            if (IDWriteTextFormat* f = Format(h * 0.64f, DWRITE_FONT_WEIGHT_SEMI_BOLD))
                DrawAppBadge(d2d, dwrite_.get(), f, brush, scene, iconArea, size, it.badge, m.appear);
        }
    }
    d2d->SetTransform(D2D1::Matrix3x2F::Identity());

    if (m.dot > 0.01f && lift < 0.99f) {
        const bool lit = it.attention && scene.alertLight;
        D2D1_COLOR_F c = lit ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f) : BarInkColor(m.dotInk.Value(lastMs_));
        if (!it.active && !lit)
            c.a *= 0.45f;
        c.a *= (1 - lift) * m.appear * m.dot;
        brush->SetColor(c);
        auto dot = RunningDot(scene, it, m);
        dot.point = frame.ToArea(dot.point);
        d2d->FillEllipse(dot, brush);
    }
}

void BarPainter::DrawStatus(ID2D1DeviceContext2* d2d, const SystemStatus& st, D2D1_RECT_F r, ID2D1SolidColorBrush* brush, D2D1_COLOR_F ink, bool darkInk)
{
    const float h = std::min(r.right - r.left, r.bottom - r.top), cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const StatusMotion& sm = statusMotion_;
    auto connection = [&](float size, float alpha) {
        if (alpha > 0.003f)
            DrawConnectionSymbol(d2d, Format(size * 0.62f, DWRITE_FONT_WEIGHT_NORMAL, IconFontFamily()), brush, st, cx, cy, size * 0.62f, FadeColor(ink, alpha),
                                 D2D1::RectF(cx - size, cy - size / 2, cx + size, cy + size / 2), &wifiGlyphs_);
    };

    const bool ring = st.battery || st.audio || sm.brightMix > 0.003f;
    if (!ring) {
        connection(h, 1);
        return;
    }
    winrt::com_ptr<ID2D1Factory> factory;
    d2d->GetFactory(factory.put());
    if (!factory)
        return;
    statusGeo_.SyncFactory(factory.get());
    ID2D1StrokeStyle* round = RoundStroke(d2d, &roundStroke_);
    constexpr float kGap = 64, kStart = 90 + kGap / 2, kSweep = 360 - kGap;
    const float rad = h * 0.44f, stroke = std::max(1.5f, h * 0.07f);
    const float shown = std::min(1.f, sm.volumeMix + sm.brightMix);
    const float mix = st.battery ? sm.volumeMix : 1.f - sm.brightMix;
    const bool low = st.battery && !st.charging && st.batteryPercent >= 0 && st.batteryPercent <= 20;
    D2D1_COLOR_F level = ink;
    if (low) {
        const D2D1_COLOR_F red = D2D1::ColorF(darkInk ? 0xE0352B : 0xFF453A);
        const float k = 1 - shown;
        level = D2D1::ColorF(red.r + (ink.r - red.r) * (1 - k), red.g + (ink.g - red.g) * (1 - k), red.b + (ink.b - red.b) * (1 - k), ink.a);
    }
    const bool silent = st.muted && mix > 0.5f;
    DrawStatusArc(d2d, factory.get(), round, brush, cx, cy, rad, kStart, kSweep, FadeColor(ink, silent ? 0.16f : 0.24f), stroke, statusGeo_.ringTrack.path,
                  statusGeo_.ringTrack.sweep);
    DrawStatusArc(d2d, factory.get(), round, brush, cx, cy, rad, kStart, kSweep * std::clamp(sm.fill, 0.f, 1.f), level, stroke, statusGeo_.ringLevel.path,
                  statusGeo_.ringLevel.sweep);
    DrawChargingBolt(d2d, factory.get(), brush, cx, cy, h, ink, st.battery && st.charging ? 1 - shown : 0, statusGeo_.chargingBolt);

    const float speaker = st.battery ? sm.volumeMix : 0.f;
    connection(h * 0.6f, 1 - std::min(1.f, speaker + sm.brightMix));
    const wchar_t* volumeGlyph = st.muted || st.volume == 0 ? L"\uE74F" : st.volume < 34 ? L"\uE993" : st.volume < 67 ? L"\uE994" : L"\uE995";
    const D2D1_RECT_F centerBox = D2D1::RectF(cx - h / 2, cy - h / 2, cx + h / 2, cy + h / 2);
    if (speaker > 0.003f)
        DrawStatusGlyph(d2d, Format(h * 0.40f, DWRITE_FONT_WEIGHT_NORMAL, IconFontFamily()), brush, volumeGlyph, centerBox, FadeColor(ink, speaker));
    if (sm.brightMix > 0.003f)
        DrawStatusGlyph(d2d, Format(h * 0.40f, DWRITE_FONT_WEIGHT_NORMAL, IconFontFamily()), brush, L"\uE706", centerBox, FadeColor(ink, sm.brightMix));

    const float gapSpeaker = !st.battery && st.audio ? 1 - sm.brightMix : 0.f;
    if (gapSpeaker > 0.003f) {
        const float gy = cy + rad;
        DrawStatusGlyph(d2d, Format(h * 0.22f, DWRITE_FONT_WEIGHT_NORMAL, IconFontFamily()), brush, volumeGlyph,
                        D2D1::RectF(cx - h / 4, gy - h / 4, cx + h / 4, gy + h / 4), FadeColor(ink, gapSpeaker));
    }
}

void BarPainter::DrawStatusSpeakerIcon(ID2D1DeviceContext2* d2d, ID2D1Factory* factory, ID2D1StrokeStyle* round, ID2D1SolidColorBrush* brush, D2D1_COLOR_F ink,
                                       float l, float mid, float h, float stroke, const SystemStatus& st)
{
    if (h <= 0.001f)
        return;
    if (!statusGeo_.speakerCone) {
        winrt::com_ptr<ID2D1PathGeometry> cone;
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(cone.put())) && SUCCEEDED(cone->Open(sink.put()))) {
            const D2D1_POINT_2F pts[] = {{0.f, -0.10f}, {0.11f, -0.10f}, {0.25f, -0.22f}, {0.25f, 0.22f}, {0.11f, 0.10f}, {0.f, 0.10f}};
            sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
            for (int i = 1; i < 6; ++i)
                sink->AddLine(pts[i]);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(sink->Close()))
                statusGeo_.speakerCone = std::move(cone);
        }
    }
    if (statusGeo_.speakerCone) {
        D2D1_MATRIX_3X2_F previous;
        d2d->GetTransform(&previous);
        d2d->SetTransform(D2D1::Matrix3x2F::Scale(h, h) * D2D1::Matrix3x2F::Translation(l, mid) * previous);
        brush->SetColor(FadeColor(ink, st.muted ? 0.55f : 1.f));
        d2d->FillGeometry(statusGeo_.speakerCone.get(), brush);
        d2d->DrawGeometry(statusGeo_.speakerCone.get(), brush, (stroke * 0.6f) / h, round);
        d2d->SetTransform(previous);
    }
    const float ox = l + 0.25f * h;
    if (st.muted) {
        const float c = ox + 0.19f * h, k = 0.08f * h;
        brush->SetColor(ink);
        d2d->DrawLine(D2D1::Point2F(c - k, mid - k), D2D1::Point2F(c + k, mid + k), brush, stroke, round);
        d2d->DrawLine(D2D1::Point2F(c - k, mid + k), D2D1::Point2F(c + k, mid - k), brush, stroke, round);
        return;
    }
    if (!statusGeo_.speakerWave) {
        constexpr float kHalfAngle = 0.75f;
        winrt::com_ptr<ID2D1PathGeometry> arc;
        winrt::com_ptr<ID2D1GeometrySink> s2;
        if (SUCCEEDED(factory->CreatePathGeometry(arc.put())) && SUCCEEDED(arc->Open(s2.put()))) {
            s2->BeginFigure(D2D1::Point2F(std::cos(-kHalfAngle), std::sin(-kHalfAngle)), D2D1_FIGURE_BEGIN_HOLLOW);
            s2->AddArc(D2D1::ArcSegment(D2D1::Point2F(std::cos(kHalfAngle), std::sin(kHalfAngle)), D2D1::SizeF(1.f, 1.f), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                        D2D1_ARC_SIZE_SMALL));
            s2->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(s2->Close()))
                statusGeo_.speakerWave = std::move(arc);
        }
    }
    if (!statusGeo_.speakerWave)
        return;
    D2D1_MATRIX_3X2_F previous;
    d2d->GetTransform(&previous);
    const int waves = st.volume <= 0 ? 0 : st.volume < 34 ? 1 : st.volume < 67 ? 2 : 3;
    brush->SetColor(ink);
    for (int i = 0; i < waves; ++i) { // the level's waves only, as macOS's speaker
        const float rad = (0.11f + 0.105f * float(i)) * h;
        d2d->SetTransform(D2D1::Matrix3x2F::Scale(rad, rad) * D2D1::Matrix3x2F::Translation(ox, mid) * previous);
        d2d->DrawGeometry(statusGeo_.speakerWave.get(), brush, stroke / rad, round);
    }
    d2d->SetTransform(previous);
}

// The three icons (statusStyle icons) as the bar's other icons: each in a slot of its own, the bar's
// pitch apart (BarScene::statusPitch), drawn in one colour: Wi-Fi, the speaker, the battery (battery_glyph.h).
void BarPainter::DrawStatusIcons(ID2D1DeviceContext2* d2d, const SystemStatus& st, D2D1_RECT_F r, float pitch, ID2D1SolidColorBrush* brush, D2D1_COLOR_F ink)
{
    const bool vertical = r.bottom - r.top > r.right - r.left;
    const float h = vertical ? r.right - r.left : r.bottom - r.top, cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    winrt::com_ptr<ID2D1Factory> factory;
    d2d->GetFactory(factory.put());
    if (!factory)
        return;
    statusGeo_.SyncFactory(factory.get());
    ID2D1StrokeStyle* round = RoundStroke(d2d, &roundStroke_);
    const float stroke = std::max(1.f, h * 0.075f);
    const int slots = 1 + int(st.audio) + int(st.battery);
    int slot = 0;
    auto centre = [&] {
        const float along = (float(slot++) - float(slots - 1) / 2) * pitch;
        return vertical ? D2D1::Point2F(cx, cy + along) : D2D1::Point2F(cx + along, cy);
    };
    const D2D1_POINT_2F net = centre();
    DrawConnectionSymbol(d2d, Format(h * 0.62f, DWRITE_FONT_WEIGHT_NORMAL, IconFontFamily()), brush, st, net.x, net.y, h * 0.46f, ink,
                         D2D1::RectF(net.x - h, net.y - h / 2, net.x + h, net.y + h / 2), &wifiGlyphs_);
    if (st.audio) {
        const D2D1_POINT_2F p = centre();
        DrawStatusSpeakerIcon(d2d, factory.get(), round, brush, ink, p.x - 0.3f * h, p.y, h, stroke, st);
    }
    if (st.battery) {
        const D2D1_POINT_2F p = centre();
        const float bw = 0.96f * h; // as tall as the fan's bands reach
        DrawBatteryGlyph(d2d, brush, D2D1::RectF(p.x - bw / 2, p.y - h / 2, p.x + bw / 2, p.y + h / 2), ink, st.batteryPercent, st.charging);
    }
}

} // namespace atrium
