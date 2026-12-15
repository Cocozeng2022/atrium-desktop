#include "battery_glyph.h"
#include "design_tokens.h"

#include <winrt/base.h>

#include <algorithm>

namespace atrium {

namespace {

D2D1_COLOR_F Faded(D2D1_COLOR_F c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * a); }

// A bolt of height `h` centred on (cx, cy).
winrt::com_ptr<ID2D1PathGeometry> Bolt(ID2D1Factory* factory, float cx, float cy, float h)
{
    winrt::com_ptr<ID2D1PathGeometry> bolt;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(bolt.put())) || FAILED(bolt->Open(sink.put())))
        return {};
    const D2D1_POINT_2F pts[] = {{0.12f, -0.5f}, {-0.27f, 0.06f}, {-0.02f, 0.06f}, {-0.12f, 0.5f}, {0.27f, -0.06f}, {0.02f, -0.06f}};
    sink->BeginFigure(D2D1::Point2F(cx + pts[0].x * h, cy + pts[0].y * h), D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 1; i < 6; ++i)
        sink->AddLine(D2D1::Point2F(cx + pts[i].x * h, cy + pts[i].y * h));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close()))
        return {};
    return bolt;
}

// `a` less `b`, filled.
void FillExcluding(ID2D1DeviceContext* d2d, ID2D1Factory* factory, ID2D1Geometry* a, ID2D1Geometry* b, ID2D1Brush* brush)
{
    winrt::com_ptr<ID2D1PathGeometry> out;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(out.put())) || FAILED(out->Open(sink.put())))
        return;
    if (FAILED(a->CombineWithGeometry(b, D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.get())) || FAILED(sink->Close()))
        return;
    d2d->FillGeometry(out.get(), brush);
}

} // namespace

void DrawBatteryGlyph(ID2D1DeviceContext* d2d, ID2D1SolidColorBrush* brush, D2D1_RECT_F box, D2D1_COLOR_F ink, int percent, bool charging)
{
    if (!d2d || !brush)
        return;
    const float w = std::min(box.right - box.left, (box.bottom - box.top) * kBatteryGlyphAspect);
    if (w <= 1)
        return;
    const float cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
    const float gap = w * 0.025f, nubW = w * 0.06f, bodyW = w - gap - nubW, bodyH = w / kBatteryGlyphAspect;
    const float left = cx - w / 2, radius = bodyH * 0.3f, stroke = std::max(1.f, bodyH * 0.12f);
    const D2D1_RECT_F body = D2D1::RectF(left + stroke / 2, cy - bodyH / 2 + stroke / 2, left + bodyW - stroke / 2, cy + bodyH / 2 - stroke / 2);
    const float frameRatio = ink.r < 0.5f ? design::kInkFaint.dark / design::kInkText.dark : design::kInkFaint.light / design::kInkText.light;
    brush->SetColor(Faded(ink, frameRatio));
    d2d->DrawRoundedRectangle(D2D1::RoundedRect(body, radius, radius), brush, stroke);
    const D2D1_RECT_F nub = D2D1::RectF(left + bodyW + gap - nubW, cy - bodyH * 0.18f, left + w, cy + bodyH * 0.18f); // half hidden: a round cap
    d2d->PushAxisAlignedClip(D2D1::RectF(left + bodyW + gap, nub.top, left + w, nub.bottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    d2d->FillRoundedRectangle(D2D1::RoundedRect(nub, nubW, nubW), brush);
    d2d->PopAxisAlignedClip();

    const float pad = stroke / 2 + std::max(1.f, bodyH * 0.1f);
    const D2D1_RECT_F inner = D2D1::RectF(body.left + pad, body.top + pad, body.right - pad, body.bottom - pad);
    const float level = float(std::clamp(percent, 0, 100)) / 100.f, innerR = std::max(0.f, radius - pad);
    D2D1_RECT_F lit = inner;
    lit.right = inner.left + (inner.right - inner.left) * level;
    brush->SetColor(ink);
    if (!charging) {
        if (level > 0)
            d2d->FillRoundedRectangle(D2D1::RoundedRect(lit, innerR, innerR), brush);
        return;
    }
    // Charging: the bolt is cut out of the charge, and drawn where the charge is not.
    winrt::com_ptr<ID2D1Factory> factory;
    d2d->GetFactory(factory.put());
    winrt::com_ptr<ID2D1PathGeometry> bolt = factory ? Bolt(factory.get(), (body.left + body.right) / 2, cy, bodyH * 0.78f) : nullptr;
    winrt::com_ptr<ID2D1RoundedRectangleGeometry> charge;
    if (factory && level > 0)
        factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(lit, innerR, innerR), charge.put());
    if (!bolt) {
        if (level > 0)
            d2d->FillRoundedRectangle(D2D1::RoundedRect(lit, innerR, innerR), brush);
        return;
    }
    if (!charge) {
        d2d->FillGeometry(bolt.get(), brush);
        return;
    }
    FillExcluding(d2d, factory.get(), charge.get(), bolt.get(), brush);
    FillExcluding(d2d, factory.get(), bolt.get(), charge.get(), brush);
}

} // namespace atrium
