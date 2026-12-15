// The menu bar's weather page, a page of the control centre: as the weather widget says it (the
// temperature now and the sky, the next hours, the next days on the week's span), laid out and
// inked as the centre's other pages, its symbols in their colours.
#include "ui/control_center.h"
#include "design_tokens.h"

#include "localization.h"
#include "ui/control_layout.h"
#include "ui/widget_faces.h"

#include <algorithm>
#include <cmath>

namespace atrium {

namespace {

using control::kPad;
using control::kRowH;
using control::kW;

std::wstring Degrees(float t) { return std::to_wstring(int(std::lround(t))) + L"°"; }

} // namespace

void ControlCenter::PaintWeather(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const std::wstring city = weather_.city.empty() || private_ ? std::wstring(Tr(L"Weather")) : weather_.city;
    PaintHeader(c, t, card, city, false, L"");
    float y = card.top + kHeader;
    if (!weather_.ok) {
        const D2D1_RECT_F box = D2D1::RectF(0, y, kW, y + kRowH);
        if (weather_.error.empty())
            kit::ActivityLabel(c, t, box, Tr(L"Fetching weather…"), pageMs_);
        else
            kit::EmptyState(c, t, box, {std::nullopt, weather_.error});
        y += kRowH;
    } else {
        PaintWeatherNow(c, t, y);
        y += kNowH;
        if (!weather_.hours.empty()) {
            PaintWeatherHours(c, t, y);
            y += kSection + kHoursH;
        }
        if (!weather_.days.empty()) {
            PaintWeatherDays(c, t, y);
            y += kSection + float(std::min(int(weather_.days.size()), kDays)) * kDayH;
        }
    }
    c.Line(kPad + 4, y + 2, kW - kPad - 4, y + 2, t.divider);
    Link(c, t, L"weatherapp", Tr(L"Open Weather"), kPad - 4, kW - kPad + 4, y, 0);
}

// The temperature large and the sky in words on the left; its symbol and the day's high and low on the right.
void ControlCenter::PaintWeatherNow(Canvas& c, const Theme& t, float y)
{
    const Weather& w = weather_;
    c.Text(Degrees(w.temp), D2D1::RectF(kPad, y + 2, kW / 2 + 20, y + 56), design::kTypeHero, t.text);
    c.Text(WeatherCondition(w.code), D2D1::RectF(kPad + 2, y + 56, kW / 2 + 20, y + 76), design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    PaintWeatherIcon(c, w.code, w.day, kW - kPad - 28, y + 30, 40, 0, t.light);
    c.Text(TrFormat(L"H %s  L %s", Degrees(w.hi).c_str(), Degrees(w.lo).c_str()), D2D1::RectF(kW / 2 - 20, y + 56, kW - kPad, y + 76), design::kTypeFootnote,
           t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
}

void ControlCenter::PaintWeatherHours(Canvas& c, const Theme& t, float y)
{
    c.Line(kPad + 4, y + 2, kW - kPad - 4, y + 2, t.divider);
    kit::SectionHeader(c, t, D2D1::RectF(kPad, y + 8, kW - kPad, y + kSection), Tr(L"Hourly forecast"));
    y += kSection;
    const float colW = (kW - 2 * kPad) / 6;
    for (size_t i = 0; i < weather_.hours.size() && i < 6; ++i) {
        const WeatherHour& h = weather_.hours[i];
        const float x0 = kPad + colW * float(i), x1 = x0 + colW;
        c.Text(h.label, D2D1::RectF(x0 - 4, y + 2, x1 + 4, y + 18), design::kTypeFootnote, t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        PaintWeatherIcon(c, h.code, h.day, (x0 + x1) / 2, y + 35, 22, h.event, t.light);
        const std::wstring value = h.event ? std::wstring(h.event == 1 ? Tr(L"Sunrise") : Tr(L"Sunset")) : Degrees(h.temp);
        c.Text(value, D2D1::RectF(x0 - 4, y + 50, x1 + 4, y + 68), h.event ? design::kTypeFootnote : design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD,
               1);
    }
}

// A row a day: its low, its span on the week's scale (where it is now on today's), its high.
void ControlCenter::PaintWeatherDays(Canvas& c, const Theme& t, float y)
{
    c.Line(kPad + 4, y + 2, kW - kPad - 4, y + 2, t.divider);
    kit::SectionHeader(c, t, D2D1::RectF(kPad, y + 8, kW - kPad, y + kSection), Tr(L"Daily forecast"));
    y += kSection;
    const size_t n = std::min<size_t>(weather_.days.size(), kDays);
    float weekLo = 1e9f, weekHi = -1e9f;
    for (size_t i = 0; i < n; ++i)
        weekLo = std::min(weekLo, weather_.days[i].lo), weekHi = std::max(weekHi, weather_.days[i].hi);
    const float barL = kPad + 132, barR = kW - kPad - 40, span = std::max(1.f, weekHi - weekLo);
    for (size_t i = 0; i < n; ++i) {
        const WeatherDay& d = weather_.days[i];
        const float top = y + kDayH * float(i), cy = top + kDayH / 2;
        c.Text(d.label, D2D1::RectF(kPad, top, kPad + 56, top + kDayH), design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        PaintWeatherIcon(c, d.code, true, kPad + 72, cy, 20, 0, t.light);
        c.Text(Degrees(d.lo), D2D1::RectF(barL - 46, top, barL - 8, top + kDayH), design::kTypeBody, t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
        c.Fill(D2D1::RectF(barL, cy - 2.5f, barR, cy + 2.5f), 2.5f, t.track);
        const float x0 = barL + (barR - barL) * (d.lo - weekLo) / span, x1 = std::max(barL + (barR - barL) * (d.hi - weekLo) / span, x0 + 5);
        c.Gradient(D2D1::RectF(x0, cy - 2.5f, x1, cy + 2.5f), 2.5f, WeatherTempColor(d.lo), WeatherTempColor(d.hi), false);
        if (i == 0) {
            const float x = barL + (barR - barL) * (std::clamp(weather_.temp, d.lo, d.hi) - weekLo) / span;
            c.Circle(x, cy, 4.5f, t.light ? D2D1::ColorF(0x1C2333, 0.55f) : D2D1::ColorF(1, 1, 1, 1));
            c.Circle(x, cy, 3.2f, t.light ? D2D1::ColorF(1, 1, 1, 1) : D2D1::ColorF(0x1C2333, 0.9f));
        }
        c.Text(Degrees(d.hi), D2D1::RectF(barR + 6, top, kW - kPad, top + kDayH), design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    }
}

void ControlCenter::PaintNetwork(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    PaintHeader(c, t, card, Tr(L"Network"), false, L"");
    if (network_.linked) {
        const std::wstring speed = FormatNetworkLink(network_.linkMbps);
        const std::wstring meta = private_ ? speed : (speed.empty() ? network_.name : network_.name + L" · " + speed);
        if (!meta.empty()) {
            const float cy = card.top + kHeader / 2;
            c.Text(meta, D2D1::RectF(kPad + 86, cy - 10, kW - kPad - 4, cy + 10), design::kTypeFootnote, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
        }
    }
    float y = card.top + kHeader;
    if (!network_.linked) {
        kit::EmptyState(c, t, D2D1::RectF(0, y, kW, y + kNetEmptyH), {Icon::World, Tr(L"No network available")});
        y += kNetEmptyH;
    } else {
        const D2D1_COLOR_F track = t.track;
        const D2D1_COLOR_F downInk = kit::Alpha(kit::Argb(design::kColorAccent), 0.98f);
        const D2D1_COLOR_F upInk = kit::Alpha(kit::Argb(design::kColorOrange), 0.98f);
        PaintNetworkCardBody(c, network_, D2D1::RectF(kPad + 2, y + 8, kW - kPad - 2, y + 128), t.text, t.subtext, track, downInk, upInk);
        y += kNetBodyH;
    }
    c.Line(kPad + 4, y + 2, kW - kPad - 4, y + 2, t.divider);
    Link(c, t, L"netstatus", Tr(L"Network & Internet settings"), kPad - 4, kW - kPad + 4, y, 0);
}

} // namespace atrium
