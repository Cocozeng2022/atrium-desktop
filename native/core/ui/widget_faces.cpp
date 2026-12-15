#include "ui/widget_faces.h"
#include "design_tokens.h"
#include "ui/kit.h"
#include "ui/widget_faces_internal.h"

#include "localization.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>

namespace atrium {

namespace {

using Ink = WidgetInk;
using Pal = WidgetPal;

D2D1_COLOR_F Rgba(uint32_t rgb, float a) { return WidgetRgba(rgb, a); }
using kit::Alpha;

Pal GlassPal(const Theme& t)
{
    return {t.text,
            t.subtext,
            t.faint,
            t.card,
            Alpha(kit::PairColor(design::kColorRed, t.light), 0.98f),
            Alpha(kit::Argb(design::kColorOrange), 0.98f),
            Alpha(kit::Argb(design::kColorGreen), 0.98f),
            t.track,
            Alpha(kit::Argb(design::kColorAccent), 0.98f),
            Alpha(kit::Argb(design::kColorInk.dark), 0.98f),
            Rgba(0x000000, 0.42f),
            t.light ? Ink::Dark : Ink::Light};
}

// Dusk: white only, the accents too (macOS's dimmed widgets are monochrome); a disc's ink is dark.
Pal DuskPal()
{
    const D2D1_COLOR_F white = Alpha(kit::Argb(design::kColorInk.dark), design::kInkText.light);
    return {white,
            Alpha(white, 0.72f),
            Alpha(white, 0.50f),
            Alpha(white, 0.12f),
            white,
            white,
            white,
            Alpha(white, 0.22f),
            white,
            Alpha(kit::Argb(design::kSurfacePage.dark), 0.92f),
            Rgba(0x000000, 0.32f),
            Ink::Mono};
}

// Color, on a white face: dark ink and macOS's light-mode accents (DESIGN.md §16).
Pal PaperPal()
{
    const D2D1_COLOR_F base = kit::Argb(design::kSurfaceInk.light);
    return {Alpha(base, 0.94f),
            Alpha(base, 0.58f),
            Alpha(base, 0.36f),
            Alpha(base, 0.05f),
            Rgba(0xFF3B30, 1),
            Rgba(0xFF9500, 1),
            Rgba(0x34C759, 1),
            Alpha(base, 0.10f),
            Rgba(0x007AFF, 1),
            Alpha(kit::Argb(design::kColorInk.dark), 0.98f),
            kit::Argb(design::kSurfacePage.dark),
            Ink::Dark};
}

const wchar_t* const kWeekLong[] = {L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六", L"星期日"};
const wchar_t* const kWeekLongEn[] = {L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday", L"Sunday"};
const wchar_t* const kWeekShort[] = {L"一", L"二", L"三", L"四", L"五", L"六", L"日"};
const wchar_t* const kWeekShortEn[] = {L"M", L"T", L"W", L"T", L"F", L"S", L"S"};
const wchar_t* const kMonths[] = {L"一月", L"二月", L"三月", L"四月", L"五月", L"六月", L"七月", L"八月", L"九月", L"十月", L"十一月", L"十二月"};
const wchar_t* const kMonthsEn[] = {L"January", L"February", L"March",     L"April",   L"May",      L"June",
                                    L"July",    L"August",   L"September", L"October", L"November", L"December"};
const wchar_t* WeekLong(int wd) { return LanguageIsEnglish() ? Tr(kWeekLongEn[wd]) : kWeekLong[wd]; }
const wchar_t* WeekShort(int wd) { return LanguageIsEnglish() ? kWeekShortEn[wd] : kWeekShort[wd]; }
const wchar_t* MonthName(int m) { return LanguageIsEnglish() ? Tr(kMonthsEn[std::clamp(m, 1, 12) - 1]) : kMonths[std::clamp(m, 1, 12) - 1]; }

bool ZoneInfo(const wchar_t* key, DYNAMIC_TIME_ZONE_INFORMATION& out)
{
    static std::map<std::wstring, DYNAMIC_TIME_ZONE_INFORMATION> zones; // read once
    if (zones.empty()) {
        DYNAMIC_TIME_ZONE_INFORMATION d{};
        for (DWORD i = 0; EnumDynamicTimeZoneInformation(i, &d) == ERROR_SUCCESS; ++i)
            zones[d.TimeZoneKeyName] = d;
    }
    auto it = zones.find(key);
    if (it == zones.end())
        return false;
    out = it->second;
    return true;
}

int64_t Minutes(const SYSTEMTIME& t)
{
    FILETIME f{};
    SystemTimeToFileTime(&t, &f);
    return int64_t((ULARGE_INTEGER{f.dwLowDateTime, f.dwHighDateTime}.QuadPart) / 600000000ULL);
}

// The time in a city, and how far it is from here: "今天 +1小时" (half hours as "+5.5小时").
SYSTEMTIME CityTime(const std::wstring& name, const SYSTEMTIME& now, const SYSTEMTIME& utc, std::wstring& when)
{
    SYSTEMTIME ct = now;
    DYNAMIC_TIME_ZONE_INFORMATION z{};
    for (const WorldCity& city : WorldCities())
        if (name == city.name && ZoneInfo(city.zone, z))
            SystemTimeToTzSpecificLocalTimeEx(&z, &utc, &ct);
    const int64_t minutes = Minutes(ct) - Minutes(now);
    // Minutes() floors the seconds: a quarter-hour zone may come out a minute short.
    const int64_t quarters = (minutes + (minutes >= 0 ? 7 : -7)) / 15;
    int dayDiff = int((Minutes(ct) / 1440) - (Minutes(now) / 1440));
    std::wstring hours = std::to_wstring(quarters / 4);
    if (quarters % 4) {
        wchar_t b[16];
        swprintf_s(b, L"%g", double(quarters) / 4);
        hours = b;
    }
    std::wstring offset = (quarters >= 0 ? L"+" : L"") + hours;
    when = dayDiff > 0 ? TrFormat(L"Tomorrow %s h", offset.c_str()) :
           dayDiff < 0 ? TrFormat(L"Yesterday %s h", offset.c_str()) :
                         TrFormat(L"Today %s h", offset.c_str());
    return ct;
}

} // namespace

bool ResolveWidgetTimeZone(const std::wstring& zoneKey, SYSTEMTIME& out)
{
    if (zoneKey.empty())
        return false;
    DYNAMIC_TIME_ZONE_INFORMATION z{};
    if (!ZoneInfo(zoneKey.c_str(), z))
        return false;
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    return SystemTimeToTzSpecificLocalTimeEx(&z, &utc, &out) != FALSE;
}

SYSTEMTIME ApplyUtcOffsetSeconds(const SYSTEMTIME& utc, int offsetSeconds)
{
    FILETIME ft{};
    if (!SystemTimeToFileTime(&utc, &ft))
        return utc;
    ULARGE_INTEGER ui{ft.dwLowDateTime, ft.dwHighDateTime};
    const int64_t delta = int64_t(offsetSeconds) * 10000000LL;
    if (delta < 0 && uint64_t(-delta) > ui.QuadPart)
        return utc;
    ui.QuadPart = delta >= 0 ? ui.QuadPart + uint64_t(delta) : ui.QuadPart - uint64_t(-delta);
    ft.dwLowDateTime = ui.LowPart;
    ft.dwHighDateTime = ui.HighPart;
    SYSTEMTIME out{};
    return FileTimeToSystemTime(&ft, &out) ? out : utc;
}

const std::vector<WorldCity>& WorldCities()
{
    static const std::vector<WorldCity> kCities = {
        {L"Beijing", L"China Standard Time"},        {L"Shanghai", L"China Standard Time"},
        {L"Hong Kong", L"China Standard Time"},      {L"Taipei", L"Taipei Standard Time"},
        {L"Tokyo", L"Tokyo Standard Time"},          {L"Seoul", L"Korea Standard Time"},
        {L"Singapore", L"Singapore Standard Time"},  {L"Bangkok", L"SE Asia Standard Time"},
        {L"New Delhi", L"India Standard Time"},      {L"Dubai", L"Arabian Standard Time"},
        {L"Moscow", L"Russian Standard Time"},       {L"Istanbul", L"Turkey Standard Time"},
        {L"Cairo", L"Egypt Standard Time"},          {L"Johannesburg", L"South Africa Standard Time"},
        {L"Berlin", L"W. Europe Standard Time"},     {L"Paris", L"Romance Standard Time"},
        {L"London", L"GMT Standard Time"},           {L"São Paulo", L"E. South America Standard Time"},
        {L"New York", L"Eastern Standard Time"},     {L"Toronto", L"Eastern Standard Time"},
        {L"Chicago", L"Central Standard Time"},      {L"Denver", L"Mountain Standard Time"},
        {L"Los Angeles", L"Pacific Standard Time"},  {L"Vancouver", L"Pacific Standard Time"},
        {L"Anchorage", L"Alaskan Standard Time"},    {L"Honolulu", L"Hawaiian Standard Time"},
        {L"Sydney", L"AUS Eastern Standard Time"},   {L"Melbourne", L"AUS Eastern Standard Time"},
        {L"Auckland", L"New Zealand Standard Time"},
    };
    return kCities;
}

bool HasWorldClocks(WidgetKind kind, WidgetSize size) { return size != WidgetSize::Small && (kind == WidgetKind::Clock || kind == WidgetKind::Digital); }

std::vector<std::wstring> WidgetCities(WidgetKind kind, const std::vector<std::wstring>& chosen)
{
    // macOS's medium Clock shows four cities; the digital one lists three beside the local time.
    using V = std::vector<std::wstring>;
    V cities = kind == WidgetKind::Digital ? V{L"Tokyo", L"London", L"New York"} : V{L"Beijing", L"Tokyo", L"London", L"New York"};
    for (size_t i = 0; i < cities.size() && i < chosen.size(); ++i)
        if (std::wstring c = CanonicalCity(chosen[i]); std::any_of(WorldCities().begin(), WorldCities().end(), [&](const WorldCity& w) { return c == w.name; }))
            cities[i] = std::move(c);
    return cities;
}

namespace {

std::wstring HourMinute(const SYSTEMTIME& t)
{
    wchar_t b[16];
    swprintf_s(b, L"%d:%02d", t.wHour, t.wMinute);
    return b;
}

// An analogue face: hands as on macOS (a thin neck, then the blade), the
// second hand in orange over the others. numbers: 1-12 inside the rim, else ticks.
void ClockFace(Canvas& c, float cx, float cy, float rad, const SYSTEMTIME& t, const Pal& p, D2D1_COLOR_F face, D2D1_COLOR_F ink, bool numbers,
               const std::wstring& label, D2D1_COLOR_F labelInk)
{
    constexpr float kDeg = std::numbers::pi_v<float> / 180.f;
    c.Circle(cx, cy, rad, face);
    for (int h = 1; h <= 12; ++h) {
        float a = (float(h) * 30.f - 90.f) * kDeg;
        if (numbers) {
            float r = rad * 0.78f, fs = rad * 0.21f;
            std::wstring n = std::to_wstring(h);
            c.Text(n, D2D1::RectF(cx + r * std::cos(a) - fs, cy + r * std::sin(a) - fs * 0.72f, cx + r * std::cos(a) + fs, cy + r * std::sin(a) + fs * 0.72f),
                   fs, ink, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        } else {
            float r0 = rad * 0.80f, r1 = rad * 0.92f;
            c.Capsule(cx + r0 * std::cos(a), cy + r0 * std::sin(a), cx + r1 * std::cos(a), cy + r1 * std::sin(a), Alpha(ink, h % 3 ? 0.45f : 0.9f),
                      std::max(1.f, rad * 0.045f));
        }
    }
    if (!label.empty())
        c.Text(label, D2D1::RectF(cx - rad, cy + rad * 0.26f, cx + rad, cy + rad * 0.26f + rad * 0.2f), rad * 0.15f, labelInk, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    float sec = float(t.wSecond), min = float(t.wMinute) + sec / 60.f, hour = float(t.wHour % 12) + min / 60.f;
    auto hand = [&](float angle, float length, float width) {
        float a = (angle - 90.f) * kDeg, neck = rad * 0.16f;
        float dx = std::cos(a), dy = std::sin(a);
        c.Capsule(cx, cy, cx + dx * neck, cy + dy * neck, ink, std::max(1.2f, width * 0.36f));
        c.Capsule(cx + dx * neck, cy + dy * neck, cx + dx * length, cy + dy * length, ink, width);
    };
    hand(hour * 30.f, rad * 0.52f, std::max(2.5f, rad * 0.075f));
    hand(min * 6.f, rad * 0.80f, std::max(2.5f, rad * 0.075f));
    c.Circle(cx, cy, std::max(2.2f, rad * 0.055f), ink);
    float a = (sec * 6.f - 90.f) * kDeg;
    c.Capsule(cx - std::cos(a) * rad * 0.18f, cy - std::sin(a) * rad * 0.18f, cx + std::cos(a) * rad * 0.86f, cy + std::sin(a) * rad * 0.86f, p.orange,
              std::max(1.f, rad * 0.02f));
    c.Circle(cx, cy, std::max(1.8f, rad * 0.04f), p.orange);
    c.Circle(cx, cy, std::max(0.8f, rad * 0.016f), face);
}

constexpr float kPad = design::kWidgetPad;

void PaintClock(Canvas& c, WidgetSize size, const WidgetContent& content, const WidgetWorld& w, const Pal& p, float fw, float fh)
{
    if (size == WidgetSize::Small) {
        ClockFace(c, fw / 2, fh / 2, fh / 2 - 9, w.now, p, p.face, p.text, true, w.city.empty() ? std::wstring{} : Tr(w.city.c_str()), p.sub);
        return;
    }
    // The world clock: four faces, dark where it is night.
    const float colW = (fw - 2 * kPad) / 4, rad = 31;
    const std::vector<std::wstring> cities = WidgetCities(WidgetKind::Clock, content.cities);
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    for (int i = 0; i < 4; ++i) {
        std::wstring when;
        SYSTEMTIME ct = CityTime(cities[size_t(i)], w.now, utc, when);
        bool night = ct.wHour < 6 || ct.wHour >= 18;
        float cx = kPad + colW * (float(i) + 0.5f), cy = (fh - 2 * rad - 42) / 2 + rad - 2;
        D2D1_COLOR_F face = night ? p.nightFace : p.face, ink = night ? Rgba(0xFFFFFF, 0.96f) : p.text;
        ClockFace(c, cx, cy, rad, ct, p, face, ink, false, {}, ink);
        c.Text(Tr(cities[size_t(i)].c_str()), D2D1::RectF(cx - colW / 2, cy + rad + 8, cx + colW / 2, cy + rad + 26), design::kTypeBody, p.text,
               DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        c.Text(when, D2D1::RectF(cx - colW / 2, cy + rad + 26, cx + colW / 2, cy + rad + 42), design::kTypeCaption, p.sub, DWRITE_FONT_WEIGHT_NORMAL, 1);
    }
}

// Digits instead of hands: the time large, the day under it; the medium one
// lists three more cities on the right.
void PaintDigital(Canvas& c, WidgetSize size, const WidgetContent& content, const WidgetWorld& w, const Pal& p, float fw, float fh)
{
    const int wd = Weekday(w.now.wYear, w.now.wMonth, w.now.wDay);
    const float leftW = size == WidgetSize::Small ? fw - 2 * kPad : 150;
    c.Text(Tr(w.city.empty() ? L"Local" : w.city.c_str()), D2D1::RectF(kPad + 2, kPad, kPad + leftW, kPad + 18), design::kTypeBody, p.sub,
           DWRITE_FONT_WEIGHT_SEMI_BOLD);
    // Keep one size all day. Leave one DIP for glyph placement / rounding:
    // tabular figures can still differ slightly at the exact trimming boundary.
    const float fit = c.TextWidth(L"00:00", design::kTypeHero, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const float timeW = leftW - 1;
    const float timeSize = fit > timeW ? design::kTypeHero * timeW / fit : design::kTypeHero;
    c.Text(HourMinute(w.now), D2D1::RectF(kPad, kPad + 22, kPad + leftW, kPad + 84), timeSize, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    c.Text(WeekLong(wd), D2D1::RectF(kPad + 2, fh - kPad - 40, kPad + leftW, fh - kPad - 20), design::kTypeBody, p.blue, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const std::wstring dateText = LanguageIsEnglish() ? std::wstring(kMonthsEn[std::clamp(int(w.now.wMonth), 1, 12) - 1]) + L" " + std::to_wstring(w.now.wDay) :
                                                        std::to_wstring(w.now.wMonth) + L"月" + std::to_wstring(w.now.wDay) + L"日";
    c.Text(dateText, D2D1::RectF(kPad + 2, fh - kPad - 20, kPad + leftW, fh - kPad), design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_NORMAL);
    if (size == WidgetSize::Small)
        return;
    const float x0 = kPad + leftW + 8, rowH = (fh - 2 * kPad) / 3;
    const std::vector<std::wstring> cities = WidgetCities(WidgetKind::Digital, content.cities);
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    for (int i = 0; i < 3; ++i) {
        std::wstring when;
        SYSTEMTIME ct = CityTime(cities[size_t(i)], w.now, utc, when);
        float y = kPad + rowH * float(i);
        if (i > 0)
            c.Line(x0, y, fw - kPad, y, WidgetTheme(p).divider);
        c.Text(Tr(cities[size_t(i)].c_str()), D2D1::RectF(x0, y + 4, fw - kPad - 70, y + rowH / 2 + 2), design::kTypeBody, p.text,
               DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(when, D2D1::RectF(x0, y + rowH / 2, fw - kPad - 70, y + rowH - 4), design::kTypeCaption, p.sub);
        c.Text(HourMinute(ct), D2D1::RectF(fw - kPad - 80, y, fw - kPad, y + rowH), design::kTypeTitle, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    }
}

int FirstWeekday()
{
    DWORD fd = 0;
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&fd), 2))
        return int(fd % 7);
    return 0;
}

std::wstring CalendarLargeHead(const WidgetWorld& w, const SYSTEMTIME& now)
{
    std::wstring lunarToday = w.lunar ? w.lunar->MonthDay(now.wYear, now.wMonth, now.wDay) : std::wstring();
    if (LanguageIsEnglish())
        return std::to_wstring(now.wYear) + (lunarToday.empty() ? std::wstring() : L" · " + lunarToday);
    return std::to_wstring(now.wYear) + L"年" + (lunarToday.empty() ? std::wstring() : L" · 农历" + lunarToday);
}

void PaintCalendarLargeCell(Canvas& c, const WidgetWorld& w, const Pal& p, int first, int lead, int d, float gx, float y, float cw, float rh)
{
    const SYSTEMTIME& now = w.now;
    const int cell = lead + d - 1, row = cell / 7;
    const float x0 = gx + float(cell % 7) * cw, y0 = y + float(row) * rh, cx = x0 + cw / 2;
    const bool today = d == now.wDay, weekend = (first + cell % 7) % 7 >= 5;
    if (today)
        c.Fill(D2D1::RectF(cx - 18, y0 + 1, cx + 18, y0 + rh - 1), design::kRadiusS, p.blue);
    const D2D1_COLOR_F ink = today ? p.onAccent : weekend ? p.sub : p.text;
    c.Text(std::to_wstring(d), D2D1::RectF(x0, y0, x0 + cw, y0 + rh * 0.56f), design::kTypeBody, ink,
           today ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    bool festival = false;
    const std::wstring label = w.lunar ? w.lunar->DayLabel(now.wYear, now.wMonth, WORD(d), &festival) : std::wstring();
    const D2D1_COLOR_F lunarInk = today ? kit::AccentSubtext(WidgetTheme(p)) : festival ? p.blue : p.sub;
    c.Text(label, D2D1::RectF(x0, y0 + rh * 0.48f, x0 + cw, y0 + rh - 5), design::kTypeCaption, lunarInk, DWRITE_FONT_WEIGHT_NORMAL, 1);
}

void PaintCalendarLarge(Canvas& c, const WidgetWorld& w, const Pal& p, int first, int lead, int days, float fw, float fh)
{
    const SYSTEMTIME& now = w.now;
    c.Text(MonthName(now.wMonth), D2D1::RectF(kPad + 4, kPad, fw / 2, kPad + 22), design::kTypeHeadline, p.blue, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(CalendarLargeHead(w, now), D2D1::RectF(fw / 2 - 40, kPad, fw - kPad - 4, kPad + 22), design::kTypeFootnote, p.sub, DWRITE_FONT_WEIGHT_NORMAL, 2);
    const float gx = kPad, gw = fw - 2 * kPad, cw = gw / 7;
    float y = kPad + 28;
    for (int i = 0; i < 7; ++i)
        c.Text(WeekShort((first + i) % 7), D2D1::RectF(gx + float(i) * cw, y, gx + float(i + 1) * cw, y + 16), design::kTypeCaption, p.sub,
               DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    y += 20;
    const int rows = (lead + days + 6) / 7;
    const float rh = (fh - kPad - y) / float(std::max(rows, 5));
    for (int d = 1; d <= days; ++d)
        PaintCalendarLargeCell(c, w, p, first, lead, d, gx, y, cw, rh);
}

void PaintCalendarLeft(Canvas& c, const WidgetWorld& w, const Pal& p, float leftW, float fh)
{
    const SYSTEMTIME& now = w.now;
    const int wd = Weekday(now.wYear, now.wMonth, now.wDay);
    c.Text(WeekLong(wd), D2D1::RectF(kPad + 2, kPad, kPad + leftW, kPad + 20), design::kTypeBody, p.blue, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(std::to_wstring(now.wDay), D2D1::RectF(kPad, kPad + 16, kPad + leftW, kPad + 80), design::kTypeHero, p.text, DWRITE_FONT_WEIGHT_NORMAL);
    bool festival = false;
    const std::wstring label = w.lunar ? w.lunar->DayLabel(now.wYear, now.wMonth, now.wDay, &festival) : std::wstring();
    const std::wstring lunar = w.lunar ? w.lunar->MonthDay(now.wYear, now.wMonth, now.wDay) : std::wstring();
    const std::wstring lunarLine = LanguageIsEnglish() ? lunar : (lunar.empty() ? std::wstring() : L"农历" + lunar);
    c.Text(lunar.empty() ? std::wstring(MonthName(now.wMonth)) : lunarLine, D2D1::RectF(kPad + 2, fh - kPad - 40, kPad + leftW, fh - kPad - 20),
           design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const std::wstring yearMonth =
        LanguageIsEnglish() ? std::to_wstring(now.wYear) + L" " + MonthName(now.wMonth) : std::to_wstring(now.wYear) + L"年" + MonthName(now.wMonth);
    c.Text(festival ? label : yearMonth, D2D1::RectF(kPad + 2, fh - kPad - 20, kPad + leftW, fh - kPad), design::kTypeFootnote, festival ? p.blue : p.sub,
           DWRITE_FONT_WEIGHT_NORMAL);
}

void PaintCalendarCompactMonth(Canvas& c, const SYSTEMTIME& now, const Pal& p, int first, int lead, int days, float gx, float gw, float fh)
{
    // The month: weekday initials, the days, today in a red disc.
    const float cw = gw / 7;
    c.Text(MonthName(now.wMonth), D2D1::RectF(gx + 4, kPad - 1, gx + gw, kPad + 17), design::kTypeBody, p.blue, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    float y = kPad + 20;
    for (int i = 0; i < 7; ++i)
        c.Text(WeekShort((first + i) % 7), D2D1::RectF(gx + float(i) * cw, y, gx + float(i + 1) * cw, y + 14), design::kTypeCaption, p.sub,
               DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    y += 16;
    const int rows = (lead + days + 6) / 7;
    const float rh = std::min(17.f, (fh - kPad - y) / float(rows));
    for (int d = 1; d <= days; ++d) {
        const int cell = lead + d - 1, row = cell / 7;
        const float x0 = gx + float(cell % 7) * cw, y0 = y + float(row) * rh, cx = x0 + cw / 2, cy = y0 + rh / 2;
        const bool today = d == now.wDay;
        if (today)
            c.Circle(cx, cy, rh / 2 + 0.5f, p.blue);
        const bool weekend = (first + cell % 7) % 7 >= 5;
        const D2D1_COLOR_F ink = today ? p.onAccent : weekend ? p.sub : p.text;
        // MiSans centres its figures in the line box (ascent 1.044, descent 0.282, figures 0.76
        // high): the box centred on the disc centres the digits.
        c.Text(std::to_wstring(d), D2D1::RectF(x0, cy - rh / 2, x0 + cw, cy + rh / 2), design::kTypeCaption, ink,
               today ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    }
}

// The day: the weekday in red, the date large, the lunar date (a festival in
// red); the medium one adds the month, the large one is the month with the
// lunar day under every date.
void PaintCalendarFace(Canvas& c, WidgetSize size, const WidgetWorld& w, const Pal& p, float fw, float fh)
{
    const SYSTEMTIME& now = w.now;
    const int first = FirstWeekday();
    const int lead = (Weekday(now.wYear, now.wMonth, 1) - first + 7) % 7, days = DaysIn(now.wYear, now.wMonth);
    if (size == WidgetSize::Large) {
        PaintCalendarLarge(c, w, p, first, lead, days, fw, fh);
        return;
    }
    const float leftW = size == WidgetSize::Small ? fw - 2 * kPad : 126;
    PaintCalendarLeft(c, w, p, leftW, fh);
    if (size == WidgetSize::Small)
        return;
    const float gx = kPad + leftW + 6, gw = fw - kPad - gx;
    PaintCalendarCompactMonth(c, now, p, first, lead, days, gx, gw, fh);
}

// Batteries: a ring round the computer, the level under it.
void PaintBattery(Canvas& c, const WidgetWorld& w, const Pal& p, float fw, float fh)
{
    const Theme t = WidgetTheme(p);
    const float cx = fw / 2, cy = fh / 2 - 12, rad = 44;
    if (w.status.battery) {
        int pct = std::clamp(w.status.batteryPercent, 0, 100);
        D2D1_COLOR_F level = pct <= 20 && !w.status.charging ? p.red : p.green;
        kit::Ring(c, t, D2D1::Point2F(cx, cy), rad, float(pct) / 100.f, level);
        c.Icon(Icon::DeviceLaptop, D2D1::RectF(cx - 22, cy - 22, cx + 22, cy + 22), kIconLg, p.text);
        // The level, with a bolt before it while charging.
        std::wstring n = std::to_wstring(pct) + L"%";
        float tw = c.TextWidth(n, design::kTypeTitle, DWRITE_FONT_WEIGHT_SEMI_BOLD), bolt = w.status.charging ? 16.f : 0.f, x0 = (fw - tw - bolt) / 2;
        if (w.status.charging)
            c.Icon(Icon::Bolt, D2D1::RectF(x0 - 2, cy + rad + 10, x0 + bolt, cy + rad + 36), kIconSm, level);
        c.Text(n, D2D1::RectF(x0 + bolt, cy + rad + 10, x0 + bolt + tw + 4, cy + rad + 36), design::kTypeTitle, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    } else {
        kit::Ring(c, t, D2D1::Point2F(cx, cy), rad, 1.f, p.green);
        c.Battery(
            D2D1::RectF(cx - design::kIconWideWidth / 2, cy - design::kIconWideHeight / 2, cx + design::kIconWideWidth / 2, cy + design::kIconWideHeight / 2),
            100, true, p.text);
        c.Text(Tr(L"Plugged in"), D2D1::RectF(0, cy + rad + 12, fw, cy + rad + 34), design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    }
}

// The processor, the memory and the system disk: bars (small) or rings
// (medium), green, orange from 70 %, red from 90 %.
void PaintSystem(Canvas& c, WidgetSize size, const WidgetWorld& w, const Pal& p, float fw, float fh)
{
    struct Gauge {
        const wchar_t* name;
        float value;
        std::wstring detail;
    };
    wchar_t mem[32];
    swprintf_s(mem, L"%.1f / %.0f GB", w.memoryGb, w.memoryTotalGb);
    const std::wstring disk = TrFormat(L"%.0f GB free", w.diskFreeGb);
    const Gauge gauges[] = {{L"CPU", w.cpu, Tr(L"CPU")}, {Tr(L"Memory"), w.memory, mem}, {Tr(L"Disk"), w.disk, disk}};
    auto colour = [&](float v) { return v >= 0.9f ? p.red : v >= 0.7f ? p.orange : p.green; };
    auto pct = [](float v) { return std::to_wstring(int(std::lround(std::clamp(v, 0.f, 1.f) * 100))) + L"%"; };
    if (size == WidgetSize::Small) {
        c.Text(Tr(L"System"), D2D1::RectF(kPad + 2, kPad - 2, fw - kPad, kPad + 16), design::kTypeBody, p.sub, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const float rowH = (fh - 2 * kPad - 18) / 3;
        for (int i = 0; i < 3; ++i) {
            float y = kPad + 18 + rowH * float(i);
            c.Text(gauges[i].name, D2D1::RectF(kPad + 2, y + 2, fw / 2, y + 22), design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            c.Text(pct(gauges[i].value), D2D1::RectF(fw / 2, y + 2, fw - kPad - 2, y + 22), design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
            D2D1_RECT_F track = D2D1::RectF(kPad + 2, y + 26, fw - kPad - 2, y + 32);
            c.Fill(track, 3, p.track);
            float v = std::clamp(gauges[i].value, 0.f, 1.f);
            if (v > 0.01f)
                c.Fill(D2D1::RectF(track.left, track.top, track.left + std::max(6.f, (track.right - track.left) * v), track.bottom), 3, colour(v));
        }
        return;
    }
    const Theme t = WidgetTheme(p);
    const float colW = (fw - 2 * kPad) / 3, rad = 34, cy = kPad + 6 + rad;
    for (int i = 0; i < 3; ++i) {
        float cx = kPad + colW * (float(i) + 0.5f), v = std::clamp(gauges[i].value, 0.f, 1.f);
        kit::Ring(c, t, D2D1::Point2F(cx, cy), rad, v, colour(v));
        c.Text(pct(v), D2D1::RectF(cx - rad, cy - 12, cx + rad, cy + 12), design::kTypeHeadline, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        c.Text(gauges[i].name, D2D1::RectF(cx - colW / 2, cy + rad + 8, cx + colW / 2, cy + rad + 26), design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD,
               1);
        c.Text(gauges[i].detail, D2D1::RectF(cx - colW / 2, cy + rad + 26, cx + colW / 2, cy + rad + 42), design::kTypeCaption, p.sub,
               DWRITE_FONT_WEIGHT_NORMAL, 1);
    }
}

// Bluetooth devices' batteries (macOS's Batteries widget): small, four rings, each the device's
// symbol over its level; medium, four rows of symbol, name, bar and level. Red at 20 % or less.
Icon BluetoothIcon(BluetoothKind k)
{
    switch (k) {
    case BluetoothKind::Headset: return Icon::Headphones;
    case BluetoothKind::Gamepad: return Icon::DeviceGamepad2;
    case BluetoothKind::Keyboard: return Icon::Keyboard;
    case BluetoothKind::Mouse: return Icon::Mouse;
    case BluetoothKind::Pen: return Icon::Pencil;
    case BluetoothKind::Phone: return Icon::DeviceMobile;
    default: return Icon::Bluetooth;
    }
}

void PaintBluetooth(Canvas& c, WidgetSize size, const WidgetWorld& w, const Pal& p, float fw, float fh)
{
    const Theme t = WidgetTheme(p);
    const auto& devices = w.bluetooth;
    const size_t n = std::min<size_t>(devices.size(), 4);
    auto colour = [&](int pct) { return pct <= 20 ? p.red : p.green; };
    if (w.bluetoothRead && n == 0) {
        kit::EmptyState(c, t, D2D1::RectF(0, 0, fw, fh), {Icon::Bluetooth, Tr(L"No connected devices")});
        return;
    }
    if (size == WidgetSize::Small) {
        const float cw = (fw - 2 * kPad) / 2, ch = (fh - 2 * kPad) / 2, rad = 21;
        for (size_t i = 0; i < 4; ++i) {
            const size_t row = i / 2;
            const float cx = kPad + cw * (float(i % 2) + 0.5f), cy = kPad + ch * float(row) + 26;
            if (i >= n) {
                kit::Ring(c, t, D2D1::Point2F(cx, cy), rad, 0.f, t.track);
                continue;
            }
            const int pct = std::clamp(devices[i].percent, 0, 100);
            kit::Ring(c, t, D2D1::Point2F(cx, cy), rad, float(pct) / 100.f, colour(pct));
            c.Icon(BluetoothIcon(devices[i].kind), D2D1::RectF(cx - rad, cy - rad, cx + rad, cy + rad), kIconSm, p.text);
            c.Text(std::to_wstring(pct) + L"%", D2D1::RectF(cx - cw / 2, cy + rad + 4, cx + cw / 2, cy + rad + 20), design::kTypeFootnote, p.text,
                   DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        }
        return;
    }
    const float rowH = (fh - 2 * kPad) / 4;
    for (size_t i = 0; i < n; ++i) {
        const float y = kPad + rowH * float(i), mid = y + rowH / 2;
        const int pct = std::clamp(devices[i].percent, 0, 100);
        c.Icon(BluetoothIcon(devices[i].kind), D2D1::RectF(kPad, mid - 12, kPad + 26, mid + 12), kIconSm, p.text);
        c.Text(devices[i].name, D2D1::RectF(kPad + 34, mid - 10, fw - kPad - 112, mid + 10), design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        const D2D1_RECT_F track = D2D1::RectF(fw - kPad - 106, mid - 3, fw - kPad - 50, mid + 3);
        c.Fill(track, 3, p.track);
        if (pct > 0)
            c.Fill(D2D1::RectF(track.left, track.top, track.left + std::max(6.f, (track.right - track.left) * float(pct) / 100.f), track.bottom), 3,
                   colour(pct));
        c.Text(std::to_wstring(pct) + L"%", D2D1::RectF(fw - kPad - 46, mid - 10, fw - kPad, mid + 10), design::kTypeBody, p.text, DWRITE_FONT_WEIGHT_SEMI_BOLD,
               2);
    }
}

// A rate as a person reads it: "12.4" beside "MB/s". MiSans' figures are tabular, so the digits
// keep their width and the unit does not jump about from second to second.
void RateParts(double bps, std::wstring& value, std::wstring& unit)
{
    wchar_t b[24] = {};
    const double v = std::max(0.0, bps);
    if (v < 1024.0) {
        swprintf_s(b, L"%d", int(std::lround(v)));
        unit = L"B/s";
    } else if (v < 1024.0 * 1024.0) {
        swprintf_s(b, L"%.1f", v / 1024.0);
        unit = L"KB/s";
    } else if (v < 1024.0 * 1024.0 * 1024.0) {
        swprintf_s(b, L"%.1f", v / (1024.0 * 1024.0));
        unit = L"MB/s";
    } else {
        swprintf_s(b, L"%.1f", v / (1024.0 * 1024.0 * 1024.0));
        unit = L"GB/s";
    }
    value = b;
}

// A count of bytes: "1.24 GB", "86.0 MB", "512 KB".
std::wstring BytesText(double bytes)
{
    wchar_t b[32] = {};
    if (bytes < 1024.0)
        swprintf_s(b, L"%d B", int(std::lround(bytes)));
    else if (bytes < 1024.0 * 1024.0)
        swprintf_s(b, L"%.0f KB", bytes / 1024.0);
    else if (bytes < 1024.0 * 1024.0 * 1024.0)
        swprintf_s(b, L"%.1f MB", bytes / (1024.0 * 1024.0));
    else
        swprintf_s(b, L"%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
    return b;
}

// The speed the link negotiated: "1.0 Gbps", "866 Mbps"; nothing where Windows does not say (a VPN).
std::wstring LinkText(double mbps)
{
    if (mbps <= 0)
        return {};
    wchar_t b[24] = {};
    if (mbps >= 1000.0)
        swprintf_s(b, L"%.1f Gbps", mbps / 1000.0);
    else
        swprintf_s(b, L"%.0f Mbps", mbps);
    return b;
}

// The top of the graph: the fastest second of the window, rounded up to 1, 2 or 5 times a power of
// ten. An idle link keeps a floor, so its few hundred bytes do not fill the chart.
float GraphTop(const std::vector<NetworkRate>& h)
{
    float peak = 0;
    for (const NetworkRate& r : h)
        peak = std::max({peak, r.down, r.up});
    if (peak <= 16384.f)
        return 16384.f;
    const float e = std::pow(10.f, std::floor(std::log10(peak)));
    const float m = peak / e;
    return (m <= 1.f ? 1.f : m <= 2.f ? 2.f : m <= 5.f ? 5.f : 10.f) * e;
}

// One series of the graph: a line of capsules with the newest second on the right edge, so the
// minute fills in from the right instead of two points stretching across the whole width.
void GraphLine(Canvas& c, const std::vector<NetworkRate>& h, bool out, float l, float t, float r, float b, float top, D2D1_COLOR_F ink)
{
    const size_t n = h.size();
    if (n < 2)
        return;
    auto y = [&](const NetworkRate& s) { return b - (b - t) * std::min(std::max(out ? s.up : s.down, 0.f), top) / top; };
    const float step = (r - l) / float(kNetworkPoints - 1), x0 = r - step * float(n - 1);
    for (size_t i = 1; i < n; ++i)
        c.Capsule(x0 + step * float(i - 1), y(h[i - 1]), x0 + step * float(i), y(h[i]), ink, 1.6f);
    c.Circle(r, y(h[n - 1]), 1.8f, ink);
}

// A rate: its arrow (down for what comes in), then the value at `font` with the unit on the same baseline.
// MiSans' line box is 1.326 em and its baseline 1.044 em down, so the unit is centred that much lower.
void PaintRateLine(Canvas& c, D2D1_COLOR_F textInk, D2D1_COLOR_F subInk, float left, float right, float top, float bottom, double bps, bool out, float font,
                   float unitSize, D2D1_COLOR_F seriesInk)
{
    std::wstring value, unit;
    RateParts(bps, value, unit);
    const float aw = Canvas::ArrowWidth(font);
    c.Arrow(left + aw / 2, (top + bottom) / 2, font, !out, seriesInk);
    const float x = left + aw + design::kSpaceXs;
    c.Text(value, D2D1::RectF(x, top, right, bottom), font, textInk, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const float tw = c.TextWidth(value, font, DWRITE_FONT_WEIGHT_SEMI_BOLD), shift = 0.381f * (font - unitSize);
    c.Text(unit, D2D1::RectF(x + tw + 4, top + shift, x + tw + 4 + unitSize * 5, bottom + shift), unitSize, subInk, DWRITE_FONT_WEIGHT_SEMI_BOLD);
}

// The link's traffic: what comes in and what goes out, each with its arrow, the last minute of both
// under them, and the adapter with the speed it negotiated. The medium one adds this session's totals.
void PaintNetworkFace(Canvas& c, WidgetSize size, const WidgetWorld& w, const Pal& p, float fw, float fh)
{
    const NetworkMonitor* n = w.network;
    const bool compact = size == WidgetSize::Small; // not `small`: rpcndr.h defines that as char
    const float pad = compact ? kPad : 16;
    // Dusk is monochrome, the accents too: the two series then differ by weight, not by hue.
    const bool mono = p.icon == Ink::Mono;
    const D2D1_COLOR_F down = mono ? Alpha(p.text, 0.95f) : p.blue;
    const D2D1_COLOR_F up = mono ? Alpha(p.text, 0.5f) : p.orange;
    c.Text(Tr(L"Network"), D2D1::RectF(pad + 1, pad - 2, fw - pad - 40, pad + 16), compact ? design::kTypeFootnote : design::kTypeBody, p.sub,
           DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (!n || !n->Linked()) {
        kit::EmptyState(c, WidgetTheme(p), D2D1::RectF(0, 20, fw, fh), {Icon::World, Tr(L"No network available")});
        return;
    }
    if (!compact) {
        const std::wstring speed = LinkText(n->LinkMbps());
        c.Text(speed.empty() ? n->Name() : n->Name() + L" · " + speed, D2D1::RectF(fw / 2 - 60, pad - 1, fw - pad - 1, pad + 16), design::kTypeCaption, p.sub,
               DWRITE_FONT_WEIGHT_NORMAL, 2);
    }
    if (compact) {
        const std::vector<NetworkRate>& history = n->History();
        const float top = GraphTop(history);
        PaintRateLine(c, p.text, p.sub, pad, fw - pad, 32, 60, n->DownBps(), false, design::kTypeTitle, design::kTypeCaption, down);
        PaintRateLine(c, p.text, p.sub, pad, fw - pad, 62, 84, n->UpBps(), true, design::kTypeHeadline, design::kTypeCaption, up);
        c.Line(pad, 126, fw - pad, 126, p.track);
        GraphLine(c, history, false, pad, 90, fw - pad, 126, top, down);
        GraphLine(c, history, true, pad, 90, fw - pad, 126, top, up);
        c.Text(n->Name(), D2D1::RectF(pad + 1, fh - pad - 14, fw - pad, fh - pad + 1), design::kTypeCaption, p.sub);
        return;
    }
    PaintNetworkCardBody(c, n->Snapshot(), D2D1::RectF(pad, 34, fw - pad, 154), p.text, p.sub, p.track, down, up);
}

// A note: its title, then the text; while editing, the caret and the selection, and the text
// scrolled up when the caret goes below the card. A pointer's press or drag (n.place) becomes the
// caret here, where the text's layout is.
void PaintNotes(Canvas& c, WidgetContent& n, const Pal& p, float fw, float fh, std::vector<WidgetHit>& hits)
{
    c.Text(Tr(L"Notes"), D2D1::RectF(kPad + 2, kPad - 2, fw - kPad, kPad + 18), design::kTypeBody, p.orange, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    const D2D1_RECT_F box = D2D1::RectF(kPad + 2, kPad + 24, fw - kPad - 2, fh - kPad);
    hits.push_back({D2D1::RectF(0, 0, fw, fh), L"text"});
    const float size = design::kTypeBody;
    if (n.text.empty() && !n.editing) {
        c.Text(Tr(L"Tap to write…"), box, size, p.faint, DWRITE_FONT_WEIGHT_NORMAL, 0, true);
        return;
    }
    if (!n.editing) {
        c.Text(n.text, box, size, p.text, DWRITE_FONT_WEIGHT_NORMAL, 0, true);
        return;
    }
    D2D1_RECT_F caret = c.Caret(n.text, box, size, DWRITE_FONT_WEIGHT_NORMAL, n.caret);
    float scroll = std::max(0.f, caret.bottom - box.bottom);
    if (n.place) {
        const size_t at = c.TextPosition(n.text, box, size, DWRITE_FONT_WEIGHT_NORMAL, D2D1::Point2F(n.place->x, n.place->y + scroll));
        if (!n.placeExtends)
            n.anchor = at;
        else if (n.anchor == kNoSelection)
            n.anchor = n.caret;
        n.caret = at;
        n.place.reset();
        caret = c.Caret(n.text, box, size, DWRITE_FONT_WEIGHT_NORMAL, n.caret);
        scroll = std::max(0.f, caret.bottom - box.bottom);
    }
    c.Clip(box);
    if (n.anchor != kNoSelection && n.anchor != n.caret)
        for (D2D1_RECT_F r : c.TextRange(n.text, box, size, DWRITE_FONT_WEIGHT_NORMAL, std::min(n.anchor, n.caret), std::max(n.anchor, n.caret)))
            c.Fill(D2D1::RectF(r.left, r.top - scroll, r.right, r.bottom - scroll), 2.f, WidgetAlpha(p.orange, 0.24f));
    c.Text(n.text, D2D1::RectF(box.left, box.top - scroll, box.right, box.bottom + scroll + 64.f), size, p.text, DWRITE_FONT_WEIGHT_NORMAL, 0, true);
    caret.top -= scroll;
    caret.bottom -= scroll;
    if (n.caretOn)
        c.Fill(caret, 0.75f, p.orange);
    c.Unclip();
    hits.push_back({caret, L"caret"});
}

// Reminders: the title and the count still to do, then the list
// in their original order, each with its circle; a last row adds one.
void PaintReminders(Canvas& c, const WidgetContent& r, const Pal& p, float fw, float fh, std::vector<WidgetHit>& hits)
{
    int open = int(std::count_if(r.items.begin(), r.items.end(), [](const Reminder& i) { return !i.done; }));
    c.Text(Tr(L"Reminders"), D2D1::RectF(kPad + 2, kPad - 2, fw - kPad - 40, kPad + 18), design::kTypeBody, p.orange, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(std::to_wstring(open), D2D1::RectF(fw - kPad - 48, kPad - 6, fw - kPad - 2, kPad + 22), design::kTypeTitle, p.orange, DWRITE_FONT_WEIGHT_SEMI_BOLD,
           2);
    const float bottom = fh - kReminderBottom, view = bottom - kReminderTop;
    const float limit = std::max(0.f, float(r.items.size() + 1) * kReminderRow - view);
    const float scroll = std::clamp(r.scroll, 0.f, limit);
    auto hit = [&](D2D1_RECT_F rect, const std::wstring& id) {
        rect.top = std::max(rect.top, kReminderTop);
        rect.bottom = std::min(rect.bottom, bottom);
        if (rect.bottom > rect.top)
            hits.push_back({rect, id});
    };
    Theme rt = WidgetTheme(p);
    rt.accent = p.orange;
    c.Clip(D2D1::RectF(kPad - 4, kReminderTop, fw - kPad, bottom));
    int first = int(scroll / kReminderRow);
    int last = std::min(int(r.items.size()), int(std::ceil((scroll + view) / kReminderRow)));
    for (int idx = first; idx < last; ++idx) {
        const Reminder& it = r.items[size_t(idx)];
        float y = kReminderTop + kReminderRow * float(idx) - scroll;
        float cy = y + kReminderRow / 2;
        kit::Checkbox(c, rt, D2D1::Point2F(kPad, cy - design::kControlCheckboxSize / 2), it.done, {});
        hit(D2D1::RectF(kPad - 4, y, kPad + 22, y + kReminderRow), L"toggle:" + std::to_wstring(idx));
        D2D1_RECT_F text = D2D1::RectF(kPad + 26, y, fw - kPad, y + kReminderRow);
        bool editing = r.editing && r.item == idx;
        c.Text(it.text.empty() && !editing ? Tr(L"New Reminder") : it.text, text, design::kTypeBody, it.done ? p.sub : it.text.empty() ? p.faint : p.text);
        if (it.done && !it.text.empty())
            c.Line(text.left, cy, std::min(text.right, text.left + c.TextWidth(it.text, design::kTypeBody)), cy, p.sub);
        if (editing) {
            // One line: the caret after the text up to it.
            float x = text.left + c.TextWidth(it.text.substr(0, std::min(r.caret, it.text.size())), design::kTypeBody);
            D2D1_RECT_F caret = D2D1::RectF(std::min(x, text.right - 2), cy - 9, std::min(x, text.right - 2) + 1.5f, cy + 9);
            if (r.caretOn)
                c.Fill(caret, 0.75f, p.orange);
            hit(caret, L"caret");
        }
        hit(text, L"item:" + std::to_wstring(idx));
    }
    if (!r.editing) {
        float y = kReminderTop + kReminderRow * float(r.items.size()) - scroll;
        if (y < bottom) {
            c.Text(L"+", D2D1::RectF(kPad - 1, y, kPad + 19, y + kReminderRow), design::kTypeHeadline, p.faint, DWRITE_FONT_WEIGHT_NORMAL, 1);
            c.Text(r.items.empty() ? Tr(L"Tap to add a reminder") : Tr(L"New Reminder"), D2D1::RectF(kPad + 26, y, fw - kPad, y + kReminderRow),
                   design::kTypeBody, p.faint);
            hit(D2D1::RectF(kPad - 4, y, fw - kPad, y + kReminderRow), L"add");
        }
    }
    c.Unclip();
    if (limit > 0) {
        float thumb = std::max(18.f, view * view / (view + limit));
        float y = kReminderTop + (view - thumb) * scroll / limit;
        kit::Scrollbar(c, rt, fw, y, thumb, 1.f, false, {});
    }
}

// A photo filling the card; without one, how to choose a folder.
void PaintPhotos(Canvas& c, const WidgetContent& ph, const Pal& p, float fw, float fh)
{
    if (ph.image && !ph.image->Empty()) {
        c.Image(ph.imageKey, *ph.image, D2D1::RectF(0, 0, fw, fh)); // the widget masks its complete content once
        return;
    }
    kit::EmptyState(c, WidgetTheme(p), D2D1::RectF(0, 0, fw, fh), {Icon::Photo, Tr(L"Photos"), Tr(L"Right-click to choose a photo folder")});
}

// The material's face under the content and the ink over it. Faces cover the largest size: while
// a widget resizes its viewport outgrows the size it lays out.
Pal Face(Canvas& c, WidgetKind kind, WidgetMaterial material, const WidgetWorld& world, float fh)
{
    if (material == WidgetMaterial::Glass)
        return GlassPal(c.theme);
    // One ink everywhere: the face, not the desktop, decides it.
    c.ink = {};
    const D2D1_RECT_F all = D2D1::RectF(0, 0, WidgetWidth(WidgetSize::Large), WidgetHeight(WidgetSize::Large));
    if (material == WidgetMaterial::Dusk) {
        c.theme = Theme::For(false);
        c.theme.halo = Rgba(0x000000, 0.5f); // a deeper shadow under the white keeps it legible over bright glass
        c.inkDark = 0;
        c.Fill(all, 0, Rgba(0x000000, 0.22f)); // a light veil: the glass stays clear
        return DuskPal();
    }
    c.halo = false; // an opaque face needs none
    if (kind == WidgetKind::Weather) {
        c.theme = Theme::For(false);
        c.inkDark = 0;
        auto [top, bottom] = WeatherSkyFace(world.weather);
        c.Fill(all, 0, Rgba(bottom, 1));
        c.Gradient(D2D1::RectF(0, 0, all.right, fh), 0, Rgba(top, 1), Rgba(bottom, 1));
        Pal p = GlassPal(c.theme);
        p.icon = Ink::Light;
        return p;
    }
    c.theme = Theme::For(true);
    c.inkDark = 1;
    c.Fill(all, 0, Rgba(0xFFFFFF, 1));
    return PaperPal();
}

} // namespace

float ReminderScrollMax(const WidgetContent& content, WidgetSize size)
{
    return std::max(0.f, float(content.items.size() + 1) * kReminderRow - (WidgetHeight(size) - kReminderTop - kReminderBottom));
}

bool WidgetSupports(WidgetKind kind, WidgetSize size)
{
    switch (kind) {
    case WidgetKind::Battery: return size == WidgetSize::Small;
    case WidgetKind::Music: return size != WidgetSize::Large;
    case WidgetKind::DeskFiles: return size != WidgetSize::Small; // a box of files wants room: medium or large only
    case WidgetKind::Bluetooth:
    case WidgetKind::Network:
    case WidgetKind::Clock:
    case WidgetKind::Digital:
    case WidgetKind::System: return size != WidgetSize::Large;
    default: return true;
    }
}

std::wstring FormatNetworkLink(double mbps) { return LinkText(mbps); }

void PaintNetworkCardBody(Canvas& c, const NetworkSnapshot& net, D2D1_RECT_F box, D2D1_COLOR_F text, D2D1_COLOR_F sub, D2D1_COLOR_F track, D2D1_COLOR_F downInk,
                          D2D1_COLOR_F upInk)
{
    const float y0 = box.top;
    const float top = GraphTop(net.history);
    PaintRateLine(c, text, sub, box.left, box.right, y0, y0 + 38, net.downBps, false, design::kTypeLargeTitle, design::kTypeFootnote, downInk);
    PaintRateLine(c, text, sub, box.left, box.right, y0 + 40, y0 + 62, net.upBps, true, design::kTypeTitle, design::kTypeCaption, upInk);
    c.Line(box.left, y0 + 102, box.right, y0 + 102, track);
    GraphLine(c, net.history, false, box.left, y0 + 68, box.right, y0 + 102, top, downInk);
    GraphLine(c, net.history, true, box.left, y0 + 68, box.right, y0 + 102, top, upInk);
    c.Text(TrFormat(L"Received %s · sent %s", BytesText(net.downBytes).c_str(), BytesText(net.upBytes).c_str()),
           D2D1::RectF(box.left, y0 + 106, box.right, y0 + 120), design::kTypeCaption, sub);
}

void PaintWidget(Canvas& c, WidgetKind kind, WidgetSize size, WidgetMaterial material, WidgetContent& content, const WidgetWorld& world,
                 std::vector<WidgetHit>& hits)
{
    const float fw = WidgetWidth(size), fh = WidgetHeight(size);
    const Pal p = Face(c, kind, material, world, fh);
    hits.clear();
    switch (kind) {
    case WidgetKind::Clock: PaintClock(c, size, content, world, p, fw, fh); break;
    case WidgetKind::Digital: PaintDigital(c, size, content, world, p, fw, fh); break;
    case WidgetKind::Calendar: PaintCalendarFace(c, size, world, p, fw, fh); break;
    case WidgetKind::Battery: PaintBattery(c, world, p, fw, fh); break;
    case WidgetKind::System: PaintSystem(c, size, world, p, fw, fh); break;
    case WidgetKind::Notes: PaintNotes(c, content, p, fw, fh, hits); break;
    case WidgetKind::Reminders: PaintReminders(c, content, p, fw, fh, hits); break;
    case WidgetKind::Photos: PaintPhotos(c, content, p, fw, fh); break;
    case WidgetKind::Weather: PaintWeatherFace(c, size, world, p, fw, fh); break;
    case WidgetKind::Bluetooth: PaintBluetooth(c, size, world, p, fw, fh); break;
    case WidgetKind::Network: PaintNetworkFace(c, size, world, p, fw, fh); break;
    case WidgetKind::Music: PaintMusicFace(c, size, world, p, fw, fh, hits); break;
    case WidgetKind::DeskFiles:
    case WidgetKind::DeskApps: PaintShelfFace(c, kind, size, content, world, p, fw, fh, hits); break;
    }
}

} // namespace atrium
