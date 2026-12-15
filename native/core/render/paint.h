// Colour and badge helpers that need only Direct2D, shared by the control library (ui/kit.h) and the
// renderers that draw without a Canvas (the taskbar).
#pragma once

#include "design_tokens.h"

#include <d2d1_1.h>
#include <dwrite_3.h>

#include <optional>

namespace atrium::kit {

// `c` with its opacity scaled by `a` (a fade's progress, never a design value).
D2D1_COLOR_F Alpha(D2D1_COLOR_F c, float a);
D2D1_COLOR_F Mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float k);
// Converts an 0xAARRGGBB token to D2D1_COLOR_F.
constexpr D2D1_COLOR_F Argb(unsigned argb)
{
    return {float((argb >> 16) & 0xFFu) / 255.f, float((argb >> 8) & 0xFFu) / 255.f, float(argb & 0xFFu) / 255.f, float((argb >> 24) & 0xFFu) / 255.f};
}
constexpr D2D1_COLOR_F PairColor(design::ColorPair p, bool light) { return Argb(light ? p.light : p.dark); }
D2D1_RECT_F BadgeRect(D2D1_RECT_F iconArea, float width, float height, std::optional<D2D1_RECT_F> bounds = std::nullopt);
// D2D-only count badge for renderers without a Canvas (bar_painter): all coordinates in px.
void DrawCountBadge(ID2D1DeviceContext* d2d, IDWriteFactory* dwrite, IDWriteTextFormat* format, ID2D1SolidColorBrush* brush, D2D1_RECT_F iconArea,
                    float iconSize, float scale, int count, D2D1_COLOR_F fill, float opacity, D2D1_RECT_F bounds);

} // namespace atrium::kit
