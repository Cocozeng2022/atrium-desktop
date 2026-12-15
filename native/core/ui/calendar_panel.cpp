#include "ui/calendar_panel.h"
#include "design_tokens.h"

#include "bar_edge.h"
#include "localization.h"
#include "clock.h"
#include "log.h"
#include "motion.h"
#include "shell/lunar.h"
#include "shell/shell_launch.h"

#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace atrium {

namespace {

// The right-hand popups' width and content padding (DESIGN.md §10); a day is a list row tall.
constexpr float kW = design::kPopupWidth, kPad = design::kPopupPadContent, kGap = design::kPopupGap, kMonthH = 48, kWeekH = 24, kCellH = design::kRowM,
                kFooter = design::kRowM;
constexpr UINT_PTR kTickTimer = 1;
constexpr double kMonthMs = 260;

bool In(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
const wchar_t* const kWeekNamesEn[] = {L"M", L"T", L"W", L"T", L"F", L"S", L"S"};
const wchar_t* WeekHeader(int wd) { return LanguageIsEnglish() ? kWeekNamesEn[wd] : kCalendarWeekNames[wd]; }
void OpenUri(const wchar_t* uri)
{
    LaunchRequest req;
    req.target = uri;
    req.verb = L"open";
    req.kind = LaunchTargetKind::Uri;
    req.privilege = LaunchPrivilege::ShellDefault;
    ShellLaunchAsync(std::move(req));
}

} // namespace

CalendarPanel::CalendarPanel(HINSTANCE instance) : surface_(instance, L"Atrium Calendar", true)
{
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };
    surface_.onDismiss = [this] { Close(); };
    DWORD first = 0;
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&first), 2))
        firstWeekday_ = int(first % 7);
}

void CalendarPanel::ShowMonth(int y, int m, int direction)
{
    year_ = y;
    month_ = m;
    monthDir_ = direction;
    monthMs_ = ClockMs();
    // Six weeks from the week holding the 1st.
    int lead = (Weekday(y, m, 1) - firstWeekday_ + 7) % 7;
    int py = m == 1 ? y - 1 : y, pm = m == 1 ? 12 : m - 1;
    int cy = py, cm = pm, cd = DaysIn(py, pm) - lead + 1;
    if (lead == 0) {
        cy = y;
        cm = m;
        cd = 1;
    }
    days_.clear();
    for (int i = 0; i < 42; ++i) {
        Day day{cy, cm, cd};
        day.lunar = lunar_.DayLabel(cy, cm, cd, &day.festival);
        days_.push_back(std::move(day));
        if (++cd > DaysIn(cy, cm)) {
            cd = 1;
            cm = cm == 12 ? 1 : cm + 1;
            cy = cm == 1 ? cy + 1 : cy;
        }
    }
    surface_.Invalidate();
}

D2D1_SIZE_F CalendarPanel::Size() const { return D2D1::SizeF(kW, kMonthH + kWeekH + 6 * kCellH + 8 + kFooter + kGap + barH_); }

void CalendarPanel::Place()
{
    RECT r = PopupRect(bar_, Size(), PopupAlign::Right);
    if (surface_.Visible())
        surface_.Move(r); // pops out of its entry on the bar
    else
        surface_.Show(r, true, PopupOrigin(bar_, r, anchor_));
}

void CalendarPanel::Open(RECT anchor, RECT bar)
{
    anchor_ = anchor;
    bar_ = bar;
    hover_.clear();
    pressed_.clear();
    states_.Clear();
    GetLocalTime(&selected_);
    ShowMonth(selected_.wYear, selected_.wMonth, 0);
    Place();
    SetTimer(surface_.Hwnd(), kTickTimer, 1000, nullptr);
    Log(L"calendar: opened");
}

void CalendarPanel::Close()
{
    if (!surface_.Visible())
        return;
    KillTimer(surface_.Hwnd(), kTickTimer);
    surface_.Hide();
    lastClosed_ = GetTickCount64();
}

void CalendarPanel::Paint(Canvas& c)
{
    const Theme& t = c.theme;
    hits_.clear();
    const RECT rr = surface_.Rect();
    const float winH = std::max(1.f, float(rr.bottom - rr.top) / c.scale);
    const bool fromTop = EdgeOf(bar_) == BarEdge::Top;
    D2D1_RECT_F cap = fromTop ? D2D1::RectF(0, 0, kW, barH_) : D2D1::RectF(0, winH - barH_, kW, winH);
    D2D1_RECT_F card = fromTop ? D2D1::RectF(0, barH_ + kGap, kW, winH) : D2D1::RectF(0, 0, kW, winH - kGap - barH_);
    std::vector<ShapeDip> shapes{{card, radius_}, {cap, barH_ / 2}};
    if (c.panel)
        for (const ShapeDip& sh : shapes)
            c.Fill(sh.rect, sh.radius, t.panel);
    surface_.SetShapes(shapes);
    PaintMonth(c, t, card);
    PaintCapsule(c, t, cap);
}

void CalendarPanel::PaintNavButton(Canvas& c, const Theme& t, const std::wstring& id, D2D1_RECT_F b, std::optional<Icon> icon, const std::wstring& label)
{
    const kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    if (icon)
        kit::IconButton(c, t, D2D1::Point2F((b.left + b.right) / 2, (b.top + b.bottom) / 2), design::kControlIconButtonStandard, *icon, kit::Style::Plain, s);
    else
        kit::Button(c, t, b, label, std::nullopt, kit::Style::Plain, s);
    hits_.push_back({b, id});
}

void CalendarPanel::PaintMonthHeader(Canvas& c, const Theme& t, D2D1_RECT_F card, const SYSTEMTIME& now)
{
    const float w = card.right - card.left;
    const std::wstring title = LanguageIsEnglish() ? std::wstring(kCalendarMonthsEn[std::clamp(month_, 1, 12) - 1]) + L" " + std::to_wstring(year_) :
                                                     std::to_wstring(year_) + L"年" + std::to_wstring(month_) + L"月";
    c.Text(title, D2D1::RectF(kPad, card.top, w / 2 + 20, card.top + kMonthH), design::kTypeHeadline, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const float by = card.top + kMonthH / 2, d = design::kControlIconButtonStandard;
    const D2D1_RECT_F next = D2D1::RectF(w - kPad - d, by - d / 2, w - kPad, by + d / 2);
    const D2D1_RECT_F prev = D2D1::RectF(next.left - design::kSpaceXs - d, by - d / 2, next.left - design::kSpaceXs, by + d / 2);
    PaintNavButton(c, t, L"prev", prev, Icon::ChevronLeft, L"");
    PaintNavButton(c, t, L"next", next, Icon::ChevronRight, L"");
    const bool away =
        year_ != now.wYear || month_ != now.wMonth || selected_.wYear != now.wYear || selected_.wMonth != now.wMonth || selected_.wDay != now.wDay;
    if (away) {
        const std::wstring label = Tr(L"Today");
        const float bw = kit::ButtonWidth(c, label, std::nullopt, false, kit::Style::Plain), bh = design::kControlButtonHeight;
        PaintNavButton(c, t, L"today", D2D1::RectF(prev.left - design::kSpaceS - bw, by - bh / 2, prev.left - design::kSpaceS, by + bh / 2), std::nullopt,
                       label);
    }
}

void CalendarPanel::PaintDayCell(Canvas& c, const Theme& t, const SYSTEMTIME& now, size_t index, D2D1_RECT_F cell)
{
    const Day& d = days_[index];
    const std::wstring id = L"day:" + std::to_wstring(index);
    const bool inMonth = d.m == month_, today = d.y == now.wYear && d.m == now.wMonth && d.d == now.wDay;
    const bool sel = d.y == selected_.wYear && d.m == selected_.wMonth && d.d == selected_.wDay;
    const kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    constexpr float kRadius = design::kRadiusM;
    if (today)
        c.Fill(cell, kRadius, kit::Mix(kit::Mix(t.accent, kit::Argb(design::kColorAccentHover), s.hover), kit::Argb(design::kColorAccentPressed), s.press));
    else
        c.Fill(cell, kRadius, kit::Plate(t, s));
    if (sel && !today)
        kit::FocusRing(c, t, cell, kRadius);
    const D2D1_COLOR_F ink = today ? t.accentText : inMonth ? t.text : t.faint;
    const D2D1_COLOR_F under = today ? t.accentText : !inMonth ? t.faint : d.festival ? t.accent : t.subtext;
    const bool halo = c.halo;
    if (today)
        c.halo = false;
    const bool lunar = !d.lunar.empty();
    c.Text(std::to_wstring(d.d), D2D1::RectF(cell.left, cell.top + (lunar ? 3 : 0), cell.right, lunar ? cell.top + 24 : cell.bottom), design::kTypeHeadline,
           ink, today ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, 1);
    if (lunar)
        c.Text(d.lunar, D2D1::RectF(cell.left - 2, cell.top + 23, cell.right + 2, cell.bottom - 2), design::kTypeCaption, under, DWRITE_FONT_WEIGHT_NORMAL, 1);
    c.halo = halo;
    hits_.push_back({cell, id});
}

void CalendarPanel::PaintMonthGrid(Canvas& c, const Theme& t, D2D1_RECT_F card, const SYSTEMTIME& now)
{
    // Weekday names, then six weeks; the month slides in from the side it came from.
    const float w = card.right - card.left, cellW = (w - 2 * kPad) / 7, top = card.top + kMonthH;
    for (int i = 0; i < 7; ++i) {
        const int wd = (firstWeekday_ + i) % 7;
        c.Text(WeekHeader(wd), D2D1::RectF(kPad + float(i) * cellW, top, kPad + float(i + 1) * cellW, top + kWeekH), design::kTypeFootnote,
               wd >= 5 ? t.subtext : t.faint, DWRITE_FONT_WEIGHT_NORMAL, 1);
    }
    const float e = motion::EaseOut(float((c.now - monthMs_) / kMonthMs));
    if (e < 1)
        c.Continue();
    const float gridTop = top + kWeekH;
    c.Clip(D2D1::RectF(0, gridTop - 2, w, gridTop + 6 * kCellH + 4));
    c.BeginGroup(monthDir_ ? e : 1, 1, w / 2, gridTop + 3 * kCellH, float(monthDir_) * 28 * (1 - e), 0);
    for (size_t i = 0; i < days_.size(); ++i) {
        const size_t col = i % 7, row = i / 7;
        const float x = kPad + float(col) * cellW, y = gridTop + float(row) * kCellH;
        PaintDayCell(c, t, now, i, D2D1::RectF(x + 2, y + 2, x + cellW - 2, y + kCellH - 2));
    }
    c.EndGroup();
    c.Unclip();
}

void CalendarPanel::PaintMonthFooter(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    // The system's settings.
    const float w = card.right - card.left, fy = card.top + kMonthH + kWeekH + 6 * kCellH + 8;
    c.Line(kPad + 8, fy, w - kPad - 8, fy, t.divider);
    const std::wstring settingsLabel = Tr(L"Date & time settings");
    const float bw = kit::ButtonWidth(c, settingsLabel, std::nullopt, false, kit::Style::Plain), bh = design::kControlButtonHeight;
    const D2D1_RECT_F link = D2D1::RectF(kPad, fy + (kFooter - bh) / 2, kPad + bw, fy + (kFooter + bh) / 2);
    const kit::State s = states_.Of(c, L"settings", hover_ == L"settings", pressed_ == L"settings");
    kit::Button(c, t, link, settingsLabel, std::nullopt, kit::Style::Plain, s);
    hits_.push_back({link, L"settings"});
}

void CalendarPanel::PaintMonth(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    PaintMonthHeader(c, t, card, now);
    PaintMonthGrid(c, t, card, now);
    PaintMonthFooter(c, t, card);
}

void CalendarPanel::PaintCapsule(Canvas& c, const Theme& t, D2D1_RECT_F cap)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    const float h = cap.bottom - cap.top, edge = std::max(16.f, h / 2 - 4);
    wchar_t time[16];
    swprintf_s(time, L"%02d:%02d:%02d", now.wHour, now.wMinute, now.wSecond);
    float tw = c.TextWidth(time, design::kTypeTitle, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(time, D2D1::RectF(cap.left + edge, cap.top, cap.left + edge + tw + 4, cap.bottom), design::kTypeTitle, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    // The selected day (today unless another was picked).
    int wd = Weekday(selected_.wYear, selected_.wMonth, selected_.wDay);
    std::wstring date = CalendarCapsuleDate(selected_.wYear, selected_.wMonth, selected_.wDay, wd, now.wYear, LanguageIsEnglish());
    std::wstring lunar = lunar_.Line(selected_.wYear, selected_.wMonth, selected_.wDay);
    D2D1_RECT_F text = D2D1::RectF(cap.left + edge + tw + 16, cap.top, cap.right - edge, cap.bottom);
    if (lunar.empty()) {
        c.Text(date, text, design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_NORMAL, 2);
    } else {
        float mid = (cap.top + cap.bottom) / 2;
        c.Text(date, D2D1::RectF(text.left, mid - 19, text.right, mid + 1), design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_NORMAL, 2);
        c.Text(lunar, D2D1::RectF(text.left, mid, text.right, mid + 18), design::kTypeFootnote, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    }
}

std::wstring CalendarPanel::HitAt(POINT pt) const
{
    float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    for (const Hit& h : hits_)
        if (In(h.rect, x, y))
            return h.id;
    return {};
}

void CalendarPanel::Activate(const std::wstring& id)
{
    if (id == L"prev")
        ShowMonth(month_ == 1 ? year_ - 1 : year_, month_ == 1 ? 12 : month_ - 1, -1);
    else if (id == L"next")
        ShowMonth(month_ == 12 ? year_ + 1 : year_, month_ == 12 ? 1 : month_ + 1, 1);
    else if (id == L"today") {
        SYSTEMTIME now;
        GetLocalTime(&now);
        int dir = now.wYear * 12 + now.wMonth < year_ * 12 + month_ ? -1 : now.wYear * 12 + now.wMonth > year_ * 12 + month_ ? 1 : 0;
        selected_ = now;
        ShowMonth(now.wYear, now.wMonth, dir);
    } else if (id.starts_with(L"day:")) {
        size_t i = size_t(std::stoul(id.substr(4)));
        if (i >= days_.size())
            return;
        const Day& d = days_[i];
        selected_.wYear = WORD(d.y);
        selected_.wMonth = WORD(d.m);
        selected_.wDay = WORD(d.d);
        if (d.m != month_) // a day of the next or previous month: go there
            ShowMonth(d.y, d.m, d.y * 12 + d.m < year_ * 12 + month_ ? -1 : 1);
        surface_.Invalidate();
    } else if (id == L"settings") {
        Close();
        OpenUri(L"ms-settings:dateandtime");
    }
}

bool CalendarPanel::Message(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && surface_.Visible())
            Close();
        return false;
    case WM_TIMER:
        if (w == kTickTimer)
            surface_.Invalidate(); // the seconds
        return w == kTickTimer;
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
            tracking_ = TrackMouseEvent(&tme) != FALSE;
        }
        std::wstring h = HitAt(pt);
        if (h != hover_) {
            hover_ = h;
            surface_.Invalidate();
        }
        return true;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        hover_.clear();
        pressed_.clear();
        surface_.Invalidate();
        return true;
    case WM_LBUTTONDOWN:
        pressed_ = HitAt(pt);
        if (!pressed_.empty()) {
            float s = surface_.Scale();
            surface_.Ripple(float(pt.x) / s, float(pt.y) / s);
        }
        surface_.Invalidate();
        return true;
    case WM_LBUTTONUP: {
        std::wstring h = HitAt(pt);
        bool same = !h.empty() && h == pressed_;
        pressed_.clear();
        surface_.Invalidate();
        if (same)
            Activate(h);
        return true;
    }
    case WM_MOUSEWHEEL: {
        int notches = GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA;
        if (notches)
            Activate(notches > 0 ? L"prev" : L"next");
        return true;
    }
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) {
            Close();
            return true;
        }
        if (w == VK_LEFT || w == VK_PRIOR || w == VK_UP) {
            Activate(L"prev");
            return true;
        }
        if (w == VK_RIGHT || w == VK_NEXT || w == VK_DOWN) {
            Activate(L"next");
            return true;
        }
        if (w == VK_HOME) {
            Activate(L"today");
            return true;
        }
        return false;
    default: break;
    }
    (void)result;
    return false;
}

} // namespace atrium
