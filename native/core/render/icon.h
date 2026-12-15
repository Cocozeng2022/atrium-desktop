// Atrium's icons (assets/icons, docs/DESIGN.md §7): line symbols on a 24 grid, their paths within
// 3..21, drawn at one of the icon sizes so the path and its stroke fill that size's live area and the
// stroke is that size's token. Geometry is built once per factory in a caller-owned cache.
#pragma once

#include "icon_data.h"
#include "round_stroke.h"
#include "design_tokens.h"

#include <d2d1_1.h>
#include <winrt/base.h>

#include <array>
#include <iterator>

namespace atrium {

// An icon size: the live area its content fills and its stroke (DIP).
struct IconSize {
    float live, stroke;
};
inline constexpr IconSize kIconXs{design::kIconXsLive, design::kIconXsStroke};
inline constexpr IconSize kIconSm{design::kIconSmLive, design::kIconSmStroke};
inline constexpr IconSize kIconMd{design::kIconMdLive, design::kIconMdStroke};
inline constexpr IconSize kIconLg{design::kIconLgLive, design::kIconLgStroke};
inline constexpr IconSize kIconXl{design::kIconXlLive, design::kIconXlStroke};

inline constexpr float kIconGridMid = 12, kIconGridSpan = 18; // the 24 grid's centre and its paths' span (3..21)

// The grid's scale at `size`: the span and the stroke fill the live area.
constexpr float IconScale(IconSize size) { return (size.live - size.stroke) / kIconGridSpan; }

// The ink of `icon` at `size` (DIP) around the point it is centred on, the stroke included: the menu bar
// spaces its marks by it.
constexpr D2D1_RECT_F IconInk(Icon icon, IconSize size)
{
    const IconShape& s = kIconShapes[size_t(icon)];
    const float k = IconScale(size), half = s.filled ? 0 : size.stroke / 2;
    return {(s.left - kIconGridMid) * k - half, (s.top - kIconGridMid) * k - half, (s.right - kIconGridMid) * k + half, (s.bottom - kIconGridMid) * k + half};
}

struct IconCache {
    winrt::com_ptr<ID2D1Factory> factory;
    std::array<winrt::com_ptr<ID2D1PathGeometry>, std::size(kIconShapes)> paths;
    RoundStrokeCache stroke;

    void Clear()
    {
        paths = {};
        stroke.Clear();
        factory = nullptr;
    }
};

// `icon` at `size` centred on (cx, cy), all in px.
void DrawIcon(ID2D1DeviceContext* d2d, ID2D1SolidColorBrush* brush, IconCache* cache, Icon icon, float cx, float cy, IconSize size, D2D1_COLOR_F ink);

} // namespace atrium
