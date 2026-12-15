#include "ui/glass_menu.h"
#include "design_tokens.h"
#include "ui/kit.h"

#include "log.h"
#include "render/ui_font.h"

#include <windowsx.h>

#include <algorithm>

namespace atrium {

namespace {

// The menu (CONTROLS.md): R20 round capsule rows 32 tall, 4 in from the glass (R16, concentric); an icon
// before the text, a check after it; dividers in an 8 DIP band.
constexpr float kRadius = design::kControlMenuRadius, kPad = design::kControlMenuPad, kRowH = design::kControlMenuItem, kSepH = design::kControlMenuSeparator,
                kHeaderH = design::kControlMenuHeader, kItemPad = design::kControlMenuItemPadX, kTextPx = design::kTypeBody,
                kMark = design::kIconSmBox + design::kSpaceS, kMinW = design::kControlMenuMinWidth, kMaxW = design::kControlMenuMaxWidth;

bool Choosable(const MenuEntry& e) { return !e.text.empty() && !e.disabled && !e.header; }

} // namespace

GlassMenu::GlassMenu(HINSTANCE instance) : surface_(instance, L"Atrium Menu", true)
{
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };
    surface_.onDismiss = [this] { Close(); };
    surface_.SetRadius(kRadius);
}

D2D1_SIZE_F GlassMenu::Size(float scale) const
{
    if (!dwrite_)
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.put()));
    float text = 0, h = 2 * kPad;
    for (const MenuEntry& e : entries_) {
        h += e.text.empty() ? kSepH : e.header ? kHeaderH : kRowH;
        if (!e.text.empty())
            text = std::max(text, MeasureUiText(dwrite_.get(), e.text, (e.header ? design::kTypeFootnote : kTextPx) * scale,
                                                e.header ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL) /
                                      scale);
    }
    float w = std::clamp(std::ceil(text) + 2 * kPad + 2 * kItemPad + (icons_ ? kMark : 0) + (checks_ ? kMark : 0), kMinW, kMaxW);
    return D2D1::SizeF(w, h);
}

void GlassMenu::RebuildRows(float widthDip)
{
    rows_.assign(entries_.size(), D2D1::RectF(0, 0, 0, 0));
    float y = kPad - scroll_;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const MenuEntry& e = entries_[i];
        if (e.text.empty()) {
            y += kSepH;
            continue;
        }
        const float rowH = e.header ? kHeaderH : kRowH;
        rows_[i] = D2D1::RectF(kPad, y, widthDip - kPad, y + rowH);
        y += rowH;
    }
}

RECT GlassMenu::ComputeRect(POINT at, MenuPlace place, D2D1_SIZE_F size, float scale) const
{
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& work = mi.rcWork;
    // Taller than the work area (a long overflow list): it scrolls.
    const LONG w = LONG(std::lround(size.width * scale)), gap = LONG(std::lround(4 * scale));
    const LONG h = std::min(LONG(std::lround(size.height * scale)), LONG(work.bottom - work.top) - 2 * gap);
    LONG x = 0, y = 0;
    if (place == MenuPlace::Right || place == MenuPlace::RightCentered || place == MenuPlace::Left || place == MenuPlace::LeftCentered) {
        const bool right = place == MenuPlace::Right || place == MenuPlace::RightCentered;
        const bool centered = place == MenuPlace::RightCentered || place == MenuPlace::LeftCentered;
        x = right ? at.x + gap : at.x - gap - w;
        if (right && x + w > work.right)
            x = at.x - gap - w;
        if (!right && x < work.left)
            x = at.x + gap;
        y = centered ? at.y - h / 2 : at.y;
    } else {
        const bool below = place == MenuPlace::Below || place == MenuPlace::BelowCentered;
        const bool centered = place == MenuPlace::AboveCentered || place == MenuPlace::BelowCentered;
        x = centered ? at.x - w / 2 : at.x;
        y = below ? at.y + gap : at.y - gap - h;
        if (below && y + h > work.bottom)
            y = at.y - gap - h; // no room below: above the point
        if (!below && y < work.top)
            y = at.y + gap;
        if (x + w > work.right)
            x = centered ? work.right - w : at.x - w;
    }
    x = std::clamp(x, work.left, std::max(work.left, work.right - w));
    y = std::clamp(y, work.top, std::max(work.top, work.bottom - h));
    return RECT{x, y, x + w, y + h};
}

void GlassMenu::Open(std::vector<MenuEntry> entries, POINT at, MenuPlace place, std::function<void(int)> onPick, std::function<void()> onClosed)
{
    ++sessionGen_;
    if (surface_.Visible()) {
        // Replaced by another menu: the old one closes as if dismissed (its owner hears of it).
        auto closed = std::move(onClosed_);
        onClosed_ = nullptr;
        onPick_ = nullptr;
        surface_.Hide(false);
        if (closed)
            closed();
    }
    for (size_t i = 0; i < entries_.size(); ++i)
        if (!entries_[i].icon.Empty())
            surface_.ForgetImage(L"menu|" + std::to_wstring(i));
    entries_ = std::move(entries);
    rows_.assign(entries_.size(), D2D1::RectF(0, 0, 0, 0));
    scroll_ = 0;
    onPick_ = std::move(onPick);
    onClosed_ = std::move(onClosed);
    anchor_ = at;
    place_ = place;
    hover_ = pressed_ = -1;
    states_.Clear();
    icons_ = std::ranges::any_of(entries_, [](const MenuEntry& e) { return !e.icon.Empty(); });
    checks_ = std::ranges::any_of(entries_, [](const MenuEntry& e) { return e.checked; });

    const RECT probe{at.x, at.y, at.x + 1, at.y + 1};
    const float s = PopupScale(probe);
    const D2D1_SIZE_F size = Size(s);
    contentH_ = size.height;
    const RECT rect = ComputeRect(at, place, size, s);
    surface_.Show(rect, true, at);
    Log(L"menu: opened (%zu rows)", entries_.size());
}

bool GlassMenu::UpdateEntries(uint64_t expectedSessionGen, std::vector<MenuEntry> entries)
{
    if (!surface_.Visible() || expectedSessionGen != sessionGen_ || pressed_ >= 0)
        return false;
    for (size_t i = 0; i < entries_.size(); ++i)
        if (!entries_[i].icon.Empty())
            surface_.ForgetImage(L"menu|" + std::to_wstring(i));
    entries_ = std::move(entries);
    scroll_ = 0;
    hover_ = -1;
    states_.Clear();
    icons_ = std::ranges::any_of(entries_, [](const MenuEntry& e) { return !e.icon.Empty(); });
    checks_ = std::ranges::any_of(entries_, [](const MenuEntry& e) { return e.checked; });

    const RECT probe{anchor_.x, anchor_.y, anchor_.x + 1, anchor_.y + 1};
    const float s = PopupScale(probe);
    const D2D1_SIZE_F size = Size(s);
    contentH_ = size.height;
    const RECT rect = ComputeRect(anchor_, place_, size, s);
    viewH_ = float(rect.bottom - rect.top) / s;
    RebuildRows(float(rect.right - rect.left) / s);
    POINT cursor{};
    if (GetCursorPos(&cursor) && PtInRect(&rect, cursor))
        hover_ = RowAtDip(float(cursor.x - rect.left) / s, float(cursor.y - rect.top) / s);
    surface_.Move(rect, true);
    surface_.Invalidate();
    return true;
}

void GlassMenu::Close()
{
    if (!surface_.Visible())
        return;
    ++sessionGen_;
    surface_.Hide();
    auto closed = std::move(onClosed_);
    onClosed_ = nullptr;
    onPick_ = nullptr;
    if (closed)
        closed();
}

void GlassMenu::Pick(int index)
{
    if (index < 0 || index >= int(entries_.size()) || !Choosable(entries_[size_t(index)]))
        return;
    ++sessionGen_;
    int id = entries_[size_t(index)].id;
    auto pick = std::move(onPick_);
    auto closed = std::move(onClosed_);
    onPick_ = nullptr;
    onClosed_ = nullptr;
    surface_.Hide();
    Log(L"menu: picked %d", id);
    if (pick)
        pick(id);
    if (closed)
        closed();
}

void GlassMenu::Paint(Canvas& c)
{
    const Theme& t = c.theme;
    RECT rr = surface_.Rect();
    const float w = float(rr.right - rr.left) / c.scale, h = float(rr.bottom - rr.top) / c.scale;
    if (c.panel)
        c.Fill(D2D1::RectF(0, 0, w, h), kRadius, t.panel);
    rows_.assign(entries_.size(), D2D1::RectF(0, 0, 0, 0));
    const float plateR = kRadius - kPad;
    viewH_ = h;
    scroll_ = std::clamp(scroll_, 0.f, std::max(0.f, contentH_ - h));
    c.Clip(D2D1::RectF(0, kPad / 2, w, h - kPad / 2));
    float y = kPad - scroll_;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const MenuEntry& e = entries_[i];
        if (e.text.empty()) {
            c.Line(kPad + kItemPad, y + kSepH / 2, w - kPad - kItemPad, y + kSepH / 2, t.divider);
            y += kSepH;
            continue;
        }
        const float rowH = e.header ? kHeaderH : kRowH;
        D2D1_RECT_F row = D2D1::RectF(kPad, y, w - kPad, y + rowH);
        rows_[i] = row;
        y += rowH;
        const float textLeft = row.left + kItemPad + (icons_ ? kMark : 0), textRight = row.right - kItemPad - (checks_ ? kMark : 0);
        if (e.header) {
            kit::SectionHeader(c, t, D2D1::RectF(textLeft, row.top, textRight, row.bottom), e.text);
            continue;
        }
        kit::State s = states_.Of(c, std::to_wstring(i), int(i) == hover_ && !e.disabled, int(i) == pressed_ && !e.disabled);
        s.disabled = e.disabled;
        c.Fill(row, plateR, kit::Plate(t, s));
        const D2D1_COLOR_F ink = e.disabled ? t.faint : t.text;
        const float cy = (row.top + row.bottom) / 2, box = design::kIconSmBox;
        if (!e.icon.Empty())
            c.Image(L"menu|" + std::to_wstring(i), e.icon, D2D1::RectF(row.left + kItemPad, cy - box / 2, row.left + kItemPad + box, cy + box / 2),
                    kit::DisabledContent(e.disabled));
        if (e.checked)
            c.Icon(Icon::Check, D2D1::RectF(row.right - kItemPad - box, cy - box / 2, row.right - kItemPad, cy + box / 2), kIconSm, ink);
        c.Text(e.text, D2D1::RectF(textLeft, row.top, textRight, row.bottom), kTextPx, ink);
    }
    c.Unclip();
}

int GlassMenu::RowAtDip(float x, float y) const
{
    for (size_t i = 0; i < rows_.size() && i < entries_.size(); ++i) {
        const D2D1_RECT_F& r = rows_[i];
        if (x >= r.left && x < r.right && y >= r.top && y < r.bottom && Choosable(entries_[i]))
            return int(i);
    }
    return -1;
}

int GlassMenu::RowAt(POINT pt) const
{
    const float s = surface_.Scale();
    return RowAtDip(float(pt.x) / s, float(pt.y) / s);
}

void GlassMenu::Move(int step)
{
    const int n = int(entries_.size());
    if (n == 0)
        return;
    int i = hover_;
    for (int tries = 0; tries < n; ++tries) {
        i = i < 0 ? (step > 0 ? 0 : n - 1) : (i + step + n) % n;
        if (Choosable(entries_[size_t(i)])) {
            hover_ = i;
            // Keep it in view (rows_ are where the last frame drew them).
            if (size_t(i) < rows_.size()) {
                const D2D1_RECT_F& r = rows_[size_t(i)];
                if (r.bottom > r.top) {
                    if (r.top < kPad)
                        scroll_ -= kPad - r.top;
                    else if (r.bottom > viewH_ - kPad)
                        scroll_ += r.bottom - (viewH_ - kPad);
                }
            }
            surface_.Invalidate();
            return;
        }
    }
}

bool GlassMenu::Message(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && surface_.Visible())
            Close();
        return false;
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
            tracking_ = TrackMouseEvent(&tme) != FALSE;
        }
        int h = RowAt(pt);
        if (h != hover_) {
            hover_ = h;
            surface_.Invalidate();
        }
        return true;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        hover_ = pressed_ = -1;
        surface_.Invalidate();
        return true;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        pressed_ = RowAt(pt);
        surface_.Invalidate();
        return true;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        int h = RowAt(pt);
        bool same = h >= 0 && h == pressed_;
        pressed_ = -1;
        surface_.Invalidate();
        if (same)
            Pick(h);
        return true;
    }
    case WM_MOUSEWHEEL:
        scroll_ -= float(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA * kRowH * 3;
        surface_.Invalidate();
        return true;
    case WM_KEYDOWN:
        if (w == VK_ESCAPE)
            Close();
        else if (w == VK_DOWN || w == VK_UP)
            Move(w == VK_DOWN ? 1 : -1);
        else if (w == VK_RETURN || w == VK_SPACE)
            Pick(hover_);
        else
            return false;
        return true;
    default: break;
    }
    (void)result;
    return false;
}

} // namespace atrium
