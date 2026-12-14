#include "ui/control_center.h"

#include "bar_edge.h"
#include "localization.h"
#include "render/wifi_glyph.h"
#include "ui/control_layout.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace atrium {

namespace {

using control::kGap;
using control::kPad;
using control::kRowH;
using control::kTopH;
using control::kW;

constexpr float kScrollerW = 3.5f, kScrollerInset = 4, kScrollerMinH = 22;

D2D1_COLOR_F Alpha(D2D1_COLOR_F c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * a); }

// Signal as the bar's three-step Wi-Fi symbol, in the 18 DIP from x.
void Bars(Canvas& c, float x, float cy, int signal, D2D1_COLOR_F ink) { c.WifiFan(x + 8, cy, 12, WifiSteps(signal), ink); }

// Win+P's pictures: two screens, which of them shows the desktop and how.
void ModePicture(Canvas& c, ProjectionMode m, float cx, float cy, D2D1_COLOR_F ink)
{
    const float sw = 17, sh = 12, gap = m == ProjectionMode::Extend ? 0.f : 5.f;
    const D2D1_RECT_F a = D2D1::RectF(cx - gap / 2 - sw, cy - sh / 2, cx - gap / 2, cy + sh / 2);
    const D2D1_RECT_F b = D2D1::RectF(cx + gap / 2, cy - sh / 2, cx + gap / 2 + sw, cy + sh / 2);
    const D2D1_COLOR_F off = Alpha(ink, 0.35f);
    switch (m) {
    case ProjectionMode::Internal:
        c.Fill(a, 2.5f, ink);
        c.Stroke(b, 2.5f, off, 1.2f);
        break;
    case ProjectionMode::External:
        c.Stroke(a, 2.5f, off, 1.2f);
        c.Fill(b, 2.5f, ink);
        break;
    case ProjectionMode::Clone:
        c.Fill(a, 2.5f, ink);
        c.Fill(b, 2.5f, ink);
        break;
    default: // extend: one desktop over both
        c.Fill(D2D1::RectF(a.left - 3, a.top, b.right + 3, b.bottom), 2.5f, ink);
        break;
    }
}

struct AudioIconCache {
    HWND hwnd = nullptr;
    std::unordered_set<std::wstring> keys;
};

std::unordered_map<const ControlCenter*, AudioIconCache>& AudioCaches()
{
    static std::unordered_map<const ControlCenter*, AudioIconCache> map;
    return map;
}

std::wstring AudioAppCacheKey(const AudioApp& a, int iconPx)
{
    return L"audio:" + a.key + L"|" + std::to_wstring(iconPx) + L"|" + std::to_wstring(a.icon.width) + L"x" + std::to_wstring(a.icon.height);
}

void PruneAudioIconCache(const ControlCenter* owner, Surface& surface, const std::vector<AudioApp>& apps, float scale)
{
    auto& caches = AudioCaches();
    if (caches.size() > 32)
        std::erase_if(caches, [](const auto& kv) { return !kv.second.hwnd || !IsWindow(kv.second.hwnd); });
    auto& entry = caches[owner];
    if (entry.hwnd != surface.Hwnd()) {
        entry.hwnd = surface.Hwnd();
        entry.keys.clear();
    }
    const int iconPx = int(std::lround(26.f * scale));
    std::unordered_set<std::wstring> live;
    for (const AudioApp& a : apps)
        if (!a.icon.Empty())
            live.insert(AudioAppCacheKey(a, iconPx));
    for (const std::wstring& k : entry.keys)
        if (!live.contains(k))
            surface.ForgetImage(k);
    entry.keys = std::move(live);
}

} // namespace

float ControlCenter::Hover(Canvas& c, const std::wstring& id, bool on)
{
    auto& f = hoverAnim_[id];
    const float v = f.Step(on, c.now);
    if (f.moving)
        c.Continue();
    return v;
}

void ControlCenter::PaintPage(Canvas& c, const Theme& t, Page page)
{
    if (page == Page::Main) {
        PaintMain(c, t);
        return;
    }
    const D2D1_RECT_F card = D2D1::RectF(0, 0, kW, HeightOf(page));
    if (c.panel)
        c.Fill(card, radius_, t.panel);
    if (page == Page::Wifi)
        PaintWifi(c, t, card);
    else if (page == Page::Bluetooth)
        PaintBluetooth(c, t, card);
    else if (page == Page::Sound)
        PaintSound(c, t, card);
    else if (page == Page::Displays)
        PaintDisplays(c, t, card);
    else if (page == Page::Weather)
        PaintWeather(c, t, card);
    else if (page == Page::Network)
        PaintNetwork(c, t, card);
    else
        PaintCast(c, t, card);
}

std::vector<ShapeDip> ControlCenter::BuildMorphShapes(D2D1_RECT_F card, float e) const
{
    // One piece of glass melting from the main page's pieces (k 0) into the card (k 1): the gaps close,
    // inner corners square up, outer corners round into the card's, and a smooth union bridges the gaps.
    const float k = fromPage_ == Page::Main ? e : 1 - e;
    const float mainH = MainHeight(), sy = shownH_ / mainH, g = kGap / 2 * k;
    ShapeDip m{card, radius_};
    m.melt = 22 * std::sin(std::numbers::pi_v<float> * k);
    m.partMix = k * k * (3 - 2 * k); // the seams fade as the parts become the card
    for (const ShapeDip& piece : MainShapes()) {
        const D2D1_RECT_F r = piece.rect;
        const bool atL = r.left<0.5f, atT = r.top<0.5f, atR = r.right> kW - 0.5f, atB = r.bottom> mainH - 0.5f;
        const float ql = atL ? r.left : r.left - g, qt = card.top + (atT ? r.top : r.top - g) * sy;
        const float qr = atR ? r.right : r.right + g, qb = card.top + (atB ? r.bottom : r.bottom + g) * sy;
        const D2D1_RECT_F q = D2D1::RectF(ql, qt, qr, qb);
        auto corner = [&](bool outer) { return piece.radius + ((outer ? radius_ : 0.f) - piece.radius) * k; };
        m.parts.push_back({q, {corner(atL && atT), corner(atR && atT), corner(atR && atB), corner(atL && atB)}});
    }
    return {std::move(m)};
}

// The glass stands on the window's bottom; its height glides to the page's.
// Between the main page and another, the main page's pieces of glass melt
// into one (or come out of it) while one page fades into the other.
void ControlCenter::Paint(Canvas& c)
{
    PruneAudioIconCache(this, surface_, apps_, c.scale);
    const Theme& t = c.theme;
    const float winH = winH_ = WinH(c.scale);
    const float target = HeightOf(page_);
    if (target != std::min(toH_, winH)) {
        fromH_ = std::min(shownH_, winH);
        toH_ = target;
        heightMs_ = c.now;
    }
    const float he = heightMs_ > 0 ? motion::EaseOut(float((c.now - heightMs_) / kPageMs)) : 1.f;
    shownH_ = std::min(fromH_ + (toH_ - fromH_) * he, winH);
    const float e = pageDir_ ? motion::EaseOut(float((c.now - pageMs_) / kPageMs)) : 1.f;
    if (he < 1 || e < 1)
        c.Continue();
    const bool morph = e < 1 && fromPage_ != page_ && (fromPage_ == Page::Main || page_ == Page::Main);
    const D2D1_RECT_F card = EdgeOf(bar_) == BarEdge::Top ? D2D1::RectF(0, 0, kW, shownH_) : D2D1::RectF(0, winH - shownH_, kW, winH);
    cardTop_ = card.top;

    std::vector<ShapeDip> shapes;
    if (morph) {
        shapes = BuildMorphShapes(card, e);
    } else if (page_ == Page::Main) {
        for (ShapeDip piece : MainShapes()) {
            piece.rect.top += card.top;
            piece.rect.bottom += card.top;
            shapes.push_back(piece);
        }
    } else {
        shapes.push_back({card, radius_});
    }

    // The content hangs from the glass's top, clipped to it while it changes size.
    c.Clip(card);
    if (morph) {
        // The old page goes quickly; the new one comes once it has.
        c.BeginGroup(1 - motion::EaseOut(std::min(1.f, e / 0.4f)), 1, kW / 2, card.top, -float(pageDir_) * 18 * e, card.top);
        PaintPage(c, t, fromPage_);
        c.EndGroup();
    }
    hits_.clear();
    const float in = morph ? motion::EaseOut(std::clamp((e - 0.18f) / 0.82f, 0.f, 1.f)) : e;
    c.BeginGroup(in, 1, kW / 2, card.top, float(pageDir_) * 18 * (1 - e), card.top);
    PaintPage(c, t, page_);
    c.EndGroup();
    c.Unclip();
    surface_.SetShapes(shapes, he < 1 || e < 1);
    RehoverAfterScroll();

    // At rest, clicks outside the glass reach what is under it.
    surface_.SetRegion(he >= 1 && e >= 1 ? card : D2D1_RECT_F{});
}

void ControlCenter::Switch(Canvas& c, const Theme& t, D2D1_RECT_F r, bool on, float hv)
{
    const float hh = (r.bottom - r.top) / 2;
    c.Fill(r, hh, on ? t.accent : Alpha(t.text, 0.22f + 0.08f * hv));
    const float x = on ? r.right - hh : r.left + hh, cy = (r.top + r.bottom) / 2;
    c.Circle(x, cy + 0.5f, hh - 2, D2D1::ColorF(0, 0, 0, 0.12f));
    c.Circle(x, cy, hh - 2.5f, D2D1::ColorF(1, 1, 1, 0.98f));
}

void ControlCenter::PaintMainConnections(Canvas& c, const Theme& t, D2D1_RECT_F conn, float modR)
{
    auto row = [&](int i, const std::wstring& id, const wchar_t* glyph, const std::wstring& title, const std::wstring& sub, bool on, bool avail) {
        // The row's plate sits 6 DIP in from every side of the module it borders, concentric with its corners;
        // the two plates sit 4 DIP apart.
        constexpr float kInset = 6, kBetween = 4;
        const float rh = (kTopH - 2 * kInset - kBetween) / 2, y0 = conn.top + kInset + float(i) * (rh + kBetween), cy = y0 + rh / 2;
        const std::wstring page = id + L"-page";
        const D2D1_RECT_F text = D2D1::RectF(conn.left + kInset, y0, conn.right - kInset, y0 + rh);
        const float th = Hover(c, page, hover_ == page);
        if (th > 0.001f || pressed_ == page)
            c.Fill(text, std::max(modR - kInset, 4.f), pressed_ == page ? t.press : Alpha(t.hover, th));
        hits_.push_back({text, page});
        const D2D1_RECT_F disc = D2D1::RectF(conn.left + 14, cy - 18, conn.left + 50, cy + 18);
        const float dh = Hover(c, id, hover_ == id);
        c.Circle((disc.left + disc.right) / 2, cy, 18, on ? t.accent : Alpha(t.text, 0.16f + 0.08f * dh));
        const bool halo = c.halo;
        c.halo = false;
        const D2D1_COLOR_F mark = on ? D2D1::ColorF(1, 1, 1, 0.98f) : avail ? t.text : t.faint;
        if (id == L"wifi")
            c.WifiFan((disc.left + disc.right) / 2, cy, 13, 3, mark);
        else
            c.Glyph(glyph, disc, 15, mark);
        c.halo = halo;
        if (avail)
            hits_.push_back({disc, id});
        c.Text(title, D2D1::RectF(disc.right + 10, cy - 18, conn.right - 10, cy), 13.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(sub, D2D1::RectF(disc.right + 10, cy, conn.right - 10, cy + 18), 11.5f, t.subtext);
    };
    const std::wstring wifiSub = WifiTileSubtitle(status_, radiosRead_, radios_.wifiPresent, radios_.wifiOn, private_);
    const bool wifiOn = radiosRead_ ? radios_.wifiOn : status_.wifi && status_.connected;
    row(0, L"wifi", L"\uE701", L"Wi-Fi", wifiSub, wifiOn, !radiosRead_ || radios_.wifiPresent);
    const int connected = int(std::count_if(devices_.begin(), devices_.end(), [](const BluetoothDevice& d) { return d.connected; }));
    const std::wstring btSub = !radiosRead_       ? L"…" :
                               !radios_.btPresent ? Tr(L"Unavailable") :
                               !radios_.btOn      ? Tr(L"Off") :
                               connected          ? TrFormat(L"%d devices connected", connected) :
                                                    Tr(L"On");
    row(1, L"bt", L"\uE702", Tr(L"Bluetooth"), btSub, radios_.btOn, radios_.btPresent);
}

void ControlCenter::PaintMainBattery(Canvas& c, const Theme& t, D2D1_RECT_F batt, float modR)
{
    const float bh = Hover(c, L"battery", hover_ == L"battery");
    if (bh > 0.001f || pressed_ == L"battery")
        c.Fill(batt, modR, pressed_ == L"battery" ? t.press : Alpha(t.hover, bh));
    // The level's ring keeps its size (a reading, not a symbol); the power symbol is as large as the modules'.
    const float cx = batt.left + (status_.battery ? 32.f : 30.f), cy = (batt.top + batt.bottom) / 2;
    if (status_.battery) {
        const int pct = std::clamp(status_.batteryPercent, 0, 100);
        const D2D1_COLOR_F level = status_.charging ? D2D1::ColorF(0x30D158) : pct <= 20 ? D2D1::ColorF(0xFF453A) : t.text;
        c.Arc(cx, cy, 15, -90, 270, Alpha(t.text, 0.18f), 4);
        c.Arc(cx, cy, 15, -90, -90 + 360.f * float(pct) / 100.f, level, 4);
        if (status_.charging)
            c.Glyph(L"\uE945", D2D1::RectF(cx - 12, cy - 12, cx + 12, cy + 12), 11, t.text);
        const std::wstring state = status_.charging            ? (pct >= 100 ? Tr(L"Fully charged") : Tr(L"Charging")) :
                                   status_.batteryMinutes >= 0 ? (status_.batteryMinutes >= 60 ? TrFormat(L"%d hours left", status_.batteryMinutes / 60) :
                                                                                                 TrFormat(L"%d minutes left", status_.batteryMinutes)) :
                                                                 std::wstring(Tr(L"On battery"));
        c.Text(std::to_wstring(pct) + L"%", D2D1::RectF(cx + 24, cy - 18, batt.right - 8, cy + 1), 15, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(state, D2D1::RectF(cx + 24, cy + 1, batt.right - 8, cy + 18), 11.5f, t.subtext);
    } else {
        c.Glyph(L"\uE945", D2D1::RectF(cx - 24, cy - 24, cx + 24, cy + 24), 24, t.text);
        c.Text(Tr(L"Power"), D2D1::RectF(cx + 24, cy - 18, batt.right - 8, cy + 1), 13.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(Tr(L"Plugged in"), D2D1::RectF(cx + 24, cy + 1, batt.right - 8, cy + 18), 11.5f, t.subtext);
    }
    hits_.push_back({batt, L"battery"});
}

void ControlCenter::PaintMainCast(Canvas& c, const Theme& t, D2D1_RECT_F cast, float modR)
{
    const float ch = Hover(c, L"cast", hover_ == L"cast");
    if (ch > 0.001f || pressed_ == L"cast")
        c.Fill(cast, modR, pressed_ == L"cast" ? t.press : Alpha(t.hover, ch));
    const float cx = cast.left + 30, cy = (cast.top + cast.bottom) / 2;
    c.Glyph(L"\uE7F4", D2D1::RectF(cx - 24, cy - 24, cx + 24, cy + 24), 24, t.text);
    c.Text(Tr(L"Cast"), D2D1::RectF(cx + 24, cy - 18, cast.right - 8, cy + 1), 13.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(projecting_.empty() ? Tr(L"Wireless display") : Tr(L"Connected"), D2D1::RectF(cx + 24, cy + 1, cast.right - 8, cy + 18), 11.5f,
           projecting_.empty() ? t.subtext : t.accent);
    hits_.push_back({cast, L"cast"});
}

void ControlCenter::PaintMain(Canvas& c, const Theme& t)
{
    const float colW = (kW - kGap) / 2;
    const D2D1_RECT_F conn = D2D1::RectF(0, 0, colW, kTopH);
    const D2D1_RECT_F batt = D2D1::RectF(colW + kGap, 0, kW, (kTopH - kGap) / 2);
    const D2D1_RECT_F cast = D2D1::RectF(colW + kGap, batt.bottom + kGap, kW, kTopH);
    float y = kTopH + kGap + ModulesHeight();
    const D2D1_RECT_F bright = D2D1::RectF(0, y, kW, y + kSliderH);
    y = bright.bottom + kGap;
    const D2D1_RECT_F sound = D2D1::RectF(0, y, kW, y + kSliderH);
    const float modR = std::min(radius_, 22.f);
    if (c.panel)
        for (const ShapeDip& s : MainShapes())
            c.Fill(s.rect, s.radius, t.panel);

    PaintMainConnections(c, t, conn, modR);
    PaintMainBattery(c, t, batt, modR);
    PaintMainCast(c, t, cast, modR);
    PaintModules(c, t);

    const std::wstring brightText = CanSetBrightness() ? std::to_wstring(brightness_) + L"%" : brightness_ == -1 ? Tr(L"Not adjustable") : std::wstring();
    PaintSlider(c, t, bright, L"bright", Tr(L"Displays"), L"\uE706", std::max(brightness_, 0), false, brightText, brightTrack_, CanSetBrightness());
    const std::wstring level = !status_.audio ? Tr(L"No output device") : status_.muted ? Tr(L"Muted") : std::to_wstring(status_.volume) + L"%";
    const wchar_t* g = !status_.audio || status_.muted ? L"\uE74F" : status_.volume < 34 ? L"\uE993" : status_.volume < 67 ? L"\uE994" : L"\uE995";
    PaintSlider(c, t, sound, L"slider", Tr(L"Sound"), g, status_.audio ? status_.volume : 0, status_.muted, level, volumeTrack_);
    PaintModuleTip(c, t); // over the rest
}

void ControlCenter::PaintSlider(Canvas& c, const Theme& t, D2D1_RECT_F card, const std::wstring& id, const std::wstring& title, const std::wstring& glyph,
                                int value, bool dim, const std::wstring& right, D2D1_RECT_F& track, bool enabled)
{
    if (!enabled) { // greyed out: the title and the empty track faint, the symbol at its start, nothing to press
        c.Text(title, D2D1::RectF(card.left + kPad, card.top + 9, card.right - 130, card.top + 29), 12.5f, Alpha(t.text, 0.4f), DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(right, D2D1::RectF(card.right - 130, card.top + 9, card.right - kPad, card.top + 29), 11.5f, Alpha(t.text, 0.4f), DWRITE_FONT_WEIGHT_NORMAL, 2);
        track = D2D1::RectF(card.left + kPad, card.top + 35, card.right - kPad, card.top + 59);
        const float th = track.bottom - track.top;
        c.Fill(track, th / 2, Alpha(t.text, 0.08f));
        c.Glyph(glyph, D2D1::RectF(track.left + 2, track.top, track.left + th + 2, track.bottom), 11, Alpha(t.text, 0.35f));
        return;
    }
    c.Text(title, D2D1::RectF(card.left + kPad, card.top + 9, card.right - 130, card.top + 29), 12.5f, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    // Sound opens its output/mixer page; Displays opens per-monitor brightness when > 1 adjustable display is present.
    const std::wstring subpage = id == L"slider"                                 ? std::wstring(L"sound-page") :
                                 (id == L"bright" && brightDisplays_.size() > 1) ? std::wstring(L"display-page") :
                                                                                   std::wstring();
    const bool more = !subpage.empty();
    c.Text(right, D2D1::RectF(card.right - 130, card.top + 9, card.right - kPad - (more ? 30 : 0), card.top + 29), 11.5f, t.subtext, DWRITE_FONT_WEIGHT_NORMAL,
           2);
    if (more) {
        const D2D1_RECT_F chev = D2D1::RectF(card.right - kPad - 24, card.top + 7, card.right - kPad, card.top + 31);
        const float mh = Hover(c, subpage, hover_ == subpage);
        c.Fill(chev, 12, pressed_ == subpage ? t.press : Alpha(t.text, 0.08f + 0.08f * mh));
        c.Glyph(L"\uE76C", chev, 9.5f, t.text);
        hits_.push_back({D2D1::RectF(card.left, card.top, card.right, card.top + 31), subpage});
    }
    // A wide pill filled from the left, as on macOS, the symbol at its start.
    track = D2D1::RectF(card.left + kPad, card.top + 35, card.right - kPad, card.top + 59);
    const float th = track.bottom - track.top, r = th / 2;
    const float hv = Hover(c, id, hover_ == id || dragging_ == id);
    c.Fill(track, r, Alpha(t.text, 0.14f + 0.04f * hv));
    const float k = float(std::clamp(value, 0, 100)) / 100.f;
    const D2D1_RECT_F fill = D2D1::RectF(track.left, track.top, track.left + th + (track.right - track.left - th) * k, track.bottom);
    // Keep the fill milky on both sides of the glass. Soften it over dark backgrounds.
    const float light = c.DarkAt(fill);
    c.Fill(fill, r, D2D1::ColorF(0xFAFBFD, dim ? 0.60f : 0.72f + 0.26f * light));
    // On pale glass the filled end would otherwise disappear into the card at 100%.
    c.Stroke(fill, r, D2D1::ColorF(0x454A55, 0.17f * light), 0.75f);
    const bool halo = c.halo;
    c.halo = false;
    const D2D1_COLOR_F onFill = D2D1::ColorF(0x404650, 0.94f);
    const D2D1_RECT_F g = D2D1::RectF(track.left + 2, track.top, track.left + th + 2, track.bottom);
    c.Glyph(glyph, g, 11, onFill);
    c.halo = halo;
    if (id == L"slider")
        hits_.push_back({D2D1::RectF(g.left - 2, track.top - 4, g.right, track.bottom + 4), L"mute"});
    hits_.push_back({D2D1::RectF(track.left - 4, track.top - 8, track.right + 4, track.bottom + 8), id});
}

float ControlCenter::PaintHeader(Canvas& c, const Theme& t, D2D1_RECT_F card, const std::wstring& title, bool on, const std::wstring& toggleId)
{
    const float cy = card.top + kHeader / 2;
    float titleLeft = card.left + kPad + 6;
    if (!alone_) { // a page alone has no rest to go back to
        const D2D1_RECT_F back = D2D1::RectF(card.left + 12, cy - 16, card.left + 44, cy + 16);
        const float bh = Hover(c, L"back", hover_ == L"back");
        c.Fill(back, 16, pressed_ == L"back" ? t.press : Alpha(t.hover, 0.5f + 0.5f * bh));
        c.Glyph(L"\uE76B", back, 11, t.text);
        hits_.push_back({back, L"back"});
        titleLeft = back.right + 10;
    }
    c.Text(title, D2D1::RectF(titleLeft, cy - 12, card.right - 120, cy + 12), 15, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Line(card.left + kPad + 4, card.top + kHeader, card.right - kPad - 4, card.top + kHeader, t.divider);
    if (toggleId.empty())
        return card.right - kPad;
    const D2D1_RECT_F sw = D2D1::RectF(card.right - kPad - 6 - 44, cy - 13, card.right - kPad - 6, cy + 13);
    Switch(c, t, sw, on, Hover(c, toggleId, hover_ == toggleId));
    hits_.push_back({sw, toggleId});
    return sw.left;
}

void ControlCenter::PaintWifiRow(Canvas& c, const Theme& t, const WifiNetwork& n, int idx, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"net:" + std::to_wstring(idx);
    const bool open = n.ssid == wifiOpen_, joining = n.ssid == wifiJoining_;
    const float openH = open ? WifiOpenH() : 0;
    if (open) // the row and what opened under it on one plate
        c.Fill(D2D1::RectF(row.left, row.top, row.right, y + kRowH + openH - 2), 16, Alpha(t.text, 0.06f));
    const float hv = Hover(c, id, hover_ == id);
    if (hv > 0.001f)
        c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == id ? t.press : t.hover, hv));
    const float cy = (row.top + row.bottom) / 2;
    Bars(c, row.left + 16, cy, n.signal, n.connected ? t.accent : t.text);
    const std::wstring ssid = private_ ? L"Wi-Fi " + std::to_wstring(idx + 1) : n.ssid;
    c.Text(ssid, D2D1::RectF(row.left + 44, row.top, row.right - 110, row.bottom), 14, t.text,
           n.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const float right = row.right - 12;
    if (n.secured)
        c.Glyph(L"\uE72E", D2D1::RectF(row.right - 112, row.top, row.right - 92, row.bottom), 11, t.faint);
    if (joining)
        c.Text(Tr(L"Connecting…"), D2D1::RectF(right - 90, row.top, right, row.bottom), 12, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    else if (n.connected)
        c.Text(Tr(L"Connected"), D2D1::RectF(right - 80, row.top, right, row.bottom), 12, t.accent, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    else if (!open && hv > 0.05f)
        c.Text(WifiJoinKind(n) == WifiJoin::Password ? Tr(L"Enter password…") : Tr(L"Connect"), D2D1::RectF(right - 90, row.top, right, row.bottom), 12,
               Alpha(t.subtext, hv), DWRITE_FONT_WEIGHT_NORMAL, 2);
    hits_.push_back({row, id});
    if (open)
        PaintWifiOpen(c, t, n, D2D1::RectF(row.left, y + kRowH - 2, row.right, y + kRowH - 2 + openH));
}

// A button on the open row, its right edge at `right`; returns its left edge.
float ControlCenter::Button(Canvas& c, const Theme& t, const std::wstring& id, const std::wstring& label, float right, float cy, bool primary, bool enabled)
{
    const float bw = c.TextWidth(label, 12.5f) + 28;
    const D2D1_RECT_F b = D2D1::RectF(right - bw, cy - 15, right, cy + 15);
    const float hv = enabled ? Hover(c, id, hover_ == id) : 0.f;
    const bool down = enabled && pressed_ == id;
    const D2D1_COLOR_F fill = primary ? Alpha(t.accent, !enabled ? 0.4f : down ? 0.78f : 1.f - 0.1f * hv) : down ? t.press : Alpha(t.text, 0.1f + 0.06f * hv);
    c.Fill(b, 15, fill);
    const bool halo = c.halo;
    c.halo = c.halo && !primary;
    c.Text(label, b, 12.5f, primary ? t.accentText : t.text, primary ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, 1);
    c.halo = halo;
    if (enabled)
        hits_.push_back({b, id});
    return b.left;
}

void ControlCenter::Check(Canvas& c, const Theme& t, const std::wstring& id, const std::wstring& label, float left, float cy, bool on)
{
    const D2D1_RECT_F box = D2D1::RectF(left, cy - 9, left + 18, cy + 9);
    const float hv = Hover(c, id, hover_ == id);
    c.Fill(box, 5, on ? t.accent : Alpha(t.text, 0.14f + 0.08f * hv));
    if (on) {
        const bool halo = c.halo;
        c.halo = false;
        c.Glyph(L"\uE73E", box, 10, D2D1::ColorF(1, 1, 1, 0.98f));
        c.halo = halo;
    }
    const float tw = c.TextWidth(label, 12.5f);
    c.Text(label, D2D1::RectF(box.right + 8, cy - 10, box.right + 12 + tw, cy + 10), 12.5f, t.text);
    hits_.push_back({D2D1::RectF(left - 4, cy - 14, box.right + 12 + tw, cy + 14), id});
}

void ControlCenter::PaintWifiKey(Canvas& c, const Theme& t, D2D1_RECT_F field)
{
    c.Fill(field, 10, Alpha(t.text, 0.08f));
    if (typing_)
        c.Stroke(field, 10, t.accent, 1.5f);
    const D2D1_RECT_F eye = D2D1::RectF(field.right - 36, field.top + 3, field.right - 4, field.bottom - 3);
    if (const float eh = Hover(c, L"w:show", hover_ == L"w:show"); eh > 0.001f)
        c.Fill(eye, 8, Alpha(t.hover, eh));
    c.Glyph(wifiKeyShown_ ? L"\uED1A" : L"\uE890", eye, 13, t.subtext);
    hits_.push_back({eye, L"w:show"});
    const D2D1_RECT_F text = D2D1::RectF(field.left + 12, field.top, eye.left - 4, field.bottom);
    const float cy = (field.top + field.bottom) / 2, room = text.right - text.left;
    float caret = text.left;
    if (wifiKey_.empty()) {
        c.Text(Tr(L"Enter the network security key"), text, 12.5f, t.faint);
    } else {
        // Longer than the field: its end stays in view.
        const std::wstring shown = wifiKeyShown_ ? wifiKey_ : std::wstring(wifiKey_.size(), L'\u2022');
        const float tw = c.TextWidth(shown, 13), x0 = tw > room ? text.right - tw : text.left;
        c.Clip(text);
        c.Text(shown, D2D1::RectF(x0, text.top, x0 + tw + 4, text.bottom), 13, t.text);
        c.Unclip();
        caret = x0 + tw;
    }
    if (typing_ && caretOn_)
        c.Fill(D2D1::RectF(caret + 1, cy - 9, caret + 2.5f, cy + 9), 0.75f, t.accent);
    hits_.push_back({field, L"w:field"});
}

// Under the open row, as Windows' quick settings: the password and the switch to join automatically
// for a new network, then Connect (and Cancel or Forget); Disconnect and Forget for the one in use;
// Windows' own list for a network that signs in with an account.
void ControlCenter::PaintWifiOpen(Canvas& c, const Theme& t, const WifiNetwork& n, D2D1_RECT_F room)
{
    float y = room.top;
    const bool key = WifiNeedsKey(n), joining = n.ssid == wifiJoining_;
    const WifiJoin kind = WifiJoinKind(n);
    if (key) {
        PaintWifiKey(c, t, D2D1::RectF(room.left + 12, y + 4, room.right - 12, y + kRowH - 4));
        y += kRowH;
    }
    if (!wifiError_.empty()) {
        c.Text(wifiError_, D2D1::RectF(room.left + 14, y - 2, room.right - 12, y + 18), 11.5f, D2D1::ColorF(0xFF453A), DWRITE_FONT_WEIGHT_SEMI_BOLD);
        y += 20;
    }
    const float cy = y + kRowH / 2, right = room.right - 12;
    if (joining) {
        c.Text(Tr(L"Connecting…"), D2D1::RectF(room.left + 14, y, right, y + kRowH), 12.5f, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    } else if (n.connected) {
        Button(c, t, L"w:forget", Tr(L"Forget"), Button(c, t, L"w:disconnect", Tr(L"Disconnect"), right, cy, true) - 8, cy, false);
    } else if (kind == WifiJoin::System) {
        c.Text(Tr(L"Signs in with an account"), D2D1::RectF(room.left + 14, y, right - 150, y + kRowH), 12, t.subtext);
        Button(c, t, L"w:system", Tr(L"Continue in Windows"), right, cy, true);
    } else {
        const float join = Button(c, t, L"w:join", Tr(L"Connect"), right, cy, true, !key || WifiKeyValid(n, wifiKey_));
        if (key)
            Button(c, t, L"w:cancel", Tr(L"Cancel"), join - 8, cy, false);
        else if (kind == WifiJoin::Saved)
            Button(c, t, L"w:forget", Tr(L"Forget"), join - 8, cy, false);
        if (kind != WifiJoin::Saved)
            Check(c, t, L"w:auto", Tr(L"Connect automatically"), room.left + 14, cy, wifiAuto_);
    }
    hits_.push_back({room, L"w:panel"}); // the rest of the part: a press there does nothing
}

void ControlCenter::PaintWifi(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    const float swLeft = PaintHeader(c, t, card, L"Wi-Fi", radios_.wifiOn, L"wifi");
    if (radios_.wifiOn) {
        const D2D1_RECT_F rescan = D2D1::RectF(swLeft - 42, card.top + kHeader / 2 - 15, swLeft - 12, card.top + kHeader / 2 + 15);
        const float rh = Hover(c, L"rescan", hover_ == L"rescan");
        if (rh > 0.001f)
            c.Fill(rescan, 15, Alpha(t.hover, rh));
        c.Glyph(scanning_ ? L"\uE895" : L"\uE72C", rescan, 12, t.subtext);
        hits_.push_back({rescan, L"rescan"});
    }
    float y = card.top + kHeader;
    const bool on = !radiosRead_ || radios_.wifiOn;
    if (!on || networks_.empty())
        PaintWifiEmpty(c, t, w, y);
    const bool showLocPrompt = on && scanned_ && wifiListAccessDenied_ && !networks_.empty();
    const float promptH = showLocPrompt ? 2 * kRowH : 0.f, openH = on ? WifiOpenH() : 0.f;
    const int rows = std::clamp(int((card.bottom - y - promptH - openH - kFooter - 6) / kRowH), 1, kListRows);
    const auto connected = std::ranges::find_if(networks_, [](const WifiNetwork& n) { return n.connected; });
    const auto open = std::ranges::find_if(networks_, [&](const WifiNetwork& n) { return n.ssid == wifiOpen_; });
    const int grown = open == networks_.end() || openH <= 0 ? -1 : int(open - networks_.begin());
    y = PaintList(
        c, t, List::Wifi, y, on ? int(networks_.size()) : 0, kRowH, rows, connected == networks_.end() ? -1 : int(connected - networks_.begin()),
        [&](int i, float ry) { PaintWifiRow(c, t, networks_[size_t(i)], i, w, ry); }, grown, openH);
    if (showLocPrompt)
        PaintWifiLocationPrompt(c, t, w, y);
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"netsettings", Tr(L"Network & Internet settings"), kPad - 4, w / 2 + 20, y, 0);
    Link(c, t, L"netlist", Tr(L"More Wi-Fi networks"), w / 2 + 28, w - kPad + 4, y, 2);
}

void ControlCenter::PaintBluetoothRow(Canvas& c, const Theme& t, const BluetoothDevice& d, int i, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"bt:" + std::to_wstring(i);
    const float hv = Hover(c, id, hover_ == id);
    if (hv > 0.001f)
        c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == id ? t.press : t.hover, hv));
    const float cy = (row.top + row.bottom) / 2;
    const D2D1_RECT_F disc = D2D1::RectF(row.left + 8, cy - 14, row.left + 36, cy + 14);
    c.Circle((disc.left + disc.right) / 2, cy, 14, d.connected ? t.accent : Alpha(t.text, 0.14f));
    static constexpr std::pair<BluetoothKind, const wchar_t*> kGlyphs[] = {
        {BluetoothKind::Headset, L"\uE7F6"}, {BluetoothKind::Keyboard, L"\uE765"}, {BluetoothKind::Mouse, L"\uE962"},
        {BluetoothKind::Gamepad, L"\uE7FC"}, {BluetoothKind::Phone, L"\uE8EA"},    {BluetoothKind::Pen, L"\uEDC6"},
    };
    const auto* glyph = std::ranges::find_if(kGlyphs, [&](const auto& g) { return g.first == d.kind; });
    const bool halo = c.halo;
    c.halo = false;
    c.Glyph(glyph == std::end(kGlyphs) ? L"\uE702" : glyph->second, disc, 12, d.connected ? D2D1::ColorF(1, 1, 1, 0.98f) : t.text);
    c.halo = halo;
    const std::wstring name = private_ ? TrFormat(L"Bluetooth device %d", i + 1) : d.name;
    const float right = row.right - 12;
    c.Text(name, D2D1::RectF(disc.right + 10, cy - 17, right - 90, cy + 1), 13, t.text, d.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const auto busy = btBusy_.find(d.name);
    const std::wstring state = busy != btBusy_.end() ? (busy->second.first ? Tr(L"Connecting…") : Tr(L"Disconnecting…")) :
                               btFailed_ == d.name   ? Tr(L"Couldn't connect") :
                               !d.connected          ? Tr(L"Not connected") :
                               d.battery >= 0        ? TrFormat(L"Connected · %d%%", d.battery) :
                                                       Tr(L"Connected");
    c.Text(state, D2D1::RectF(disc.right + 10, cy, right - 90, cy + 16), 11, d.connected && busy == btBusy_.end() ? t.accent : t.subtext);
    // Audio devices connect and disconnect here; the rest show Settings' page for them.
    if (hv > 0.05f && busy == btBusy_.end()) {
        const std::wstring action = !d.audio ? Tr(L"Settings…") : d.connected ? Tr(L"Disconnect") : Tr(L"Connect");
        const float bw = c.TextWidth(action, 12) + 24;
        const D2D1_RECT_F b = D2D1::RectF(right - bw, cy - 14, right, cy + 14);
        c.BeginGroup(hv, 1, (b.left + b.right) / 2, cy);
        c.Fill(b, 14, Alpha(t.hover, 1.4f));
        c.Text(action, b, 12, t.text, DWRITE_FONT_WEIGHT_NORMAL, 1);
        c.EndGroup();
    }
    hits_.push_back({row, id});
}

void ControlCenter::PaintBluetooth(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    PaintHeader(c, t, card, Tr(L"Bluetooth"), radios_.btOn, L"bt");
    float y = card.top + kHeader;
    auto message = [&](const wchar_t* text) {
        c.Text(text, D2D1::RectF(kPad, y, w - kPad, y + kRowH), 13, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1);
        y += kRowH;
    };
    if (radiosRead_ && !radios_.btPresent)
        message(Tr(L"This PC has no Bluetooth"));
    else if (!radios_.btOn)
        message(Tr(L"Bluetooth is off"));
    else if (devices_.empty())
        message(devicesRead_ ? Tr(L"No paired devices") : Tr(L"Reading devices…"));
    const int rows = std::clamp(int((card.bottom - y - kFooter - 6) / kRowH), 1, kListRows);
    const auto connected = std::ranges::find_if(devices_, [](const BluetoothDevice& d) { return d.connected; });
    y = PaintList(c, t, List::Bluetooth, y, radios_.btOn ? int(devices_.size()) : 0, kRowH, rows,
                  connected == devices_.end() ? -1 : int(connected - devices_.begin()),
                  [&](int i, float ry) { PaintBluetoothRow(c, t, devices_[size_t(i)], i, w, ry); });
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"btadd", Tr(L"Add device"), kPad - 4, w / 2 - 30, y, 0);
    Link(c, t, L"btsettings", Tr(L"Bluetooth & devices settings"), w / 2 - 22, w - kPad + 4, y, 2);
}

void ControlCenter::Link(Canvas& c, const Theme& t, const std::wstring& id, const std::wstring& label, float left, float right, float y, int align)
{
    const D2D1_RECT_F b = D2D1::RectF(left, y + 9, right, y + kFooter - 3);
    const float hv = Hover(c, id, hover_ == id);
    if (hv > 0.001f)
        c.Fill(b, (b.bottom - b.top) / 2, Alpha(t.hover, hv));
    c.Text(label, D2D1::RectF(b.left + 12, b.top, b.right - 12, b.bottom), 12.5f, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, align);
    hits_.push_back({b, id});
}

void ControlCenter::PaintSoundOutputRow(Canvas& c, const Theme& t, const AudioOutput& o, int idx, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"out:" + std::to_wstring(idx);
    const float hv = Hover(c, id, hover_ == id);
    if (hv > 0.001f)
        c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == id ? t.press : t.hover, hv));
    const float cy = (row.top + row.bottom) / 2;
    const D2D1_RECT_F disc = D2D1::RectF(row.left + 8, cy - 14, row.left + 36, cy + 14);
    c.Circle((disc.left + disc.right) / 2, cy, 14, o.isDefault ? t.accent : Alpha(t.text, 0.14f));
    const wchar_t* g = o.kind == AudioOutput::Headphones ? L"\uE7F6" : o.kind == AudioOutput::Display ? L"\uE7F4" : L"\uE767";
    const bool halo = c.halo;
    c.halo = false;
    c.Glyph(g, disc, 12, o.isDefault ? D2D1::ColorF(1, 1, 1, 0.98f) : t.text);
    c.halo = halo;
    const float right = row.right - (o.isDefault ? 36 : 12);
    if (o.adapter.empty()) {
        c.Text(o.name, D2D1::RectF(disc.right + 10, row.top, right, row.bottom), 13.5f, t.text,
               o.isDefault ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    } else {
        c.Text(o.name, D2D1::RectF(disc.right + 10, cy - 17, right, cy + 1), 13, t.text,
               o.isDefault ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        c.Text(o.adapter, D2D1::RectF(disc.right + 10, cy, right, cy + 16), 11, t.subtext);
    }
    if (o.isDefault)
        c.Glyph(L"\uE73E", D2D1::RectF(row.right - 34, row.top, row.right - 10, row.bottom), 13, t.text);
    hits_.push_back({row, id});
}

void ControlCenter::PaintSoundAppRow(Canvas& c, const Theme& t, const AudioApp& a, int idx, float w, float y)
{
    const std::wstring sid = L"app:" + std::to_wstring(idx), mid = L"amute:" + std::to_wstring(idx);
    const float cy = y + kAppRowH / 2;
    // The icon mutes the app; dimmed with a struck speaker when muted.
    const D2D1_RECT_F icon = D2D1::RectF(kPad, cy - 13, kPad + 26, cy + 13);
    const float ih = Hover(c, mid, hover_ == mid);
    if (ih > 0.001f || pressed_ == mid)
        c.Fill(D2D1::RectF(icon.left - 4, icon.top - 4, icon.right + 4, icon.bottom + 4), 9, pressed_ == mid ? t.press : Alpha(t.hover, ih));
    if (!a.icon.Empty())
        c.Image(AudioAppCacheKey(a, int(std::lround(26.f * c.scale))), a.icon, icon, a.muted ? 0.4f : 1.f);
    else
        c.Glyph(a.key == L"#system" ? L"\uE767" : L"\uE71D", icon, 14, a.muted ? t.faint : t.text);
    if (a.muted) {
        const D2D1_RECT_F badge = D2D1::RectF(icon.right - 10, icon.bottom - 10, icon.right + 4, icon.bottom + 4);
        const bool darkBadge = c.DarkAt(badge) >= 0.5f;
        c.Circle((badge.left + badge.right) / 2, (badge.top + badge.bottom) / 2, 7,
                 darkBadge ? D2D1::ColorF(1, 1, 1, 0.97f) : D2D1::ColorF(0.1f, 0.1f, 0.12f, 0.97f));
        c.Glyph(L"\uE74F", badge, 7.5f, t.text);
    }
    hits_.push_back({D2D1::RectF(icon.left - 4, icon.top - 4, icon.right + 4, icon.bottom + 4), mid});
    const float left = icon.right + 12;
    c.Text(a.name, D2D1::RectF(left, cy - 21, w - kPad - 44, cy - 3), 12.5f, a.active ? t.text : t.subtext,
           a.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    c.Text(a.muted ? Tr(L"Muted") : std::to_wstring(a.volume) + L"%", D2D1::RectF(w - kPad - 60, cy - 21, w - kPad, cy - 3), 11, t.subtext,
           DWRITE_FONT_WEIGHT_NORMAL, 2);
    // A thin line with a knob, as on the Windows taskbar's mixer.
    appTracks_[size_t(idx)] = PaintThinSlider(c, t, sid, left, w - kPad, cy + 9, a.volume, a.muted);
}

D2D1_RECT_F ControlCenter::PaintThinSlider(Canvas& c, const Theme& t, const std::wstring& sid, float left, float right, float ty, int value, bool dim)
{
    const float knob = 7;
    const D2D1_RECT_F track = D2D1::RectF(left + knob, ty - 2, right - knob, ty + 2);
    const float hv = Hover(c, sid, hover_ == sid || dragging_ == sid);
    c.Fill(track, 2, Alpha(t.text, 0.18f + 0.04f * hv));
    const float k = float(std::clamp(value, 0, 100)) / 100.f, kx = track.left + (track.right - track.left) * k;
    c.Fill(D2D1::RectF(track.left, track.top, kx, track.bottom), 2, dim ? Alpha(t.text, 0.4f) : Alpha(t.text, 0.85f));
    const bool halo = c.halo;
    c.halo = false;
    c.Circle(kx, ty + 0.6f, knob + 0.5f + hv, D2D1::ColorF(0, 0, 0, 0.16f));
    c.Circle(kx, ty, knob + hv, D2D1::ColorF(1, 1, 1, 0.98f));
    c.halo = halo;
    hits_.push_back({D2D1::RectF(track.left - 4, track.top - 8, track.right + 4, track.bottom + 8), sid});
    return track;
}

void ControlCenter::PaintDisplayRow(Canvas& c, const Theme& t, const DisplayBrightness& d, int idx, float w, float y)
{
    const std::wstring sid = L"mon:" + std::to_wstring(idx);
    const float cy = y + kAppRowH / 2;
    const D2D1_RECT_F icon = D2D1::RectF(kPad, cy - 13, kPad + 26, cy + 13);
    c.Fill(icon, 8, Alpha(t.text, 0.12f));
    c.Glyph(d.internal ? L"\uE770" : L"\uE7F4", icon, 13.5f, t.text);
    const float left = icon.right + 12;
    const std::wstring title = private_ ? TrFormat(L"Display %d", idx + 1) : d.name;
    if (d.brightness < 0) { // listed so it is not missed, with why it cannot be set
        c.Text(title, D2D1::RectF(left, cy - 21, w - kPad - 90, cy - 3), 12.5f, Alpha(t.text, 0.6f),
               d.primary ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        c.Text(Tr(L"Not adjustable"), D2D1::RectF(w - kPad - 90, cy - 21, w - kPad, cy - 3), 11, t.faint, DWRITE_FONT_WEIGHT_NORMAL, 2);
        c.Text(Tr(L"DDC/CI is off in the monitor's menu, or not supported"), D2D1::RectF(left, cy + 1, w - kPad, cy + 17), 11, t.faint);
        return;
    }
    c.Text(title, D2D1::RectF(left, cy - 21, w - kPad - 44, cy - 3), 12.5f, t.text, d.primary ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const int level = std::clamp(d.brightness, 0, 100);
    c.Text(std::to_wstring(level) + L"%", D2D1::RectF(w - kPad - 60, cy - 21, w - kPad, cy - 3), 11, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    monTracks_[size_t(idx)] = PaintThinSlider(c, t, sid, left, w - kPad, cy + 9, level, false);
}

void ControlCenter::PaintDisplays(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    const float right = PaintHeader(c, t, card, Tr(L"Displays"), false, L"");
    const D2D1_RECT_F rescan = D2D1::RectF(right - 30, card.top + kHeader / 2 - 15, right, card.top + kHeader / 2 + 15);
    const float rh = Hover(c, L"disprefresh", hover_ == L"disprefresh");
    if (rh > 0.001f)
        c.Fill(rescan, 15, Alpha(t.hover, rh));
    c.Glyph(!brightRead_ ? L"\uE895" : L"\uE72C", rescan, 12, t.subtext);
    hits_.push_back({rescan, L"disprefresh"});

    float y = card.top + kHeader;
    monTracks_.assign(brightDisplays_.size(), D2D1_RECT_F{});
    if (brightDisplays_.empty()) {
        c.Text(brightRead_ ? Tr(L"No adjustable displays found") : Tr(L"Reading…"), D2D1::RectF(kPad, y, w - kPad, y + kAppRowH), 13, t.subtext,
               DWRITE_FONT_WEIGHT_NORMAL, 1);
        y += kAppRowH;
    }
    const int rows = std::clamp(int((card.bottom - y - kFooter - 6) / kAppRowH), 1, kListRows);
    y = PaintList(c, t, List::BrightDisplays, y, int(brightDisplays_.size()), kAppRowH, rows, -1,
                  [&](int i, float ry) { PaintDisplayRow(c, t, brightDisplays_[size_t(i)], i, w, ry); });
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"dispsettings", Tr(L"Display settings"), kPad - 4, w - kPad + 4, y, 0);
}

// The sound output, after the Windows taskbar's: the playback devices (a
// tick on the default one) and below, the volume mixer, one slider per app.
void ControlCenter::PaintSound(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    PaintHeader(c, t, card, Tr(L"Sound output"), false, L"");
    float y = card.top + kHeader;
    auto message = [&](const wchar_t* text, float h) {
        c.Text(text, D2D1::RectF(kPad, y, w - kPad, y + h), 13, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1);
        y += h;
    };
    // Glass shorter than the page (a small work area): the two lists give up rows, the longer first.
    int outRows = std::clamp(int(outputs_.size()), 1, kListRows), appRows = std::clamp(int(apps_.size()), 1, kListRows);
    const float room = card.bottom - y - kSection - kFooter - 6;
    while ((outRows > 1 || appRows > 1) && float(outRows) * kRowH + float(appRows) * kAppRowH > room)
        --(outRows > appRows ? outRows : appRows); // even: the mixer gives first
    if (outputs_.empty())
        message(audioRead_ ? Tr(L"No output device") : Tr(L"Reading…"), kRowH);
    const auto current = std::ranges::find_if(outputs_, [](const AudioOutput& o) { return o.isDefault; });
    y = PaintList(c, t, List::Outputs, y, int(outputs_.size()), kRowH, outRows, current == outputs_.end() ? -1 : int(current - outputs_.begin()),
                  [&](int i, float ry) { PaintSoundOutputRow(c, t, outputs_[size_t(i)], i, w, ry); });

    // The volume mixer.
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    c.Text(Tr(L"Volume mixer"), D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), 12, t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    y += kSection;
    appTracks_.assign(apps_.size(), D2D1_RECT_F{});
    if (apps_.empty())
        message(audioRead_ ? Tr(L"No apps are playing sound") : Tr(L"Reading…"), kAppRowH);
    y = PaintList(c, t, List::Apps, y, int(apps_.size()), kAppRowH, appRows, -1, [&](int i, float ry) { PaintSoundAppRow(c, t, apps_[size_t(i)], i, w, ry); });
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"soundsettings", Tr(L"More sound settings"), kPad - 4, w / 2 + 10, y, 0);
    Link(c, t, L"mixer", Tr(L"Volume mixer settings"), w / 2 + 18, w - kPad + 4, y, 2);
}

void ControlCenter::PaintCastDisplayRow(Canvas& c, const Theme& t, const WirelessDisplay& d, int idx, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"disp:" + std::to_wstring(idx);
    const bool on = d.id == projecting_, busy = d.id == connecting_;
    const float hv = Hover(c, id, hover_ == id || (hover_ == L"castoff" && on));
    if (hv > 0.001f)
        c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == id ? t.press : t.hover, hv));
    const float cy = (row.top + row.bottom) / 2;
    const D2D1_RECT_F disc = D2D1::RectF(row.left + 8, cy - 14, row.left + 36, cy + 14);
    c.Circle((disc.left + disc.right) / 2, cy, 14, on ? t.accent : Alpha(t.text, 0.14f));
    const bool halo = c.halo;
    c.halo = false;
    c.Glyph(L"\uE7F4", disc, 12, on ? D2D1::ColorF(1, 1, 1, 0.98f) : t.text);
    c.halo = halo;
    const std::wstring name = private_ ? TrFormat(L"Wireless display %d", idx + 1) : d.name;
    c.Text(name, D2D1::RectF(disc.right + 10, row.top, row.right - 96, row.bottom), 13.5f, t.text,
           on ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const float r = row.right - 12;
    if (busy) {
        c.Text(Tr(L"Connecting…"), D2D1::RectF(r - 90, row.top, r, row.bottom), 12, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    } else if (on && hv > 0.05f) {
        const std::wstring label = Tr(L"Disconnect");
        const float bw = c.TextWidth(label, 12) + 24;
        const D2D1_RECT_F b = D2D1::RectF(r - bw, cy - 14, r, cy + 14);
        c.BeginGroup(hv, 1, (b.left + b.right) / 2, cy);
        c.Fill(b, 14, Alpha(hover_ == L"castoff" ? t.press : t.hover, 1.4f));
        c.Text(label, b, 12, t.text, DWRITE_FONT_WEIGHT_NORMAL, 1);
        c.EndGroup();
        hits_.push_back({b, L"castoff"});
    } else if (on) {
        c.Text(Tr(L"Connected"), D2D1::RectF(r - 80, row.top, r, row.bottom), 12, t.accent, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    } else if (hv > 0.05f) {
        c.Text(Tr(L"Connect"), D2D1::RectF(r - 80, row.top, r, row.bottom), 12, Alpha(t.subtext, hv), DWRITE_FONT_WEIGHT_NORMAL, 2);
    }
    hits_.push_back({row, id});
}

void ControlCenter::PaintCastModes(Canvas& c, const Theme& t, float w, float y)
{
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    c.Text(Tr(L"Projection mode"), D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), 12, t.subtext, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (monitors_ < 2)
        c.Text(Tr(L"Only one display is connected"), D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), 11, t.faint, DWRITE_FONT_WEIGHT_NORMAL, 2);
    y += kSection;
    const ProjectionMode modes[4] = {ProjectionMode::Internal, ProjectionMode::Clone, ProjectionMode::Extend, ProjectionMode::External};
    const wchar_t* labels[4] = {Tr(L"PC screen only"), Tr(L"Duplicate"), Tr(L"Extend"), Tr(L"Second screen only")};
    const float tg = 8, tw = (w - 2 * kPad - 3 * tg) / 4;
    for (int i = 0; i < 4; ++i) {
        const D2D1_RECT_F tile = D2D1::RectF(kPad + float(i) * (tw + tg), y + 4, kPad + float(i) * (tw + tg) + tw, y + kModeH - 8);
        const bool cur = modes[i] == mode_, usable = monitors_ >= 2 || cur;
        const std::wstring id = L"mode:" + std::to_wstring(i);
        const float hv = usable ? Hover(c, id, hover_ == id) : 0.f;
        c.Fill(tile, 14, cur ? t.accent : pressed_ == id ? t.press : Alpha(t.text, 0.07f + 0.07f * hv));
        const D2D1_COLOR_F ink = cur ? D2D1::ColorF(1, 1, 1, 0.98f) : usable ? t.text : Alpha(t.text, 0.42f);
        const bool halo = c.halo;
        c.halo = !cur;
        ModePicture(c, modes[i], (tile.left + tile.right) / 2, tile.top + 22, ink);
        c.Text(labels[i], D2D1::RectF(tile.left + 2, tile.top + 36, tile.right - 2, tile.bottom - 4), 11, ink,
               cur ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, 1);
        c.halo = halo;
        if (usable && !cur)
            hits_.push_back({tile, id});
    }
}

// Casting, after the Windows taskbar's cast panel: the wireless displays in
// range, then Win+P's projection modes.
void ControlCenter::PaintCast(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    const float right = PaintHeader(c, t, card, Tr(L"Cast"), false, L"");
    const bool searching = finder_.Searching();
    const D2D1_RECT_F rescan = D2D1::RectF(right - 30, card.top + kHeader / 2 - 15, right, card.top + kHeader / 2 + 15);
    const float rh = Hover(c, L"castscan", hover_ == L"castscan");
    if (rh > 0.001f)
        c.Fill(rescan, 15, Alpha(t.hover, rh));
    c.Glyph(searching ? L"\uE895" : L"\uE72C", rescan, 12, t.subtext);
    hits_.push_back({rescan, L"castscan"});

    float y = card.top + kHeader;
    if (displays_.empty()) {
        c.Text(searching ? Tr(L"Searching for wireless displays…") : Tr(L"No wireless displays found"), D2D1::RectF(kPad, y, w - kPad, y + kRowH), 13,
               t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1);
        y += kRowH;
    }
    const int rows = std::clamp(int((card.bottom - y - kSection - kModeH - kFooter - 6) / kRowH), 1, kListRows);
    const auto shown = std::ranges::find_if(displays_, [&](const WirelessDisplay& d) { return d.id == projecting_; });
    y = PaintList(c, t, List::Displays, y, int(displays_.size()), kRowH, rows, shown == displays_.end() ? -1 : int(shown - displays_.begin()),
                  [&](int i, float ry) { PaintCastDisplayRow(c, t, displays_[size_t(i)], i, w, ry); });
    PaintCastModes(c, t, w, y);
    y += kSection + kModeH;
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    Link(c, t, L"castproject", Tr(L"Project to this PC"), kPad - 4, w / 2 + 10, y, 0);
    Link(c, t, L"castpanel", Tr(L"System cast panel"), w / 2 + 18, w - kPad + 4, y, 2);
}

std::wstring WifiTileSubtitle(const SystemStatus& status, bool radiosRead, bool wifiPresent, bool wifiOn, bool privateMode)
{
    bool hasWired = status.links.empty() && status.connected && !status.wifi;
    bool hasWifi = status.links.empty() && status.connected && status.wifi;
    std::wstring wifiName = hasWifi ? status.network : L"";
    for (const auto& l : status.links) {
        if (l.kind == NetworkLink::Kind::Wifi) {
            hasWifi = true;
            wifiName = wifiName.empty() ? (l.network.empty() ? l.alias : l.network) : wifiName;
        } else
            hasWired = true;
    }
    if (radiosRead && (!wifiPresent || !wifiOn))
        return Tr(!wifiPresent ? (hasWired ? L"Ethernet" : L"No Wi-Fi adapter") : (hasWired ? L"Off · Ethernet" : L"Off"));
    std::wstring wifiLabel = privateMode ? std::wstring(Tr(L"Connected")) : std::move(wifiName);
    if (hasWired && hasWifi)
        return TrFormat(L"Ethernet · %s", wifiLabel.c_str());
    return hasWifi ? wifiLabel : Tr(hasWired ? L"Ethernet" : L"Not connected");
}

void ControlCenter::PaintWifiLocationPrompt(Canvas& c, const Theme& t, float w, float& y)
{
    c.Text(Tr(L"Location access is needed to list Wi-Fi networks"), D2D1::RectF(kPad, y, w - kPad, y + kRowH), 12.5f, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1,
           true);
    y += kRowH;
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    if (float hv = Hover(c, L"locsettings", hover_ == L"locsettings"); hv > 0.001f)
        c.Fill(row, (row.bottom - row.top) / 2, Alpha(pressed_ == L"locsettings" ? t.press : t.hover, hv));
    c.Text(Tr(L"Open location settings"), D2D1::RectF(row.left + 12, row.top, row.right - 12, row.bottom), 13, t.accent, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    hits_.push_back({row, L"locsettings"});
    y += kRowH;
}

void ControlCenter::PaintWifiEmpty(Canvas& c, const Theme& t, float w, float& y)
{
    auto message = [&](const wchar_t* text) {
        c.Text(text, D2D1::RectF(kPad, y, w - kPad, y + kRowH), 13, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 1);
        y += kRowH;
    };
    if (radiosRead_ && !radios_.wifiOn)
        message(Tr(L"Wi-Fi is off"));
    else if (!scanned_)
        message(Tr(L"Searching for networks…"));
    else if (wifiStatus_ == WifiListStatus::AccessDenied)
        PaintWifiLocationPrompt(c, t, w, y);
    else
        message(Tr(wifiStatus_ == WifiListStatus::Error ? L"Could not read Wi-Fi networks" : L"No Wi-Fi networks found"));
}

float ControlCenter::PaintList(Canvas& c, const Theme& t, List list, float y, int n, float rowH, int visible, int active,
                               const std::function<void(int, float)>& row, int grown, float grownH)
{
    ListScroll& s = lists_[size_t(list)];
    if (grown < 0 || grown >= n)
        grown = -1, grownH = 0;
    const float viewH = float(std::clamp(n, 0, visible)) * rowH + grownH, bottom = y + viewH, contentH = float(std::max(n, 0)) * rowH + grownH;
    s.Fit(contentH, viewH);
    listRooms_[size_t(list)] = D2D1::RectF(0, y, kW, bottom);
    if (n <= 0)
        return y;
    if (std::exchange(listReveal_[size_t(list)], false)) {
        if (const int shown = grown >= 0 ? grown : active; shown >= 0)
            s.Reveal(float(shown) * rowH, float(shown + 1) * rowH + (shown == grown ? grownH : 0));
        s.Flash(c.now); // more than it shows: say so as the page opens
    }
    if (s.Step(c.now))
        c.Continue(), listMoved_ = true;

    const size_t firstHit = hits_.size();
    const bool scrolls = s.Scrolls();
    if (scrolls) {
        // Clipped to the room; an end fades as far as there is more past it.
        const float top = s.TopFade() / viewH, end = s.BottomFade() / viewH;
        const std::array<D2D1_GRADIENT_STOP, 4> stops = {{{0, D2D1::ColorF(0, 0, 0, top > 0 ? 0.f : 1.f)},
                                                          {top, D2D1::ColorF(0, 0, 0, 1)},
                                                          {1 - end, D2D1::ColorF(0, 0, 0, 1)},
                                                          {1, D2D1::ColorF(0, 0, 0, end > 0 ? 0.f : 1.f)}}};
        c.BeginFade(D2D1::Point2F(0, y), D2D1::Point2F(0, bottom), stops, D2D1::RectF(0, y, kW, bottom));
    }
    for (int i = 0; i < n; ++i) {
        const float top = float(i) * rowH + (grown >= 0 && i > grown ? grownH : 0), h = rowH + (i == grown ? grownH : 0);
        if (const float ry = y + top - s.Offset(); ry + h > y && ry < bottom)
            row(i, ry);
    }
    if (scrolls)
        c.EndFade();
    // A row scrolled half out is clickable only where it shows.
    for (size_t i = firstHit; i < hits_.size(); ++i) {
        D2D1_RECT_F& r = hits_[i].rect;
        r.top = std::max(r.top, y), r.bottom = std::min(r.bottom, bottom);
    }
    hits_.erase(std::remove_if(hits_.begin() + std::ptrdiff_t(firstHit), hits_.end(), [](const Hit& h) { return h.rect.bottom <= h.rect.top; }), hits_.end());

    if (const float a = s.ScrollerAlpha(c.now); a > 0.001f) {
        c.Continue(); // until it has faded
        const float track = viewH - 2 * kScrollerInset, th = std::max(kScrollerMinH, track * viewH / contentH);
        const float ty = y + kScrollerInset + (track - th) * (s.Max() > 0 ? s.Offset() / s.Max() : 0);
        const bool halo = c.halo;
        c.halo = false;
        c.Fill(D2D1::RectF(kW - kScrollerInset - kScrollerW, ty, kW - kScrollerInset, ty + th), kScrollerW / 2,
               D2D1::ColorF(t.text.r, t.text.g, t.text.b, t.text.a * 0.34f * a));
        c.halo = halo;
    }
    return bottom;
}

// Rows glide under a still pointer: what it is over changes without a mouse move.
void ControlCenter::RehoverAfterScroll()
{
    POINT p;
    if (!std::exchange(listMoved_, false) || !tracking_ || !dragging_.empty() || !GetCursorPos(&p))
        return;
    if (std::wstring h = HitAt(surface_.ScreenToContent(p)); h != hover_)
        hover_ = std::move(h), surface_.Invalidate();
}

} // namespace atrium
