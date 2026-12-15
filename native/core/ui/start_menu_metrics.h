// Shared layout metrics and geometry helpers for StartMenu implementation files.
#pragma once

#include "motion.h"
#include "design_tokens.h"
#include "shell/start_layout.h"

#include <d2d1.h>

#include <cwchar>
#include <string>

namespace atrium::start_menu_detail {

// DIP. The panel above, the status capsule (the bar's height) kGap below it.
// The panel: the search row, the grid (cols x rows cells, kGridPad at the
// sides), the page dots.
inline constexpr float kGap = 12;
inline constexpr float kSearchX = 24, kSearchTop = 20, kSearchH = design::kControlFieldHeight, kAllW = 108;
inline constexpr float kGridTop = 88, kGridFoot = design::kRowM, kGridPad = design::kSpaceXl;
// The menu's size (start.json's "size"): the tiles across and down, small to
// the largest. Medium is the 9 x 4, 704 x 480 of DESIGN.md.
struct StartGrid {
    int cols, rows;
};
inline constexpr StartGrid kStartGrids[StartLayout::kSizes] = {
    {7, 3},  // small
    {9, 4},  // medium
    {11, 5}, // large
    {13, 6}, // the largest
};
// The icons' size (start.json's "icon"), a choice of its own: how large a
// tile's icon and a folder's cover are drawn, the cell around them, and the
// name under the icon, which grows with the icon. Bigger icons need more
// room, so the panel follows.
struct StartIconSize {
    float icon, cellW, cellH, label, labelH;
};
inline constexpr StartIconSize kStartIcons[StartLayout::kSizes] = {
    {32, 64, 80, design::kTypeFootnote, design::kTypeFootnoteLine},  // small
    {40, 72, 88, design::kTypeFootnote, design::kTypeFootnoteLine},  // medium
    {48, 96, 104, design::kTypeBody, design::kTypeBodyLine},         // large
    {64, 112, 112, design::kTypeHeadline, design::kTypeHeadlineLine}, // the largest
};
inline constexpr float kRowH = design::kRowM, kRowIcon = design::kIconLgBox, kHeadH = design::kRowXs, kListTop = 84;
inline constexpr float kFolderHead = design::kRowL, kFolderFoot = 24, kFolderPad = design::kSpaceL; // the open folder: its name above its apps, its dots below
inline constexpr float kIndexW = 24, kHint = design::kRowL; // the A-Z list's letters down its left side; the letter picked, large
inline constexpr float kPowerW = 176, kPowerInset = 8;
inline constexpr float kGrip = design::kSpaceXxl; // the resize grip: the panel's top right corner
inline constexpr double kStageMs = 260, kStaggerMs = 12, kRippleMs = 520;
// The folder's card out of its tile, with a little overshoot; back into it quicker, without.
inline constexpr motion::Spring kFolderOpen{0.46f, 0.72f};
inline constexpr double kFolderAppMs = 300, kFolderAppStaggerMs = 22; // its apps, one after another
inline constexpr double kRestMs = 220, kEdgeMs = 550; // carrying a tile: the others make room; the page turns
inline constexpr float kGlideRate = 16; // tiles moving to their places (per second)
inline constexpr motion::Spring kResize{0.40f, 0.82f}; // the panel and the capsule to another size
inline constexpr wchar_t kLetters[] = L"#ABCDEFGHIJKLMNOPQRSTUVWXYZ";

inline bool In(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
inline int Index(const std::wstring& id, size_t prefix) { return int(wcstol(id.c_str() + prefix, nullptr, 10)); }
inline float Mix(float a, float b, float t) { return a + (b - a) * t; }
inline D2D1_RECT_F Mix(const D2D1_RECT_F& a, const D2D1_RECT_F& b, float t)
{
    return D2D1::RectF(Mix(a.left, b.left, t), Mix(a.top, b.top, t), Mix(a.right, b.right, t), Mix(a.bottom, b.bottom, t));
}

} // namespace atrium::start_menu_detail
