#include "ui/kit.h"

#include "motion.h"
#include "render/ui_font.h"
#include "ui/surface.h"

#include <winrt/base.h>

#include <algorithm>
#include <cmath>

namespace atrium::kit {

namespace {

constexpr float kPressRate = 30;
constexpr D2D1_COLOR_F kRaisedFace{1, 1, 1, 0.97f};
constexpr D2D1_COLOR_F kRaisedInk = Argb((0xE6u << 24) | (design::kColorInk.light & 0x00FFFFFFu)); // #111317 90%
constexpr float kRaisedHover = 0.93f, kRaisedPress = 0.84f;

// What a control's content is drawn in: white on the accent, dark on a raised disc, Faint disabled.
D2D1_COLOR_F Ink(const Theme& t, Style style, const State& s, D2D1_COLOR_F normal)
{
    if (s.disabled)
        return t.faint;
    if (style == Style::Accent || style == Style::OnAccent || s.selected)
        return t.accentText;
    return style == Style::Raised ? kRaisedInk : normal;
}

// The fill under a control in `style` and state `s` (transparent when there is none).
D2D1_COLOR_F Face(const Theme& t, Style style, const State& s)
{
    if (s.disabled)
        return style == Style::Tinted ? t.card : D2D1::ColorF(0, 0);
    if (style == Style::Accent || s.selected)
        return Mix(Mix(t.accent, D2D1::ColorF(1, 1, 1, 1), 0.08f * s.hover), D2D1::ColorF(0, 0, 0, 1), 0.15f * s.press);
    switch (style) {
    case Style::Tinted: return Mix(Mix(t.card, t.cardHot, s.hover), t.press, s.press);
    case Style::OnAccent: return Alpha(t.accentText, 0.18f + 0.14f * s.hover + 0.14f * s.press);
    case Style::Raised: {
        const float k = 1 - (1 - kRaisedHover) * s.hover - (kRaisedHover - kRaisedPress) * s.press;
        return D2D1::ColorF(k, k, k, kRaisedFace.a);
    }
    default: return Plate(t, s);
    }
}

// Draws the content (no halo) over a fill that is not the glass.
struct NoHalo {
    Canvas& c;
    bool was;
    NoHalo(Canvas& canvas, bool off) : c(canvas), was(canvas.halo) { c.halo = was && !off; }
    NoHalo(const NoHalo&) = delete;
    NoHalo& operator=(const NoHalo&) = delete;
    ~NoHalo() { c.halo = was; }
};

IconSize IconFor(float diameter) { return diameter >= design::kControlIconButtonLarge ? kIconMd : kIconSm; }

} // namespace

float States::Step(Canvas& c, Eased& e, bool on, float rateIn, float rateOut)
{
    const double dt = e.lastMs > 0 ? std::clamp(c.now - e.lastMs, 0.0, 100.0) : 0;
    e.lastMs = c.now;
    const float target = on ? 1.f : 0.f;
    e.value = motion::Approach(e.value, target, dt, on ? rateIn : rateOut);
    if (std::fabs(target - e.value) < 0.01f)
        e.value = target;
    else
        c.Continue();
    return e.value;
}

State States::Of(Canvas& c, const std::wstring& id, bool hovered, bool pressed)
{
    return {Step(c, hover_[id], hovered, motion::kHoverIn, motion::kHoverOut), Step(c, press_[id], pressed, kPressRate, kPressRate)};
}

float States::Hover(Canvas& c, const std::wstring& id, bool on) { return Step(c, hover_[id], on, motion::kHoverIn, motion::kHoverOut); }

void States::Clear()
{
    hover_.clear();
    press_.clear();
}

D2D1_COLOR_F AccentSubtext(const Theme& t) { return Alpha(t.accentText, 0.8f); }

D2D1_COLOR_F Plate(const Theme& t, const State& s)
{
    if (s.disabled)
        return D2D1::ColorF(0, 0);
    return Mix(Alpha(t.hover, s.hover), t.press, s.press);
}

float ButtonWidth(Canvas& c, const std::wstring& label, std::optional<Icon> icon, bool compact, Style style)
{
    const float pad = style == Style::Accent ? design::kControlButtonPadXAccent : compact ? design::kControlButtonPadXSmall : design::kControlButtonPadX;
    const float iconW = icon ? design::kIconSmBox + (label.empty() ? 0 : design::kControlButtonIconGap) : 0;
    return 2 * pad + iconW + c.TextWidth(label, compact ? design::kTypeFootnote : design::kTypeBody);
}

void Button(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& label, std::optional<Icon> icon, Style style, const State& s)
{
    const float h = r.bottom - r.top, radius = h / 2;
    const bool compact = h < (design::kControlButtonHeight + design::kControlButtonHeightSmall) / 2;
    const float size = compact ? design::kTypeFootnote : design::kTypeBody;
    c.Fill(r, radius, Face(t, style, s));
    const NoHalo plain(c, style == Style::Accent || style == Style::Raised || s.selected);
    const D2D1_COLOR_F ink = Ink(t, style, s, t.text);
    const float textW = c.TextWidth(label, size);
    const float iconW = icon ? design::kIconSmBox + (label.empty() ? 0 : design::kControlButtonIconGap) : 0;
    float x = (r.left + r.right - iconW - textW) / 2;
    if (icon) {
        c.Icon(*icon, D2D1::RectF(x, r.top, x + design::kIconSmBox, r.bottom), kIconSm, ink);
        x += iconW;
    }
    if (!label.empty())
        c.Text(label, D2D1::RectF(x, r.top, x + textW + 1, r.bottom), size, ink);
}

void IconButton(Canvas& c, const Theme& t, D2D1_POINT_2F o, float diameter, Icon icon, Style style, const State& s)
{
    const float r = diameter / 2;
    if (style == Style::Raised && !s.disabled)
        c.Circle(o.x, o.y + 1, r + 1.5f, D2D1::ColorF(0, 0, 0, 0.16f));
    c.Circle(o.x, o.y, r, Face(t, style, s));
    const NoHalo plain(c, style == Style::Accent || style == Style::Raised || style == Style::OnAccent || s.selected);
    const float k = 1 - (1 - design::kControlIconButtonPressScale) * s.press;
    c.BeginGroup(1, k, o.x, o.y);
    c.Icon(icon, D2D1::RectF(o.x - r, o.y - r, o.x + r, o.y + r), IconFor(diameter), Ink(t, style, s, t.text));
    c.EndGroup();
}

void Switch(Canvas& c, const Theme& t, D2D1_POINT_2F at, float on, const State& s)
{
    constexpr float kW = design::kControlSwitchWidth, kH = design::kControlSwitchHeight, kKnob = design::kControlSwitchKnob / 2,
                    kInset = design::kControlSwitchInset;
    const D2D1_RECT_F r = D2D1::RectF(at.x, at.y, at.x + kW, at.y + kH);
    c.Fill(r, kH / 2, s.disabled ? Alpha(t.track, 0.5f) : Mix(t.track, Mix(t.track, t.hover, 0.5f), s.hover));
    if (on > 0)
        c.Fill(r, kH / 2, Alpha(t.accent, std::clamp(on, 0.f, 1.f) * (s.disabled ? 0.5f : 1.f)));
    const float x = at.x + kInset + kKnob + (kW - 2 * kInset - 2 * kKnob) * on, cy = at.y + kH / 2;
    const NoHalo plain(c, true);
    c.Circle(x, cy + 0.5f, kKnob, D2D1::ColorF(0, 0, 0, 0.12f));
    c.Circle(x, cy, kKnob - 0.5f, D2D1::ColorF(1, 1, 1, 0.98f));
}

D2D1_RECT_F Slider(Canvas& c, const Theme& t, float left, float right, float cy, float value, bool glass, const State& s, bool muted)
{
    constexpr float kTrack = design::kControlSliderTrack, kKnob = design::kControlSliderKnob / 2;
    const D2D1_RECT_F track = D2D1::RectF(left, cy - kTrack / 2, right, cy + kTrack / 2);
    const float x = left + kKnob + (right - left - 2 * kKnob) * std::clamp(value, 0.f, 1.f);
    c.Fill(track, kTrack / 2, t.track);
    c.Fill(D2D1::RectF(left, track.top, x, track.bottom), kTrack / 2, s.disabled || muted ? t.faint : glass ? t.text : t.accent);
    if (!s.disabled) {
        const NoHalo plain(c, true);
        c.Circle(x, cy + 0.6f, kKnob + 0.5f, D2D1::ColorF(0, 0, 0, 0.16f));
        c.Circle(x, cy, kKnob, D2D1::ColorF(1, 1, 1, 0.98f));
    }
    return D2D1::RectF(left, cy - kKnob - design::kControlSliderHitPad, right, cy + kKnob + design::kControlSliderHitPad);
}

D2D1_RECT_F Scrubber(Canvas& c, const Theme& t, float left, float right, float cy, float value, bool seekable, D2D1_COLOR_F fill, const State& s)
{
    const float hot = seekable ? s.hover : 0;
    const float h = design::kControlSliderTrack + (design::kControlSliderScrubberHot - design::kControlSliderTrack) * hot;
    const D2D1_RECT_F track = D2D1::RectF(left, cy - h / 2, right, cy + h / 2);
    c.Fill(track, h / 2, t.track);
    if (seekable) {
        const float x = left + (right - left) * std::clamp(value, 0.f, 1.f);
        c.Fill(D2D1::RectF(left, track.top, x, track.bottom), h / 2, fill);
        if (hot > 0.01f) {
            const float r = design::kControlSliderScrubberKnob / 2 * motion::EaseOut(hot);
            c.Circle(x, cy, r, fill);
        }
    }
    return D2D1::RectF(left, cy - design::kControlSliderHitPad, right, cy + design::kControlSliderHitPad);
}

void LevelBar(Canvas& c, const Theme& t, D2D1_RECT_F bar, float value, Icon icon, bool muted, const State& s)
{
    const float h = bar.bottom - bar.top, r = h / 2;
    c.Fill(bar, r, s.disabled ? t.track : Mix(t.track, Mix(t.track, t.hover, 0.5f), s.hover));
    const D2D1_RECT_F mark = D2D1::RectF(bar.left, bar.top, bar.left + h, bar.bottom);
    const NoHalo plain(c, true);
    if (s.disabled) {
        c.Icon(icon, mark, kIconSm, t.faint);
        return;
    }
    // Milky on both kinds of glass: firmer over bright glass, where a faint outline keeps its end.
    const D2D1_RECT_F fill = D2D1::RectF(bar.left, bar.top, bar.left + h + (bar.right - bar.left - h) * std::clamp(value, 0.f, 1.f), bar.bottom);
    const float bright = c.DarkAt(fill);
    c.Fill(fill, r, Alpha(Argb(design::kColorLevelFill), muted ? 0.60f : 0.72f + 0.26f * bright));
    c.Stroke(fill, r, Alpha(Argb(design::kColorLevelEdge), 0.17f * bright), 0.75f);
    c.Icon(icon, mark, kIconSm, Alpha(Argb(design::kColorLevelIcon), 0.94f));
}

FieldParts Field(Canvas& c, const Theme& t, D2D1_RECT_F r, const FieldText& f, bool large, const State& s, const State& trail)
{
    const float h = r.bottom - r.top, mid = (r.top + r.bottom) / 2;
    const float size = large ? design::kTypeTitle : design::kTypeBody, line = large ? design::kTypeTitleLine : design::kTypeBodyLine;
    if (!large) {
        c.Fill(r, h / 2, Mix(t.card, t.cardHot, s.hover));
        c.Stroke(r, h / 2, f.focused ? t.accent : t.border, f.focused ? design::kControlFieldFocusStroke : 1.f);
    }
    const float box = large ? design::kIconMdBox : design::kIconSmBox, inset = large ? design::kControlFieldIconInsetLarge : design::kControlFieldIconInset;
    if (f.search)
        c.Icon(Icon::Search, D2D1::RectF(r.left + inset, r.top, r.left + inset + box, r.bottom), large ? kIconMd : kIconSm, t.subtext);
    FieldParts parts;
    const bool hasText = !f.text.empty() || !f.composition.empty();
    const float trailR = design::kControlIconButtonSmall / 2;
    float right = r.right - design::kSpaceS;
    if (f.password) {
        const D2D1_POINT_2F o = D2D1::Point2F(right - trailR, mid);
        IconButton(c, t, o, design::kControlIconButtonSmall, f.reveal ? Icon::EyeOff : Icon::Eye, Style::Plain, trail);
        parts.reveal = D2D1::RectF(o.x - trailR, o.y - trailR, o.x + trailR, o.y + trailR);
        right -= design::kControlIconButtonSmall + design::kSpaceXs;
    } else if (f.search && !f.text.empty()) {
        const D2D1_POINT_2F o = D2D1::Point2F(right - trailR, mid);
        IconButton(c, t, o, design::kControlIconButtonSmall, Icon::X, Style::Plain, trail);
        parts.clear = D2D1::RectF(o.x - trailR, o.y - trailR, o.x + trailR, o.y + trailR);
        right -= design::kControlIconButtonSmall + design::kSpaceXs;
    }
    const float left = f.search ? r.left + inset + box + (large ? design::kControlFieldTextGapLarge : design::kControlFieldTextGap) : r.left + inset;
    const D2D1_RECT_F text = D2D1::RectF(left, r.top, f.search || f.password ? right : r.right - inset, r.bottom);
    const float maxW = std::max(0.f, text.right - text.left);
    const std::wstring shown = f.password && !f.reveal ? std::wstring(f.text.size(), L'\u2022') : (f.text + f.composition);
    // Where the text starts: its left, or as far in as centring puts it.
    const float tw = hasText ? c.TextWidth(shown, size) : 0;
    const float start = text.left + (f.centred ? std::max(0.f, (maxW - c.TextWidth(hasText ? shown : f.placeholder, size)) / 2) : 0);
    const int align = f.centred ? 1 : 0;
    if (!hasText) {
        c.Text(f.placeholder, text, size, t.faint, DWRITE_FONT_WEIGHT_NORMAL, align);
        parts.caretX = start;
    } else if (!f.centred && tw > maxW) {
        // Longer than the field: keep its end in view.
        const float x0 = text.right - tw;
        c.Clip(text);
        c.Text(shown, D2D1::RectF(x0, text.top, x0 + tw + 4, text.bottom), size, t.text, DWRITE_FONT_WEIGHT_NORMAL, 0);
        c.Unclip();
        parts.caretX = text.right;
    } else {
        c.Text(shown, text, size, t.text, DWRITE_FONT_WEIGHT_NORMAL, align);
        parts.caretX = start + std::min(tw, maxW);
        if (!f.password && !f.composition.empty()) {
            const float x0 = start + std::min(c.TextWidth(f.text, size), maxW), y = mid + line * 0.45f;
            c.Line(x0, y, parts.caretX, y, t.text, 1);
        }
    }
    if (f.focused && f.caretOn)
        c.Fill(D2D1::RectF(parts.caretX, mid - line / 2, parts.caretX + design::kControlFieldCaret, mid + line / 2), design::kControlFieldCaret / 2, t.accent);
    return parts;
}

RowParts Row(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, const RowContent& row, const State& s)
{
    c.Fill(r, radius, s.selected && !s.disabled ? Face(t, Style::Accent, s) : Plate(t, s));
    const NoHalo plain(c, s.selected);
    const float lead = r.left + design::kSpaceXs, mid = (r.top + r.bottom) / 2;
    RowParts parts{D2D1::RectF(lead, r.top, lead + design::kControlRowLead, r.bottom), r.right - design::kControlRowTrailInset};
    const D2D1_COLOR_F ink = s.disabled ? t.faint : s.selected ? t.accentText : t.text;
    if (row.icon)
        c.Icon(*row.icon, parts.lead, kIconLg, ink);
    const float x = parts.lead.right + design::kControlRowTextGap;
    if (row.subtitle.empty()) {
        c.Text(row.title, D2D1::RectF(x, r.top, parts.trailRight, r.bottom), design::kTypeBody, ink);
    } else {
        const float half = design::kTypeBodyLine - 2; // the two lines' boxes meet on the row's middle
        c.Text(row.title, D2D1::RectF(x, mid - half, parts.trailRight, mid), design::kTypeBody, ink, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(row.subtitle, D2D1::RectF(x, mid, parts.trailRight, mid + half), design::kTypeFootnote,
               s.disabled ? t.faint :
               s.selected ? AccentSubtext(t) :
                            t.subtext);
    }
    return parts;
}

void SectionHeader(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& text)
{
    c.Text(text, r, design::kTypeFootnote, t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD);
}

float ChipWidth(Canvas& c, const std::wstring& label, std::optional<Icon> icon, bool compact)
{
    if (label.empty())
        return compact ? design::kControlButtonHeightSmall : design::kControlChipHeight;
    const float iconW = icon ? design::kIconSmBox + design::kControlButtonIconGap : 0;
    return 2 * (compact ? design::kControlButtonPadXSmall : design::kControlChipPadX) + iconW +
           c.TextWidth(label, compact ? design::kTypeFootnote : design::kTypeBody, DWRITE_FONT_WEIGHT_SEMI_BOLD);
}

void Chip(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& label, std::optional<Icon> icon, const State& s)
{
    const float h = r.bottom - r.top;
    const float size = h < (design::kControlChipHeight + design::kControlButtonHeightSmall) / 2 ? design::kTypeFootnote : design::kTypeBody;
    c.Fill(r, h / 2, Face(t, Style::Plain, s));
    const NoHalo plain(c, s.selected);
    const D2D1_COLOR_F ink = s.disabled ? t.faint : s.selected ? t.accentText : Mix(t.subtext, t.text, s.hover);
    const auto weight = s.selected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
    if (label.empty()) {
        if (icon)
            c.Icon(*icon, r, kIconSm, ink);
        return;
    }
    const float textW = c.TextWidth(label, size, weight);
    const float iconW = icon ? design::kIconSmBox + design::kControlButtonIconGap : 0;
    float x = (r.left + r.right - iconW - textW) / 2;
    if (icon) {
        c.Icon(*icon, D2D1::RectF(x, r.top, x + design::kIconSmBox, r.bottom), kIconSm, ink);
        x += iconW;
    }
    c.Text(label, D2D1::RectF(x, r.top, x + textW + 1, r.bottom), size, ink, weight);
}

std::vector<D2D1_RECT_F> PageDots(Canvas& c, const Theme& t, float cx, float cy, int pages, float current, int hovered)
{
    constexpr float kStep = design::kControlDotsStep, kR = design::kControlDotsSize / 2, kHitH = design::kControlIconButtonStandard / 2;
    std::vector<D2D1_RECT_F> hits;
    const float x0 = cx - float(pages - 1) * kStep / 2;
    for (int p = 0; p < pages; ++p) {
        const float x = x0 + float(p) * kStep;
        float lit = std::max(0.f, 1 - std::fabs(current - float(p)));
        if (p == hovered)
            lit = std::max(lit, 0.5f);
        c.Circle(x, cy, kR, Mix(t.track, t.text, lit));
        hits.push_back(D2D1::RectF(x - kStep / 2, cy - kHitH, x + kStep / 2, cy + kHitH));
    }
    return hits;
}

void Scrollbar(Canvas& c, const Theme& t, float right, float thumbTop, float thumbHeight, float shown, bool dragging, const State& s)
{
    if (shown <= 0.005f)
        return;
    const float w =
        design::kControlScrollbarWidth + (design::kControlScrollbarWidthHot - design::kControlScrollbarWidth) * std::max(s.hover, dragging ? 1.f : 0.f);
    const float x = right - design::kControlScrollbarInset;
    c.Fill(D2D1::RectF(x - w, thumbTop, x, thumbTop + thumbHeight), w / 2, Alpha(t.subtext, (dragging ? 0.56f : 0.40f) * shown));
}

void FocusRing(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, float shown)
{
    constexpr float kW = design::kControlFieldFocusStroke, kOut = kW / 2 + 1;
    c.Stroke(D2D1::RectF(r.left - kOut, r.top - kOut, r.right + kOut, r.bottom + kOut), radius + kOut, Alpha(t.accent, shown), kW);
}

void DropTarget(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, float shown)
{
    if (shown <= 0.001f)
        return;
    c.Fill(r, radius, Alpha(t.accent, 0.24f * shown));
    c.Stroke(r, radius, Alpha(t.accent, shown), design::kControlFieldFocusStroke);
}

void Checkbox(Canvas& c, const Theme& t, D2D1_POINT_2F at, bool checked, const State& s)
{
    constexpr float kSize = design::kControlCheckboxSize, kR = kSize / 2;
    const D2D1_RECT_F r = D2D1::RectF(at.x, at.y, at.x + kSize, at.y + kSize);
    if (checked) {
        c.Fill(r, kR, Face(t, Style::Accent, s));
        const NoHalo plain(c, true);
        c.Icon(Icon::Check, r, kIconXs, t.accentText);
        return;
    }
    c.Fill(r, kR, Face(t, Style::Tinted, s));
    c.Stroke(r, kR, t.faint, 1);
}

void Card(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius) { c.Fill(r, radius, t.card); }

void IconPlaceholder(Canvas& c, const Theme& t, D2D1_RECT_F r, std::optional<Icon> icon, const std::wstring& name)
{
    const float side = std::min(r.right - r.left, r.bottom - r.top);
    c.Fill(r, side * 0.22f, t.cardHot);
    if (icon) {
        const IconSize sz = side >= 48 ? kIconLg : side >= 32 ? kIconMd : kIconSm;
        c.Icon(*icon, r, sz, t.faint);
    } else if (!name.empty()) {
        c.Text(name.substr(0, 1), r, std::max(design::kTypeCaption, side * 0.45f), t.faint, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    }
}

D2D1_COLOR_F BadgeColor(const Theme& t, BadgeTone tone)
{
    switch (tone) {
    case BadgeTone::Red: return Red(t);
    case BadgeTone::Accent: return t.accent;
    case BadgeTone::Green: return Argb(design::kColorGreen);
    case BadgeTone::Orange: return Argb(design::kColorOrange);
    case BadgeTone::Faint: return t.faint;
    }
    return t.accent;
}

float BadgeCountWidth(Canvas& c, int count, float height)
{
    const std::wstring text = count > int(design::kControlBadgeMax) ? L"99+" : std::to_wstring(count);
    if (count < 10)
        return height;
    const float font = height * design::kTypeCaption / design::kControlBadgeHeight;
    const float pad = height * design::kControlBadgePadX / design::kControlBadgeHeight;
    return std::max(height, c.TextWidth(text, font, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 2 * pad);
}

void BadgeCount(Canvas& c, const Theme& t, D2D1_RECT_F iconArea, int count, BadgeTone tone, std::optional<D2D1_RECT_F> bounds, float opacity)
{
    if (count <= 0 || opacity <= 0.005f)
        return;
    constexpr float kH = design::kControlBadgeHeight;
    const std::wstring text = count > int(design::kControlBadgeMax) ? L"99+" : std::to_wstring(count);
    const float w = BadgeCountWidth(c, count, kH);
    const D2D1_RECT_F r = BadgeRect(iconArea, w, kH, bounds);
    c.Fill(r, kH / 2, Alpha(BadgeColor(t, tone), opacity));
    const NoHalo plain(c, true);
    c.Text(text, r, design::kTypeCaption, Alpha(t.accentText, opacity), DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
}

void BadgeDot(Canvas& c, const Theme& t, D2D1_RECT_F iconArea, BadgeTone tone, float opacity, std::optional<D2D1_RECT_F> bounds)
{
    if (opacity <= 0.005f)
        return;
    constexpr float kD = design::kControlBadgeDot;
    const D2D1_RECT_F r = BadgeRect(iconArea, kD, kD, bounds);
    c.Circle((r.left + r.right) / 2, (r.top + r.bottom) / 2, kD / 2, Alpha(BadgeColor(t, tone), opacity));
}

void BadgeDotAt(Canvas& c, const Theme& t, D2D1_POINT_2F centre, BadgeTone tone, float opacity)
{
    if (opacity <= 0.005f)
        return;
    c.Circle(centre.x, centre.y, design::kControlBadgeDot / 2, Alpha(BadgeColor(t, tone), opacity));
}

void StatusDot(Canvas& c, const Theme& t, D2D1_POINT_2F centre, BadgeTone tone, float opacity)
{
    if (opacity <= 0.005f)
        return;
    c.Circle(centre.x, centre.y, design::kControlBadgeStatusDot / 2, Alpha(BadgeColor(t, tone), opacity));
}

void Activity(Canvas& c, const Theme& t, D2D1_POINT_2F centre, float diameter, double startedMs)
{
    c.Continue();
    const double elapsed = startedMs > 0 ? std::max(0.0, c.now - startedMs) : double(design::kControlActivityDelay) + 200.0;
    if (elapsed < design::kControlActivityDelay)
        return;
    const float fade = motion::EaseOut(float(std::min(1.0, (elapsed - design::kControlActivityDelay) / 200.0)));
    const float stroke = diameter <= design::kControlActivitySmall    ? design::kIconSmStroke :
                         diameter <= design::kControlActivityStandard ? design::kIconLgStroke :
                                                                        design::kIconXlStroke;
    const float radius = std::max(1.f, (diameter - stroke) / 2);
    const float a0 = float(std::fmod(c.now / design::kControlActivityTurn, 1.0) * 360.0);
    c.Arc(centre.x, centre.y, radius, a0, a0 + design::kControlActivitySweep, Alpha(t.subtext, fade), stroke);
}

void ActivityLabel(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& text, double startedMs, float diameter)
{
    const float tw = text.empty() ? 0 : c.TextWidth(text, design::kTypeFootnote);
    const float gap = text.empty() ? 0 : design::kSpaceS;
    const float total = diameter + gap + tw;
    const float x = (r.left + r.right - total) / 2, cy = (r.top + r.bottom) / 2;
    Activity(c, t, D2D1::Point2F(x + diameter / 2, cy), diameter, startedMs);
    if (!text.empty())
        c.Text(text, D2D1::RectF(x + diameter + gap, r.top, x + total + 2, r.bottom), design::kTypeFootnote, t.subtext);
}

float TooltipWidth(Canvas& c, const std::wstring& text, float maxWidth)
{
    return std::min(maxWidth, c.TextWidth(text, design::kTypeFootnote) + 2 * design::kControlTooltipPadX);
}

D2D1_SIZE_F TooltipSize(Canvas& c, const std::wstring& text, float maxWidth)
{
    constexpr float kPadX = design::kControlTooltipPadX, kPadY = design::kSpaceXs, kMinH = design::kControlTooltipHeight;
    if (text.find(L'\n') == std::wstring::npos) {
        const float one = std::ceil(c.TextWidth(text, design::kTypeFootnote)) + 2 * kPadX;
        if (one <= maxWidth)
            return {one, kMinH};
    }
    const D2D1_SIZE_F sz = c.TextSize(text, design::kTypeFootnote, std::max(1.f, maxWidth - 2 * kPadX));
    return {std::min(maxWidth, std::ceil(sz.width) + 2 * kPadX), std::max(kMinH, std::ceil(sz.height) + 2 * kPadY)};
}

void Tooltip(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& text, float tailHeight, float tipX)
{
    const float h = r.bottom - r.top;
    const float radius = std::min(h / 2, design::kControlTooltipHeight / 2);
    if (tailHeight > 0) {
        c.Callout(r, radius, tipX, 12, tailHeight, 8, Solid(t));
        c.CalloutStroke(r, radius, tipX, 12, tailHeight, 8, t.border, 1.f);
    } else {
        c.Fill(r, radius, Solid(t));
        c.Stroke(r, radius, t.border, 1.f);
    }
    const NoHalo plain(c, true);
    const bool multi = h > design::kControlTooltipHeight + 1.f || text.find(L'\n') != std::wstring::npos;
    const float padY = multi ? design::kSpaceXs : 0.f;
    c.Text(text, D2D1::RectF(r.left + design::kControlTooltipPadX, r.top + padY, r.right - design::kControlTooltipPadX, r.bottom - padY), design::kTypeFootnote,
           t.text, DWRITE_FONT_WEIGHT_NORMAL, multi ? 0 : 1, multi);
}

std::optional<D2D1_RECT_F> EmptyState(Canvas& c, const Theme& t, D2D1_RECT_F r, const EmptyContent& e, const State& button)
{
    const float w = r.right - r.left;
    const float pad = std::min(design::kControlEmptyPad, std::max(0.f, (w - 80.f) / 2));
    const float left = r.left + pad, right = r.right - pad, textW = std::max(1.f, right - left);
    const float iconH = e.icon ? design::kControlEmptyIcon : 0;
    const int titleLines = e.title.empty() ? 0 : (c.TextWidth(e.title, design::kTypeBody, DWRITE_FONT_WEIGHT_SEMI_BOLD) > textW ? 2 : 1);
    const float titleH = float(titleLines) * design::kTypeBodyLine;
    const int noteLines = e.note.empty() ? 0 : (c.TextWidth(e.note, design::kTypeFootnote) > textW ? 2 : 1);
    const float noteH = float(noteLines) * design::kTypeFootnoteLine;
    const float btnH = e.action.empty() ? 0 : design::kControlButtonHeight;
    float total = 0;
    auto add = [&](float h, float gap) {
        if (h <= 0)
            return;
        if (total > 0)
            total += gap;
        total += h;
    };
    add(iconH, 0);
    add(titleH, design::kControlEmptyGap);
    add(noteH, design::kControlEmptyGap);
    add(btnH, design::kSpaceM);
    float y = (r.top + r.bottom - total) / 2;
    if (e.icon) {
        c.Icon(*e.icon, D2D1::RectF(left, y, right, y + iconH), kIconXl, t.faint);
        y += iconH + design::kControlEmptyGap;
    }
    if (!e.title.empty()) {
        c.Text(e.title, D2D1::RectF(left, y, right, y + titleH), design::kTypeBody, t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1, titleLines > 1);
        y += titleH + (noteH > 0 ? design::kControlEmptyGap : design::kSpaceM);
    }
    if (!e.note.empty()) {
        c.Text(e.note, D2D1::RectF(left, y, right, y + noteH), design::kTypeFootnote, t.faint, DWRITE_FONT_WEIGHT_NORMAL, 1, true);
        y += noteH + design::kSpaceM;
    }
    if (!e.action.empty()) {
        const float bw = std::min(textW, ButtonWidth(c, e.action, std::nullopt, false, Style::Tinted));
        const float cx = (r.left + r.right) / 2;
        const D2D1_RECT_F br = D2D1::RectF(cx - bw / 2, y, cx + bw / 2, y + btnH);
        Button(c, t, br, e.action, std::nullopt, Style::Tinted, button);
        return br;
    }
    return std::nullopt;
}

void AddTile(Canvas& c, const Theme& t, D2D1_RECT_F r, float radius, const State& s)
{
    const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    c.BeginGroup(1, PressScale(s.press), cx, cy);
    if (s.hover > 0.005f || s.press > 0.005f)
        c.Fill(r, radius, Mix(Alpha(t.cardHot, s.hover), t.press, s.press));
    c.StrokeDashed(r, radius, t.border, 1, 4, 3);
    c.Icon(Icon::Plus, r, kIconLg, t.subtext);
    c.EndGroup();
}

float TagWidth(Canvas& c, const std::wstring& label)
{
    return c.TextWidth(label, design::kTypeCaption, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 2 * design::kControlTagPadX;
}

void Tag(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& label, bool accent)
{
    const float h = r.bottom - r.top;
    c.Fill(r, h / 2, accent ? t.accent : t.card);
    const NoHalo plain(c, accent);
    c.Text(label, r, design::kTypeCaption, accent ? t.accentText : t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
}

float KeycapWidth(Canvas& c, const std::wstring& key) { return c.TextWidth(key, design::kTypeFootnote) + 2 * design::kControlKeycapPadX; }

void Keycap(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& key)
{
    c.Fill(r, design::kControlKeycapRadius, t.card);
    c.Text(key, r, design::kTypeFootnote, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1);
}

float KeyHintsWidth(Canvas& c, std::span<const KeyHint> hints)
{
    float w = 0;
    for (size_t i = 0; i < hints.size(); ++i) {
        if (i > 0)
            w += design::kSpaceM;
        for (size_t j = 0; j < hints[i].keys.size(); ++j) {
            if (j > 0)
                w += design::kSpaceXs;
            w += KeycapWidth(c, hints[i].keys[j]);
        }
        if (!hints[i].label.empty())
            w += design::kSpaceXs + c.TextWidth(hints[i].label, design::kTypeFootnote);
    }
    return w;
}

void KeyHints(Canvas& c, const Theme& t, D2D1_POINT_2F at, float height, std::span<const KeyHint> hints)
{
    constexpr float kH = design::kControlKeycapHeight;
    float x = at.x;
    const float top = at.y + (height - kH) / 2;
    for (size_t i = 0; i < hints.size(); ++i) {
        if (i > 0)
            x += design::kSpaceM;
        for (size_t j = 0; j < hints[i].keys.size(); ++j) {
            if (j > 0)
                x += design::kSpaceXs;
            const float kw = KeycapWidth(c, hints[i].keys[j]);
            Keycap(c, t, D2D1::RectF(x, top, x + kw, top + kH), hints[i].keys[j]);
            x += kw;
        }
        if (!hints[i].label.empty()) {
            x += design::kSpaceXs;
            const float lw = c.TextWidth(hints[i].label, design::kTypeFootnote);
            c.Text(hints[i].label, D2D1::RectF(x, at.y, x + lw + 2, at.y + height), design::kTypeFootnote, t.subtext);
            x += lw;
        }
    }
}

void Avatar(Canvas& c, const Theme& t, D2D1_RECT_F r, const std::wstring& name, const IconImage* image, const std::wstring& imageKey)
{
    if (image && !image->Empty()) {
        c.ImageCircle(imageKey, *image, r);
        return;
    }
    const float d = std::min(r.right - r.left, r.bottom - r.top);
    c.Circle((r.left + r.right) / 2, (r.top + r.bottom) / 2, d / 2, t.accent);
    if (!name.empty()) {
        const NoHalo plain(c, true);
        c.Text(name.substr(0, 1), r, d * 0.45f, t.accentText, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    }
}

void Ring(Canvas& c, const Theme& t, D2D1_POINT_2F centre, float radius, float fraction, D2D1_COLOR_F fill)
{
    const float stroke = radius * design::kControlRingStrokeRatio;
    c.Arc(centre.x, centre.y, radius, -90, 270, t.track, stroke);
    const float clamped = std::clamp(fraction, 0.f, 1.f);
    if (clamped > 0.001f)
        c.Arc(centre.x, centre.y, radius, -90, -90 + 360 * clamped, fill, stroke);
}

} // namespace atrium::kit
