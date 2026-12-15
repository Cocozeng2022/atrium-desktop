#include "render/paint.h"

#include "render/ui_font.h"

#include <winrt/base.h>

#include <algorithm>
#include <string>

namespace atrium::kit {

D2D1_COLOR_F Alpha(D2D1_COLOR_F c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * a); }

D2D1_COLOR_F Mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float k)
{
    k = std::clamp(k, 0.f, 1.f);
    const float alpha = a.a + (b.a - a.a) * k;
    if (alpha <= 0)
        return D2D1::ColorF(b.r, b.g, b.b, 0);
    // Blend the colours weighted by their opacity, so a transparent end does not grey the other.
    auto ch = [&](float x, float y) { return (x * a.a * (1 - k) + y * b.a * k) / alpha; };
    return D2D1::ColorF(ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), alpha);
}

D2D1_RECT_F BadgeRect(D2D1_RECT_F iconArea, float width, float height, std::optional<D2D1_RECT_F> bounds)
{
    D2D1_RECT_F r = D2D1::RectF(iconArea.right - width / 2, iconArea.top - height / 2, iconArea.right + width / 2, iconArea.top + height / 2);
    if (bounds) {
        float dx = 0, dy = 0;
        if (r.left < bounds->left)
            dx = bounds->left - r.left;
        else if (r.right > bounds->right)
            dx = bounds->right - r.right;
        if (r.top < bounds->top)
            dy = bounds->top - r.top;
        else if (r.bottom > bounds->bottom)
            dy = bounds->bottom - r.bottom;
        r.left += dx;
        r.right += dx;
        r.top += dy;
        r.bottom += dy;
    }
    return r;
}

void DrawCountBadge(ID2D1DeviceContext* d2d, IDWriteFactory* dwrite, IDWriteTextFormat* format, ID2D1SolidColorBrush* brush, D2D1_RECT_F iconArea,
                    float iconSize, float scale, int count, D2D1_COLOR_F fill, float opacity, D2D1_RECT_F bounds)
{
    if (!d2d || !dwrite || !format || !brush || count <= 0 || opacity <= 0.005f)
        return;
    const float h = std::max(design::kControlBadgeHeight * scale, iconSize * 0.44f);
    const std::wstring text = count > int(design::kControlBadgeMax) ? L"99+" : std::to_wstring(count);
    float w = h;
    if (count >= 10) {
        winrt::com_ptr<IDWriteTextLayout> layout;
        if (SUCCEEDED(UiTextLayout(dwrite, text, format, 200.f * scale, h, layout.put()))) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(layout->GetMetrics(&tm)))
                w = std::max(h, tm.width + 2 * h * design::kControlBadgePadX / design::kControlBadgeHeight);
        }
    }
    D2D1_RECT_F badge = BadgeRect(iconArea, w, h);
    D2D1_MATRIX_3X2_F xform{};
    d2d->GetTransform(&xform);
    if (xform._11 > 0.01f && xform._22 > 0.01f && bounds.right > bounds.left && bounds.bottom > bounds.top) {
        const float tx0 = badge.left * xform._11 + xform._31, ty0 = badge.top * xform._22 + xform._32;
        const float tx1 = badge.right * xform._11 + xform._31, ty1 = badge.bottom * xform._22 + xform._32;
        float dx = 0, dy = 0;
        if (tx0 < bounds.left)
            dx = bounds.left - tx0;
        else if (tx1 > bounds.right)
            dx = bounds.right - tx1;
        if (ty0 < bounds.top)
            dy = bounds.top - ty0;
        else if (ty1 > bounds.bottom)
            dy = bounds.bottom - ty1;
        badge.left += dx / xform._11;
        badge.right += dx / xform._11;
        badge.top += dy / xform._22;
        badge.bottom += dy / xform._22;
    }
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(badge, h / 2, h / 2);
    brush->SetColor(Alpha(fill, opacity));
    d2d->FillRoundedRectangle(rr, brush);
    brush->SetColor(D2D1::ColorF(1, 1, 1, opacity));
    DrawUiText(d2d, dwrite, text, format, badge, brush);
}

} // namespace atrium::kit
