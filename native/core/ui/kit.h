// Atrium's controls (docs/CONTROLS.md): one definition of each, drawn on a Canvas. A surface lays
// them out and keeps their hit areas; it never draws a control itself. Every size comes from the
// design tokens; every colour from the Theme by the control's State.
#pragma once

#include "render/icon.h"
#include "render/paint.h"
#include "design_tokens.h"
#include "ui/popup_theme.h"

#include <d2d1_1.h>
#include <dwrite_3.h>

#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace atrium {

class Canvas;
struct IconImage;

namespace kit {

// A control's state: hover and press as eased progress (0..1), selected and disabled as flags.
struct State {
    float hover = 0, press = 0;
    bool selected = false, disabled = false;
};

// The eased hover and press of a surface's elements, by id (hover 20/s in, 11/s out; press 30/s);
// asks the canvas for frames while one is moving.
class States {
public:
    State Of(Canvas& c, const std::wstring& id, bool hovered, bool pressed = false);
    float Hover(Canvas& c, const std::wstring& id, bool on);
    void Clear();

private:
    struct Eased {
        float value = 0;
        double lastMs = 0;
    };
    static float Step(Canvas& c, Eased& e, bool on, float rateIn, float rateOut);
    std::unordered_map<std::wstring, Eased> hover_, press_;
};

inline D2D1_COLOR_F Red(const Theme& t) { return PairColor(design::kColorRed, t.light); }
inline D2D1_COLOR_F Solid(const Theme& t) { return PairColor(design::kColorSolid, t.light); }
inline D2D1_COLOR_F RippleColor(const Theme& t) { return D2D1::ColorF(1, 1, 1, t.light ? design::kInkRipple.dark : design::kInkRipple.light); }
constexpr float PressScale(float press, bool card = false) { return 1.f - (1.f - (card ? design::kControlPressCard : design::kControlPressTile)) * press; }
constexpr float DisabledContent(bool disabled) { return disabled ? design::kControlDisabledContent : 1.f; }
// The plate under a control in state `s`: Hover by the hover's progress, drawn towards Press by the press's.
D2D1_COLOR_F Plate(const Theme& t, const State& s);

enum class Style {
    Plain,  // no plate until hovered or pressed
    Tinted, // a Card plate always
    Accent, // the accent, its content white
    Raised,   // a white disc over a picture, its content dark
    OnAccent, // over an accent fill (a picked row): white 18%, 32% hovered, its content white
};

// Secondary text over the accent or a function colour: white 80%.
D2D1_COLOR_F AccentSubtext(const Theme& t);

// A capsule with a label and an optional icon before it; 32 tall, or 24 (small: Footnote).
void Button(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& label, std::optional<Icon> icon, Style style, const State& s);
float ButtonWidth(Canvas& c, const std::wstring& label, std::optional<Icon> icon, bool compact, Style style);

// A disc with an icon: 24 or 32 (16 icon box), 40 (20).
void IconButton(Canvas& c, const Theme& t, D2D1_POINT_2F centre, float diameter, Icon icon, Style style, const State& s);

// The 44 x 24 switch with its top left at `at`; `on` eases 0..1 as the knob travels.
void Switch(Canvas& c, const Theme& t, D2D1_POINT_2F at, float on, const State& s);

// A slider's track from `left` to `right` on `cy`, filled to `value` (0..1): Text on glass, the accent on a
// solid surface; `muted` pales the fill and keeps the knob (a muted volume). Returns its hit area.
D2D1_RECT_F Slider(Canvas& c, const Theme& t, float left, float right, float cy, float value, bool glass, const State& s, bool muted = false);
// A slider without a knob (a timeline): when `seekable`, hovering thickens it and shows a knob at `value`.
D2D1_RECT_F Scrubber(Canvas& c, const Theme& t, float left, float right, float cy, float value, bool seekable, D2D1_COLOR_F fill, const State& s);
// The control centre's level: a 24-tall capsule filled milky white to `value`, `icon` at its start; `muted`
// pales the fill (a muted volume keeps its level).
void LevelBar(Canvas& c, const Theme& t, D2D1_RECT_F bar, float value, Icon icon, bool muted, const State& s);

struct FieldText {
    std::wstring text, composition, placeholder;
    bool focused = false, caretOn = false; // caretOn: the caret's blink is on this frame
    bool search = true;                    // the search icon before the text; off: a bare field (renaming in place)
    bool centred = false;                  // the text centred (a name under a tile)
    bool password = false;                 // dots behind the text, with a trailing eye toggle
    bool reveal = false;                   // password: plain text shown
};
struct FieldParts {
    float caretX = 0;                  // where the caret stands (DIP), for the input method
    std::optional<D2D1_RECT_F> clear;  // the clear button, while there is text
    std::optional<D2D1_RECT_F> reveal; // the password visibility toggle
};
// A text field: 40 tall, a capsule; large, 56 and bare (a panel's top); any other height (renaming in place)
// keeps the capsule. `trail` is the clear or password-reveal button's state.
FieldParts Field(Canvas& c, const Theme& t, D2D1_RECT_F r, const FieldText& f, bool large, const State& s, const State& trail = {});

struct RowContent {
    std::optional<Icon> icon; // in the lead column; none: the lead is the caller's (an app icon, a disc)
    std::wstring title, subtitle;
};
struct RowParts {
    D2D1_RECT_F lead;  // the 36-wide lead column
    float trailRight;  // the right edge of the trailing part (12 in)
};
// A list row: its plate (`radius` from the container), the lead column, the title (and subtitle).
RowParts Row(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, const RowContent& row, const State& s);
// A section's title over rows: Footnote Semibold, Subtext, from `left`.
void SectionHeader(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& text);

// One of a set of capsules to pick from: 32 tall, or 24 (compact: Footnote); selected, the accent.
void Chip(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& label, std::optional<Icon> icon, const State& s);
float ChipWidth(Canvas& c, const std::wstring& label, std::optional<Icon> icon, bool compact = false);

// Page dots centred on (cx, cy); `current` eases between pages, `hovered` the dot under the pointer
// (-1: none). Returns each dot's hit area.
std::vector<D2D1_RECT_F> PageDots(Canvas& c, const Theme& t, float cx, float cy, int pages, float current, int hovered);

// A scroll bar's thumb along a container's right edge `right`; `shown` fades it in and out, `dragging`
// darkens it.
void Scrollbar(Canvas& c, const Theme& t, float right, float thumbTop, float thumbHeight, float shown, bool dragging, const State& s);

// Keyboard focus (or the keyboard's pick in a grid) round `r`: a 1.5 accent ring just outside it, concentric.
void FocusRing(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, float shown = 1);
// Where a dragged element would land: an accent wash and ring over `r`, as `shown` (0..1) eases in.
void DropTarget(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, float shown);

// A check box, 20 square at `at` (its top left): Card and a Border edge; checked, the accent with a white check.
void Checkbox(Canvas& c, const Theme& t, D2D1_POINT_2F at, bool checked, const State& s);

// A card under a group of content.
void Card(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius = design::kControlCardRadius);

// A placeholder for a missing or loading app icon: Card Hover, radius 0.22 * side, Faint icon or initial.
void IconPlaceholder(Canvas& c, const Theme& t, D2D1_RECT_F r, std::optional<Icon> icon = std::nullopt, const std::wstring& name = {});

// A badge's semantic colour.
enum class BadgeTone { Red, Accent, Green, Orange, Faint };
D2D1_COLOR_F BadgeColor(const Theme& t, BadgeTone tone);
// Places a badge of `width` x `height` centred on the top-right corner of `iconArea`, clamped to `bounds`.
float BadgeCountWidth(Canvas& c, int count, float height = design::kControlBadgeHeight);
void BadgeCount(Canvas& c, const Theme& t, D2D1_RECT_F iconArea, int count, BadgeTone tone, std::optional<D2D1_RECT_F> bounds = std::nullopt,
                float opacity = 1);
void BadgeDot(Canvas& c, const Theme& t, D2D1_RECT_F iconArea, BadgeTone tone, float opacity = 1, std::optional<D2D1_RECT_F> bounds = std::nullopt);
void BadgeDotAt(Canvas& c, const Theme& t, D2D1_POINT_2F centre, BadgeTone tone, float opacity = 1);
void StatusDot(Canvas& c, const Theme& t, D2D1_POINT_2F centre, BadgeTone tone, float opacity = 1);

// A spinning 270° activity arc (16 / 24 / 32), fading in after 150 ms.
void Activity(Canvas& c, const Theme& t, D2D1_POINT_2F centre, float diameter, double startedMs);
// Centred spinner + Footnote Subtext label (8 DIP gap) inside `r`.
void ActivityLabel(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& text, double startedMs, float diameter = design::kControlActivitySmall);

// A tooltip capsule (Footnote, 24 tall, 8 padX, max 320 wide wrapping with 4 padY and radius 12,
// opaque Solid fill, 1 Border, optional 4 tail).
float TooltipWidth(Canvas& c, const std::wstring& text, float maxWidth = 320);
D2D1_SIZE_F TooltipSize(Canvas& c, const std::wstring& text, float maxWidth = 320);
void Tooltip(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& text, float tailHeight = 0, float tipX = 0);

// A centred empty state (optional 32 Faint icon, Body Semibold title, optional Footnote note, optional Tinted button).
struct EmptyContent {
    std::optional<Icon> icon;
    std::wstring title, note, action;
};
std::optional<D2D1_RECT_F> EmptyState(Canvas& c, const Theme& t, D2D1_RECT_F r, const EmptyContent& e, const State& button = {});

// A dashed (4/3) add tile at the end of a grid: transparent at rest, Card Hover on hover, 0.92 on press, 24 Plus.
void AddTile(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, const State& s);

// A non-interactive small pill tag: 20 tall, 8 padX, Caption Semibold.
float TagWidth(Canvas& c, const std::wstring& label);
void Tag(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& label, bool accent = false);

// A keyboard keycap (20 tall, 6 padX, radius 4, Footnote) and a hint strip of keycaps + descriptions.
float KeycapWidth(Canvas& c, const std::wstring& key);
void Keycap(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& key);
struct KeyHint {
    std::vector<std::wstring> keys;
    std::wstring label;
};
float KeyHintsWidth(Canvas& c, std::span<const KeyHint> hints);
void KeyHints(Canvas& c, const Theme& t, D2D1_POINT_2F at, float height, std::span<const KeyHint> hints);

// A circular avatar (24 or 32): image clipped to circle, or Accent disc with white initial.
void Avatar(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& name, const IconImage* image = nullptr, const std::wstring& imageKey = {});

// A proportional ring (stroke = radius * 0.24): Track circle + clockwise fill arc from top.
void Ring(Canvas& c, const Theme& t, D2D1_POINT_2F centre, float radius, float fraction, D2D1_COLOR_F fill);

} // namespace kit
} // namespace atrium
