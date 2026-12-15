#include "ui/control_center.h"
#include "design_tokens.h"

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
using control::kLeadW;
using control::kLeadX;
using control::kPad;
using control::kRowH;
using control::kTextX;
using control::kTopH;
using control::kW;

constexpr float kScrollerInset = design::kSpaceXs, kScrollerMinH = design::kRowXs;

using kit::Alpha;

// Signal as the bar's three-step Wi-Fi symbol, in the 18 DIP from x.
void Bars(Canvas& c, float x, float cy, int signal, D2D1_COLOR_F ink) { c.WifiFan(x + 8, cy, 12, WifiSteps(signal), ink); }

// Win+P's pictures: two screens, which of them shows the desktop and how.
void ModePicture(Canvas& c, ProjectionMode m, float cx, float cy, D2D1_COLOR_F ink, D2D1_COLOR_F off)
{
    const float sw = 17, sh = 12, gap = m == ProjectionMode::Extend ? 0.f : 5.f;
    const D2D1_RECT_F a = D2D1::RectF(cx - gap / 2 - sw, cy - sh / 2, cx - gap / 2, cy + sh / 2);
    const D2D1_RECT_F b = D2D1::RectF(cx + gap / 2, cy - sh / 2, cx + gap / 2 + sw, cy + sh / 2);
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

void ControlCenter::PaintMainConnections(Canvas& c, const Theme& t, D2D1_RECT_F conn, float modR)
{
    auto row = [&](int i, const std::wstring& id, std::optional<Icon> icon, const std::wstring& title, const std::wstring& sub, bool on, bool avail) {
        // The row's plate sits 8 DIP in from every side of the module it borders, concentric with its corners;
        // the two plates sit 4 DIP apart.
        constexpr float kInset = design::kSpaceS, kBetween = design::kSpaceXs;
        const float rh = (kTopH - 2 * kInset - kBetween) / 2, y0 = conn.top + kInset + float(i) * (rh + kBetween), cy = y0 + rh / 2;
        const std::wstring page = id + L"-page";
        const D2D1_RECT_F text = D2D1::RectF(conn.left + kInset, y0, conn.right - kInset, y0 + rh);
        const kit::State ts = states_.Of(c, page, hover_ == page, pressed_ == page);
        c.Fill(text, std::max(modR - kInset, design::kRadiusConcentricMin), kit::Plate(t, ts));
        hits_.push_back({text, page});
        const D2D1_RECT_F disc = D2D1::RectF(conn.left + kLeadX - kLeadW / 2, cy - kLeadW / 2, conn.left + kLeadX + kLeadW / 2, cy + kLeadW / 2);
        const D2D1_POINT_2F centre = D2D1::Point2F((disc.left + disc.right) / 2, cy);
        kit::State ds = states_.Of(c, id, hover_ == id, pressed_ == id);
        ds.disabled = !avail;
        if (id == L"wifi") {
            const D2D1_COLOR_F litBg = kit::Mix(kit::Mix(t.accent, D2D1::ColorF(1, 1, 1, 1), 0.08f * ds.hover), D2D1::ColorF(0, 0, 0, 1), 0.15f * ds.press);
            const D2D1_COLOR_F bg = ds.disabled ? t.card : on ? litBg : kit::Mix(kit::Mix(t.card, t.cardHot, ds.hover), t.press, ds.press);
            c.Circle(centre.x, centre.y, kLeadW / 2, bg);
            const bool halo = c.halo;
            c.halo = false;
            const float k = kit::PressScale(ds.press);
            c.BeginGroup(1, k, centre.x, centre.y);
            c.WifiFan(centre.x, centre.y, 13, 3, on ? t.accentText : avail ? t.text : t.faint);
            c.EndGroup();
            c.halo = halo;
        } else {
            kit::IconButton(c, t, centre, kLeadW, *icon, on ? kit::Style::Accent : kit::Style::Tinted, ds);
        }
        if (avail)
            hits_.push_back({disc, id});
        c.Text(title, D2D1::RectF(conn.left + kTextX, cy - 18, conn.right - kPad, cy), design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(sub, D2D1::RectF(conn.left + kTextX, cy, conn.right - kPad, cy + 18), design::kTypeFootnote, t.subtext);
    };
    const std::wstring wifiSub = WifiTileSubtitle(status_, radiosRead_, radios_.wifiPresent, radios_.wifiOn, private_);
    const bool wifiOn = radiosRead_ ? radios_.wifiOn : status_.wifi && status_.connected;
    row(0, L"wifi", std::nullopt, L"Wi-Fi", wifiSub, wifiOn, !radiosRead_ || radios_.wifiPresent);
    const int connected = int(std::count_if(devices_.begin(), devices_.end(), [](const BluetoothDevice& d) { return d.connected; }));
    const std::wstring btSub = !radiosRead_       ? L"…" :
                               !radios_.btPresent ? Tr(L"Unavailable") :
                               !radios_.btOn      ? Tr(L"Off") :
                               connected          ? TrFormat(L"%d devices connected", connected) :
                                                    Tr(L"On");
    row(1, L"bt", Icon::Bluetooth, Tr(L"Bluetooth"), btSub, radios_.btOn, radios_.btPresent);
}

void ControlCenter::PaintMainBattery(Canvas& c, const Theme& t, D2D1_RECT_F batt, float modR)
{
    const kit::State bs = states_.Of(c, L"battery", hover_ == L"battery", pressed_ == L"battery");
    c.Fill(batt, modR, kit::Plate(t, bs));
    // The level's ring keeps its size (a reading, not a symbol); the power symbol is as large as the modules'.
    const float cx = batt.left + kLeadX, cy = (batt.top + batt.bottom) / 2, tx = batt.left + kTextX;
    if (status_.battery) {
        const int pct = std::clamp(status_.batteryPercent, 0, 100);
        const D2D1_COLOR_F level = status_.charging ? kit::Argb(design::kColorGreen) : pct <= 20 ? kit::Red(t) : t.text;
        kit::Ring(c, t, D2D1::Point2F(cx, cy), 15, float(pct) / 100.f, level);
        if (status_.charging)
            c.Icon(Icon::Bolt, D2D1::RectF(cx - 12, cy - 12, cx + 12, cy + 12), kIconSm, t.text);
        const std::wstring state = status_.charging            ? (pct >= 100 ? Tr(L"Fully charged") : Tr(L"Charging")) :
                                   status_.batteryMinutes >= 0 ? (status_.batteryMinutes >= 60 ? TrFormat(L"%d hours left", status_.batteryMinutes / 60) :
                                                                                                 TrFormat(L"%d minutes left", status_.batteryMinutes)) :
                                                                 std::wstring(Tr(L"On battery"));
        c.Text(std::to_wstring(pct) + L"%", D2D1::RectF(tx, cy - 18, batt.right - kPad, cy + 1), design::kTypeHeadline, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(state, D2D1::RectF(tx, cy + 1, batt.right - kPad, cy + 18), design::kTypeFootnote, t.subtext);
    } else {
        c.Icon(Icon::Bolt, D2D1::RectF(cx - 24, cy - 24, cx + 24, cy + 24), kIconLg, t.text);
        c.Text(Tr(L"Power"), D2D1::RectF(tx, cy - 18, batt.right - kPad, cy + 1), design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(Tr(L"Plugged in"), D2D1::RectF(tx, cy + 1, batt.right - kPad, cy + 18), design::kTypeFootnote, t.subtext);
    }
    hits_.push_back({batt, L"battery"});
}

void ControlCenter::PaintMainCast(Canvas& c, const Theme& t, D2D1_RECT_F cast, float modR)
{
    const kit::State cs = states_.Of(c, L"cast", hover_ == L"cast", pressed_ == L"cast");
    c.Fill(cast, modR, kit::Plate(t, cs));
    const float cx = cast.left + kLeadX, cy = (cast.top + cast.bottom) / 2, tx = cast.left + kTextX;
    c.Icon(Icon::DeviceDesktop, D2D1::RectF(cx - 24, cy - 24, cx + 24, cy + 24), kIconLg, t.text);
    c.Text(Tr(L"Cast"), D2D1::RectF(tx, cy - 18, cast.right - kPad, cy + 1), design::kTypeBody, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(projecting_.empty() ? Tr(L"Wireless display") : Tr(L"Connected"), D2D1::RectF(tx, cy + 1, cast.right - kPad, cy + 18), design::kTypeFootnote,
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
    const float modR = std::min(radius_, design::kRadiusXl);
    if (c.panel)
        for (const ShapeDip& s : MainShapes())
            c.Fill(s.rect, s.radius, t.panel);

    PaintMainConnections(c, t, conn, modR);
    PaintMainBattery(c, t, batt, modR);
    PaintMainCast(c, t, cast, modR);
    PaintModules(c, t);

    const std::wstring brightText = CanSetBrightness() ? std::to_wstring(brightness_) + L"%" : brightness_ == -1 ? Tr(L"Not adjustable") : std::wstring();
    PaintSlider(c, t, bright, L"bright", Tr(L"Displays"), Icon::Sun, std::max(brightness_, 0), false, brightText, brightTrack_, CanSetBrightness());
    const std::wstring level = !status_.audio ? Tr(L"No output device") : status_.muted ? Tr(L"Muted") : std::to_wstring(status_.volume) + L"%";
    const Icon volIcon = !status_.audio || status_.muted ? Icon::Volume3 :
                         status_.volume < 34             ? Icon::Volume1 :
                         status_.volume < 67             ? Icon::Volume2 :
                                                           Icon::Volume;
    PaintSlider(c, t, sound, L"slider", Tr(L"Sound"), volIcon, status_.audio ? status_.volume : 0, status_.muted, level, volumeTrack_);
    PaintModuleTip(c, t); // over the rest
}

void ControlCenter::PaintSlider(Canvas& c, const Theme& t, D2D1_RECT_F card, const std::wstring& id, const std::wstring& title, Icon icon, int value, bool dim,
                                const std::wstring& right, D2D1_RECT_F& track, bool enabled)
{
    const float barH = design::kControlSliderLevelBar;
    track = D2D1::RectF(card.left + kPad, card.bottom - kPad - barH, card.right - kPad, card.bottom - kPad);
    if (!enabled) {
        c.Text(title, D2D1::RectF(card.left + kPad, card.top + kPad, card.right - 130, card.top + kPad + design::kTypeBodyLine), design::kTypeBody, t.faint,
               DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(right, D2D1::RectF(card.right - 130, card.top + kPad, card.right - kPad, card.top + kPad + design::kTypeBodyLine), design::kTypeFootnote,
               t.faint, DWRITE_FONT_WEIGHT_NORMAL, 2);
        kit::State s{};
        s.disabled = true;
        kit::LevelBar(c, t, track, 0.f, icon, false, s);
        return;
    }
    c.Text(title, D2D1::RectF(card.left + kPad, card.top + kPad, card.right - 130, card.top + kPad + design::kTypeBodyLine), design::kTypeBody, t.text,
           DWRITE_FONT_WEIGHT_SEMI_BOLD);
    // Sound opens its output/mixer page; Displays opens per-monitor brightness when > 1 adjustable display is present.
    const std::wstring subpage = id == L"slider"                                 ? std::wstring(L"sound-page") :
                                 (id == L"bright" && brightDisplays_.size() > 1) ? std::wstring(L"display-page") :
                                                                                   std::wstring();
    const bool more = !subpage.empty();
    c.Text(right, D2D1::RectF(card.right - 130, card.top + kPad, card.right - kPad - (more ? 32 : 0), card.top + kPad + design::kTypeBodyLine),
           design::kTypeFootnote, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    if (more) {
        const float d = design::kControlIconButtonSmall;
        const D2D1_RECT_F chev = D2D1::RectF(card.right - kPad - d, card.top + kPad - 2, card.right - kPad, card.top + kPad - 2 + d);
        const kit::State ms = states_.Of(c, subpage, hover_ == subpage, pressed_ == subpage);
        kit::IconButton(c, t, D2D1::Point2F((chev.left + chev.right) / 2, (chev.top + chev.bottom) / 2), d, Icon::ChevronRight, kit::Style::Tinted, ms);
        hits_.push_back({D2D1::RectF(card.left, card.top, card.right, chev.bottom), subpage});
    }
    const kit::State s = states_.Of(c, id, hover_ == id || dragging_ == id, dragging_ == id);
    kit::LevelBar(c, t, track, float(std::clamp(value, 0, 100)) / 100.f, icon, dim, s);
    if (id == L"slider")
        hits_.push_back({D2D1::RectF(track.left, track.top - 4, track.left + barH + 2, track.bottom + 4), L"mute"});
    hits_.push_back({D2D1::RectF(track.left - 4, track.top - 8, track.right + 4, track.bottom + 8), id});
}

float ControlCenter::PaintHeader(Canvas& c, const Theme& t, D2D1_RECT_F card, const std::wstring& title, bool on, const std::wstring& toggleId)
{
    const float cy = card.top + kHeader / 2;
    float titleLeft = card.left + design::kSpaceL;
    if (!alone_) { // a page alone has no rest to go back to
        const float d = design::kControlIconButtonStandard;
        const D2D1_RECT_F back = D2D1::RectF(card.left + kPad, cy - d / 2, card.left + kPad + d, cy + d / 2);
        const kit::State bs = states_.Of(c, L"back", hover_ == L"back", pressed_ == L"back");
        kit::IconButton(c, t, D2D1::Point2F((back.left + back.right) / 2, cy), d, Icon::ChevronLeft, kit::Style::Plain, bs);
        hits_.push_back({back, L"back"});
        titleLeft = back.right + design::kSpaceS;
    }
    c.Text(title, D2D1::RectF(titleLeft, cy - 12, card.right - 120, cy + 12), design::kTypeHeadline, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Line(card.left + design::kSpaceL, card.top + kHeader, card.right - design::kSpaceL, card.top + kHeader, t.divider);
    if (toggleId.empty())
        return card.right - kPad;
    const D2D1_RECT_F sw = D2D1::RectF(card.right - design::kSpaceL - design::kControlSwitchWidth, cy - design::kControlSwitchHeight / 2,
                                       card.right - design::kSpaceL, cy + design::kControlSwitchHeight / 2);
    const kit::State ss = states_.Of(c, toggleId, hover_ == toggleId, pressed_ == toggleId);
    kit::Switch(c, t, D2D1::Point2F(sw.left, sw.top), states_.Hover(c, toggleId + L"#on", on), ss);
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
        kit::Card(c, t, D2D1::RectF(row.left, row.top, row.right, y + kRowH + openH - 2), design::kRadiusL);
    kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    s.selected = n.connected;
    const kit::RowParts parts = kit::Row(c, t, row, (row.bottom - row.top) / 2, {}, s);
    const float cy = (row.top + row.bottom) / 2;
    const bool halo = c.halo;
    if (n.connected)
        c.halo = false;
    Bars(c, (parts.lead.left + parts.lead.right) / 2 - 8, cy, n.signal, n.connected ? t.accentText : t.text);
    const std::wstring ssid = private_ ? L"Wi-Fi " + std::to_wstring(idx + 1) : n.ssid;
    const float tx = parts.lead.right + design::kControlRowTextGap;
    c.Text(ssid, D2D1::RectF(tx, row.top, row.right - 110, row.bottom), design::kTypeBody, n.connected ? t.accentText : t.text,
           n.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const float right = parts.trailRight;
    if (n.secured)
        c.Icon(Icon::Lock, D2D1::RectF(row.right - 112, row.top, row.right - 92, row.bottom), kIconSm, n.connected ? t.accentText : t.faint);
    if (joining) {
        const std::wstring label = Tr(L"Connecting…");
        const float lw = c.TextWidth(label, design::kTypeFootnote);
        kit::Activity(c, t, D2D1::Point2F(right - lw - design::kSpaceS - design::kControlActivitySmall / 2, cy), design::kControlActivitySmall, pageMs_);
        c.Text(label, D2D1::RectF(right - lw - 2, row.top, right, row.bottom), design::kTypeFootnote, n.connected ? t.accentText : t.subtext,
               DWRITE_FONT_WEIGHT_NORMAL, 2);
    } else if (n.connected)
        c.Text(Tr(L"Connected"), D2D1::RectF(right - 80, row.top, right, row.bottom), design::kTypeFootnote, t.accentText, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    else if (!open && s.hover > 0.05f)
        c.Text(WifiJoinKind(n) == WifiJoin::Password ? Tr(L"Enter password…") : Tr(L"Connect"), D2D1::RectF(right - 90, row.top, right, row.bottom),
               design::kTypeFootnote, Alpha(t.subtext, s.hover), DWRITE_FONT_WEIGHT_NORMAL, 2);
    c.halo = halo;
    hits_.push_back({row, id});
    if (open)
        PaintWifiOpen(c, t, n, D2D1::RectF(row.left, y + kRowH - 2, row.right, y + kRowH - 2 + openH));
}

// A button on the open row, its right edge at `right`; returns its left edge.
float ControlCenter::Button(Canvas& c, const Theme& t, const std::wstring& id, const std::wstring& label, float right, float cy, bool primary, bool enabled)
{
    const kit::Style style = primary ? kit::Style::Accent : kit::Style::Tinted;
    const float bw = kit::ButtonWidth(c, label, std::nullopt, false, style), bh = design::kControlButtonHeight;
    const D2D1_RECT_F b = D2D1::RectF(right - bw, cy - bh / 2, right, cy + bh / 2);
    kit::State s = enabled ? states_.Of(c, id, hover_ == id, pressed_ == id) : kit::State{};
    s.disabled = !enabled;
    kit::Button(c, t, b, label, std::nullopt, style, s);
    if (enabled)
        hits_.push_back({b, id});
    return b.left;
}

void ControlCenter::Check(Canvas& c, const Theme& t, const std::wstring& id, const std::wstring& label, float left, float cy, bool on)
{
    constexpr float kBox = design::kControlCheckboxSize;
    const kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    kit::Checkbox(c, t, D2D1::Point2F(left, cy - kBox / 2), on, s);
    const float tw = c.TextWidth(label, design::kTypeBody);
    const float textX = left + kBox + design::kSpaceS;
    c.Text(label, D2D1::RectF(textX, cy - 10, textX + tw + 4, cy + 10), design::kTypeBody, t.text);
    hits_.push_back({D2D1::RectF(left - 4, cy - 14, textX + tw + 4, cy + 14), id});
}

void ControlCenter::PaintWifiKey(Canvas& c, const Theme& t, D2D1_RECT_F field)
{
    const kit::State fs = states_.Of(c, L"w:field", hover_ == L"w:field", false);
    const kit::State es = states_.Of(c, L"w:show", hover_ == L"w:show", pressed_ == L"w:show");
    const kit::FieldText ft{wifiKey_, {}, Tr(L"Enter the network security key"), typing_, caretOn_, false, false, true, wifiKeyShown_};
    const kit::FieldParts parts = kit::Field(c, t, field, ft, false, fs, es);
    if (parts.reveal) {
        const D2D1_RECT_F eye = *parts.reveal;
        hits_.push_back({D2D1::RectF(eye.left - 4, eye.top - 4, eye.right + 4, eye.bottom + 4), L"w:show"});
    }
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
        c.Text(wifiError_, D2D1::RectF(room.left + 14, y - 2, room.right - 12, y + 18), design::kTypeFootnote, kit::Red(t), DWRITE_FONT_WEIGHT_SEMI_BOLD);
        y += 20;
    }
    const float cy = y + kRowH / 2, right = room.right - 12;
    if (joining) {
        kit::ActivityLabel(c, t, D2D1::RectF(room.left + 14, y, right, y + kRowH), Tr(L"Connecting…"), pageMs_);
    } else if (n.connected) {
        Button(c, t, L"w:forget", Tr(L"Forget"), Button(c, t, L"w:disconnect", Tr(L"Disconnect"), right, cy, true) - 8, cy, false);
    } else if (kind == WifiJoin::System) {
        c.Text(Tr(L"Signs in with an account"), D2D1::RectF(room.left + 14, y, right - 150, y + kRowH), design::kTypeFootnote, t.subtext);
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
        const float d = design::kControlIconButtonSmall, cy = card.top + kHeader / 2;
        const D2D1_RECT_F rescan = D2D1::RectF(swLeft - 12 - d, cy - d / 2, swLeft - 12, cy + d / 2);
        const D2D1_POINT_2F centre = D2D1::Point2F((rescan.left + rescan.right) / 2, cy);
        if (scanning_) {
            kit::Activity(c, t, centre, design::kControlActivitySmall, pageMs_);
        } else {
            const kit::State rs = states_.Of(c, L"rescan", hover_ == L"rescan", pressed_ == L"rescan");
            kit::IconButton(c, t, centre, d, Icon::RotateClockwise, kit::Style::Plain, rs);
            hits_.push_back({D2D1::RectF(rescan.left - 4, rescan.top - 4, rescan.right + 4, rescan.bottom + 4), L"rescan"});
        }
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
    static constexpr std::pair<BluetoothKind, Icon> kIcons[] = {
        {BluetoothKind::Headset, Icon::Headphones},     {BluetoothKind::Keyboard, Icon::Keyboard},  {BluetoothKind::Mouse, Icon::Mouse},
        {BluetoothKind::Gamepad, Icon::DeviceGamepad2}, {BluetoothKind::Phone, Icon::DeviceMobile}, {BluetoothKind::Pen, Icon::Pencil},
    };
    const auto* icon = std::ranges::find_if(kIcons, [&](const auto& g) { return g.first == d.kind; });
    kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    s.selected = d.connected;
    const kit::RowParts parts = kit::Row(c, t, row, (row.bottom - row.top) / 2, {icon == std::end(kIcons) ? Icon::Bluetooth : icon->second, {}, {}}, s);
    const float cy = (row.top + row.bottom) / 2, tx = parts.lead.right + design::kControlRowTextGap, right = parts.trailRight;
    const std::wstring name = private_ ? TrFormat(L"Bluetooth device %d", i + 1) : d.name;
    const auto busy = btBusy_.find(d.name);
    const std::wstring state = busy != btBusy_.end() ? (busy->second.first ? Tr(L"Connecting…") : Tr(L"Disconnecting…")) :
                               btFailed_ == d.name   ? Tr(L"Couldn't connect") :
                               !d.connected          ? Tr(L"Not connected") :
                               d.battery >= 0        ? TrFormat(L"Connected · %d%%", d.battery) :
                                                       Tr(L"Connected");
    const bool halo = c.halo;
    if (d.connected)
        c.halo = false;
    c.Text(name, D2D1::RectF(tx, cy - 17, right - 90, cy + 1), design::kTypeBody, d.connected ? t.accentText : t.text,
           d.connected ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    c.Text(state, D2D1::RectF(tx, cy, right - 90, cy + 16), design::kTypeCaption, d.connected ? t.accentText : t.subtext);
    // Audio devices connect and disconnect here; the rest show Settings' page for them.
    if (s.hover > 0.05f && busy == btBusy_.end()) {
        const std::wstring action = !d.audio ? Tr(L"Settings…") : d.connected ? Tr(L"Disconnect") : Tr(L"Connect");
        const float bw = kit::ButtonWidth(c, action, std::nullopt, true, kit::Style::Tinted), bh = design::kControlButtonHeightSmall;
        const D2D1_RECT_F b = D2D1::RectF(right - bw, cy - bh / 2, right, cy + bh / 2);
        c.BeginGroup(s.hover, 1, (b.left + b.right) / 2, cy);
        kit::Button(c, t, b, action, std::nullopt, kit::Style::Tinted, kit::State{0.f, s.press});
        c.EndGroup();
    }
    c.halo = halo;
    hits_.push_back({row, id});
}

void ControlCenter::PaintBluetooth(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    PaintHeader(c, t, card, Tr(L"Bluetooth"), radios_.btOn, L"bt");
    float y = card.top + kHeader;
    auto empty = [&](const wchar_t* text) {
        kit::EmptyState(c, t, D2D1::RectF(0, y, w, y + kRowH), {std::nullopt, text});
        y += kRowH;
    };
    if (radiosRead_ && !radios_.btPresent)
        empty(Tr(L"This PC has no Bluetooth"));
    else if (!radios_.btOn)
        empty(Tr(L"Bluetooth is off"));
    else if (devices_.empty()) {
        if (devicesRead_)
            empty(Tr(L"No paired devices"));
        else {
            kit::ActivityLabel(c, t, D2D1::RectF(0, y, w, y + kRowH), Tr(L"Reading devices…"), pageMs_);
            y += kRowH;
        }
    }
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
    const kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    c.Fill(b, (b.bottom - b.top) / 2, kit::Plate(t, s));
    c.Text(label, D2D1::RectF(b.left + 12, b.top, b.right - 12, b.bottom), design::kTypeFootnote, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, align);
    hits_.push_back({b, id});
}

void ControlCenter::PaintSoundOutputRow(Canvas& c, const Theme& t, const AudioOutput& o, int idx, float w, float y)
{
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const std::wstring id = L"out:" + std::to_wstring(idx);
    const Icon icon = o.kind == AudioOutput::Headphones ? Icon::Headphones : o.kind == AudioOutput::Display ? Icon::DeviceDesktop : Icon::DeviceSpeaker;
    kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    s.selected = o.isDefault;
    const kit::RowParts parts = kit::Row(c, t, row, (row.bottom - row.top) / 2, {icon, {}, {}}, s);
    const float cy = (row.top + row.bottom) / 2, tx = parts.lead.right + design::kControlRowTextGap;
    const float right = o.isDefault ? parts.trailRight - 24 : parts.trailRight;
    const bool halo = c.halo;
    if (o.isDefault)
        c.halo = false;
    const D2D1_COLOR_F ink = o.isDefault ? t.accentText : t.text;
    if (o.adapter.empty()) {
        c.Text(o.name, D2D1::RectF(tx, row.top, right, row.bottom), design::kTypeBody, ink,
               o.isDefault ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    } else {
        c.Text(o.name, D2D1::RectF(tx, cy - 17, right, cy + 1), design::kTypeBody, ink, o.isDefault ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        c.Text(o.adapter, D2D1::RectF(tx, cy, right, cy + 16), design::kTypeCaption, o.isDefault ? t.accentText : t.subtext);
    }
    if (o.isDefault)
        c.Icon(Icon::Check, D2D1::RectF(parts.trailRight - 22, row.top, parts.trailRight + 2, row.bottom), kIconSm, t.accentText);
    c.halo = halo;
    hits_.push_back({row, id});
}

void ControlCenter::PaintSoundAppRow(Canvas& c, const Theme& t, const AudioApp& a, int idx, float w, float y)
{
    const std::wstring sid = L"app:" + std::to_wstring(idx), mid = L"amute:" + std::to_wstring(idx);
    const float cy = y + kAppRowH / 2;
    // The icon mutes the app; dimmed with a struck speaker when muted.
    const D2D1_RECT_F icon = D2D1::RectF(kPad, cy - 13, kPad + 26, cy + 13);
    const D2D1_RECT_F mutePlate = D2D1::RectF(icon.left - 4, icon.top - 4, icon.right + 4, icon.bottom + 4);
    const kit::State ms = states_.Of(c, mid, hover_ == mid, pressed_ == mid);
    c.Fill(mutePlate, design::kRadiusS, kit::Plate(t, ms));
    if (!a.icon.Empty())
        c.Image(AudioAppCacheKey(a, int(std::lround(26.f * c.scale))), a.icon, icon, kit::DisabledContent(a.muted));
    else
        c.Icon(a.key == L"#system" ? Icon::DeviceSpeaker : Icon::AppWindow, icon, kIconSm, a.muted ? t.faint : t.text);
    if (a.muted) {
        const D2D1_RECT_F badge = D2D1::RectF(icon.right - 10, icon.bottom - 10, icon.right + 4, icon.bottom + 4);
        const bool darkBadge = c.DarkAt(badge) >= 0.5f;
        c.Circle((badge.left + badge.right) / 2, (badge.top + badge.bottom) / 2, 7, kit::PairColor(design::kColorSolid, darkBadge));
        c.Icon(Icon::Volume3, badge, kIconXs, t.text);
    }
    hits_.push_back({mutePlate, mid});
    const float left = icon.right + 12;
    c.Text(a.name, D2D1::RectF(left, cy - 21, w - kPad - 44, cy - 3), design::kTypeFootnote, a.active ? t.text : t.subtext,
           a.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    c.Text(a.muted ? Tr(L"Muted") : std::to_wstring(a.volume) + L"%", D2D1::RectF(w - kPad - 60, cy - 21, w - kPad, cy - 3), design::kTypeCaption, t.subtext,
           DWRITE_FONT_WEIGHT_NORMAL, 2);
    // A thin line with a knob, as on the Windows taskbar's mixer.
    appTracks_[size_t(idx)] = PaintThinSlider(c, t, sid, left, w - kPad, cy + 9, a.volume, a.muted);
}

D2D1_RECT_F ControlCenter::PaintThinSlider(Canvas& c, const Theme& t, const std::wstring& sid, float left, float right, float ty, int value, bool dim)
{
    const kit::State s = states_.Of(c, sid, hover_ == sid || dragging_ == sid, dragging_ == sid);
    const D2D1_RECT_F hit = kit::Slider(c, t, left, right, ty, float(std::clamp(value, 0, 100)) / 100.f, true, s, dim);
    hits_.push_back({hit, sid});
    constexpr float kKnob = design::kControlSliderKnob / 2;
    return D2D1::RectF(left + kKnob, hit.top, right - kKnob, hit.bottom);
}

void ControlCenter::PaintDisplayRow(Canvas& c, const Theme& t, const DisplayBrightness& d, int idx, float w, float y)
{
    const std::wstring sid = L"mon:" + std::to_wstring(idx);
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kAppRowH - 2);
    const float cy = y + kAppRowH / 2;
    kit::State s{};
    s.disabled = d.brightness < 0;
    const kit::RowParts parts = kit::Row(c, t, row, (row.bottom - row.top) / 2, {d.internal ? Icon::DeviceLaptop : Icon::DeviceDesktop, {}, {}}, s);
    const float left = parts.lead.right + design::kControlRowTextGap;
    const std::wstring title = private_ ? TrFormat(L"Display %d", idx + 1) : d.name;
    if (d.brightness < 0) { // listed so it is not missed, with why it cannot be set
        c.Text(title, D2D1::RectF(left, cy - 21, w - kPad - 90, cy - 3), design::kTypeBody, t.faint,
               d.primary ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
        c.Text(Tr(L"Not adjustable"), D2D1::RectF(w - kPad - 90, cy - 21, w - kPad, cy - 3), design::kTypeCaption, t.faint, DWRITE_FONT_WEIGHT_NORMAL, 2);
        c.Text(Tr(L"DDC/CI is off in the monitor's menu, or not supported"), D2D1::RectF(left, cy + 1, w - kPad, cy + 17), design::kTypeCaption, t.faint);
        return;
    }
    c.Text(title, D2D1::RectF(left, cy - 21, w - kPad - 44, cy - 3), design::kTypeBody, t.text,
           d.primary ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    const int level = std::clamp(d.brightness, 0, 100);
    c.Text(std::to_wstring(level) + L"%", D2D1::RectF(w - kPad - 60, cy - 21, w - kPad, cy - 3), design::kTypeCaption, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    monTracks_[size_t(idx)] = PaintThinSlider(c, t, sid, left, w - kPad, cy + 9, level, false);
}

void ControlCenter::PaintDisplays(Canvas& c, const Theme& t, D2D1_RECT_F card)
{
    const float w = card.right - card.left;
    const float right = PaintHeader(c, t, card, Tr(L"Displays"), false, L"");
    const float d = design::kControlIconButtonSmall, cy = card.top + kHeader / 2;
    const D2D1_RECT_F rescan = D2D1::RectF(right - d, cy - d / 2, right, cy + d / 2);
    const D2D1_POINT_2F centre = D2D1::Point2F((rescan.left + rescan.right) / 2, cy);
    if (!brightRead_) {
        kit::Activity(c, t, centre, design::kControlActivitySmall, pageMs_);
    } else {
        const kit::State rs = states_.Of(c, L"disprefresh", hover_ == L"disprefresh", pressed_ == L"disprefresh");
        kit::IconButton(c, t, centre, d, Icon::RotateClockwise, kit::Style::Plain, rs);
        hits_.push_back({D2D1::RectF(rescan.left - 4, rescan.top - 4, rescan.right + 4, rescan.bottom + 4), L"disprefresh"});
    }

    float y = card.top + kHeader;
    monTracks_.assign(brightDisplays_.size(), D2D1_RECT_F{});
    if (brightDisplays_.empty()) {
        const D2D1_RECT_F box = D2D1::RectF(0, y, w, y + kAppRowH);
        if (brightRead_)
            kit::EmptyState(c, t, box, {std::nullopt, Tr(L"No adjustable displays found")});
        else
            kit::ActivityLabel(c, t, box, Tr(L"Reading…"), pageMs_);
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
    auto emptyOrLoading = [&](const wchar_t* emptyText, float h) {
        const D2D1_RECT_F box = D2D1::RectF(0, y, w, y + h);
        if (audioRead_)
            kit::EmptyState(c, t, box, {std::nullopt, emptyText});
        else
            kit::ActivityLabel(c, t, box, Tr(L"Reading…"), pageMs_);
        y += h;
    };
    // Glass shorter than the page (a small work area): the two lists give up rows, the longer first.
    int outRows = std::clamp(int(outputs_.size()), 1, kListRows), appRows = std::clamp(int(apps_.size()), 1, kListRows);
    const float room = card.bottom - y - kSection - kFooter - 6;
    while ((outRows > 1 || appRows > 1) && float(outRows) * kRowH + float(appRows) * kAppRowH > room)
        --(outRows > appRows ? outRows : appRows); // even: the mixer gives first
    if (outputs_.empty())
        emptyOrLoading(Tr(L"No output device"), kRowH);
    const auto current = std::ranges::find_if(outputs_, [](const AudioOutput& o) { return o.isDefault; });
    y = PaintList(c, t, List::Outputs, y, int(outputs_.size()), kRowH, outRows, current == outputs_.end() ? -1 : int(current - outputs_.begin()),
                  [&](int i, float ry) { PaintSoundOutputRow(c, t, outputs_[size_t(i)], i, w, ry); });

    // The volume mixer.
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    kit::SectionHeader(c, t, D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), Tr(L"Volume mixer"));
    y += kSection;
    appTracks_.assign(apps_.size(), D2D1_RECT_F{});
    if (apps_.empty())
        emptyOrLoading(Tr(L"No apps are playing sound"), kAppRowH);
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
    kit::State s = states_.Of(c, id, hover_ == id || (hover_ == L"castoff" && on), pressed_ == id);
    s.selected = on;
    const kit::RowParts parts = kit::Row(c, t, row, (row.bottom - row.top) / 2, {Icon::DeviceDesktop, {}, {}}, s);
    const float cy = (row.top + row.bottom) / 2, tx = parts.lead.right + design::kControlRowTextGap, r = parts.trailRight;
    const std::wstring name = private_ ? TrFormat(L"Wireless display %d", idx + 1) : d.name;
    const bool halo = c.halo;
    if (on)
        c.halo = false;
    c.Text(name, D2D1::RectF(tx, row.top, row.right - 96, row.bottom), design::kTypeBody, on ? t.accentText : t.text,
           on ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
    if (busy) {
        const std::wstring label = Tr(L"Connecting…");
        const float lw = c.TextWidth(label, design::kTypeFootnote);
        kit::Activity(c, t, D2D1::Point2F(r - lw - design::kSpaceS - design::kControlActivitySmall / 2, cy), design::kControlActivitySmall, pageMs_);
        c.Text(label, D2D1::RectF(r - lw - 2, row.top, r, row.bottom), design::kTypeFootnote, on ? t.accentText : t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    } else if (on && s.hover > 0.05f) {
        const std::wstring label = Tr(L"Disconnect");
        const float bw = kit::ButtonWidth(c, label, std::nullopt, true, kit::Style::Tinted), bh = design::kControlButtonHeightSmall;
        const D2D1_RECT_F b = D2D1::RectF(r - bw, cy - bh / 2, r, cy + bh / 2);
        c.BeginGroup(s.hover, 1, (b.left + b.right) / 2, cy);
        kit::Button(c, t, b, label, std::nullopt, kit::Style::Tinted, states_.Of(c, L"castoff", hover_ == L"castoff", pressed_ == L"castoff"));
        c.EndGroup();
        hits_.push_back({b, L"castoff"});
    } else if (on) {
        c.Text(Tr(L"Connected"), D2D1::RectF(r - 80, row.top, r, row.bottom), design::kTypeFootnote, t.accentText, DWRITE_FONT_WEIGHT_SEMI_BOLD, 2);
    } else if (s.hover > 0.05f) {
        c.Text(Tr(L"Connect"), D2D1::RectF(r - 80, row.top, r, row.bottom), design::kTypeFootnote, Alpha(t.subtext, s.hover), DWRITE_FONT_WEIGHT_NORMAL, 2);
    }
    c.halo = halo;
    hits_.push_back({row, id});
}

void ControlCenter::PaintCastModes(Canvas& c, const Theme& t, float w, float y)
{
    c.Line(kPad + 4, y + 2, w - kPad - 4, y + 2, t.divider);
    kit::SectionHeader(c, t, D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), Tr(L"Projection mode"));
    if (monitors_ < 2)
        c.Text(Tr(L"Only one display is connected"), D2D1::RectF(kPad, y + 8, w - kPad, y + kSection), design::kTypeCaption, t.faint, DWRITE_FONT_WEIGHT_NORMAL,
               2);
    y += kSection;
    const ProjectionMode modes[4] = {ProjectionMode::Internal, ProjectionMode::Clone, ProjectionMode::Extend, ProjectionMode::External};
    const wchar_t* labels[4] = {Tr(L"PC screen only"), Tr(L"Duplicate"), Tr(L"Extend"), Tr(L"Second screen only")};
    const float tg = design::kSpaceS, tw = (w - 2 * kPad - 3 * tg) / 4;
    const float tileR = std::max(design::kRadiusConcentricMin, std::min(radius_, design::kRadiusXl) - kPad);
    for (int i = 0; i < 4; ++i) {
        const D2D1_RECT_F tile = D2D1::RectF(kPad + float(i) * (tw + tg), y + 4, kPad + float(i) * (tw + tg) + tw, y + kModeH - 8);
        const bool cur = modes[i] == mode_, usable = monitors_ >= 2 || cur;
        const std::wstring id = L"mode:" + std::to_wstring(i);
        const kit::State s = usable ? states_.Of(c, id, hover_ == id, pressed_ == id) : kit::State{};
        const D2D1_COLOR_F fill = cur ? t.accent : usable ? kit::Mix(kit::Mix(t.card, t.cardHot, s.hover), t.press, s.press) : t.card;
        c.Fill(tile, tileR, fill);
        const D2D1_COLOR_F ink = cur ? t.accentText : usable ? t.text : t.faint;
        const D2D1_COLOR_F off = cur ? Alpha(t.accentText, design::kInkFaint.dark) : t.faint;
        const bool halo = c.halo;
        c.halo = !cur;
        ModePicture(c, modes[i], (tile.left + tile.right) / 2, tile.top + 22, ink, off);
        c.Text(labels[i], D2D1::RectF(tile.left + 2, tile.top + 36, tile.right - 2, tile.bottom - 4), design::kTypeCaption, ink,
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
    const float d = design::kControlIconButtonSmall, cy = card.top + kHeader / 2;
    const D2D1_RECT_F rescan = D2D1::RectF(right - d, cy - d / 2, right, cy + d / 2);
    const D2D1_POINT_2F centre = D2D1::Point2F((rescan.left + rescan.right) / 2, cy);
    if (searching) {
        kit::Activity(c, t, centre, design::kControlActivitySmall, pageMs_);
    } else {
        const kit::State rs = states_.Of(c, L"castscan", hover_ == L"castscan", pressed_ == L"castscan");
        kit::IconButton(c, t, centre, d, Icon::RotateClockwise, kit::Style::Plain, rs);
        hits_.push_back({D2D1::RectF(rescan.left - 4, rescan.top - 4, rescan.right + 4, rescan.bottom + 4), L"castscan"});
    }

    float y = card.top + kHeader;
    if (displays_.empty()) {
        const D2D1_RECT_F box = D2D1::RectF(0, y, w, y + kRowH);
        if (searching)
            kit::ActivityLabel(c, t, box, Tr(L"Searching for wireless displays…"), pageMs_);
        else
            kit::EmptyState(c, t, box, {std::nullopt, Tr(L"No wireless displays found")});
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
    c.Text(Tr(L"Location access is needed to list Wi-Fi networks"), D2D1::RectF(kPad, y, w - kPad, y + kRowH), design::kTypeFootnote, t.subtext,
           DWRITE_FONT_WEIGHT_NORMAL, 1, true);
    y += kRowH;
    const D2D1_RECT_F row = D2D1::RectF(kPad - 4, y + 2, w - kPad + 4, y + kRowH - 2);
    const kit::State ls = states_.Of(c, L"locsettings", hover_ == L"locsettings", pressed_ == L"locsettings");
    c.Fill(row, (row.bottom - row.top) / 2, kit::Plate(t, ls));
    c.Text(Tr(L"Open location settings"), D2D1::RectF(row.left + 12, row.top, row.right - 12, row.bottom), design::kTypeBody, t.accent,
           DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    hits_.push_back({row, L"locsettings"});
    y += kRowH;
}

void ControlCenter::PaintWifiEmpty(Canvas& c, const Theme& t, float w, float& y)
{
    const D2D1_RECT_F box = D2D1::RectF(0, y, w, y + kRowH);
    if (radiosRead_ && !radios_.wifiOn) {
        kit::EmptyState(c, t, box, {std::nullopt, Tr(L"Wi-Fi is off")});
        y += kRowH;
    } else if (!scanned_) {
        kit::ActivityLabel(c, t, box, Tr(L"Searching for networks…"), pageMs_);
        y += kRowH;
    } else if (wifiStatus_ == WifiListStatus::AccessDenied) {
        PaintWifiLocationPrompt(c, t, w, y);
    } else {
        kit::EmptyState(c, t, box, {std::nullopt, Tr(wifiStatus_ == WifiListStatus::Error ? L"Could not read Wi-Fi networks" : L"No Wi-Fi networks found")});
        y += kRowH;
    }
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
        kit::Scrollbar(c, t, kW, ty, th, a, false, {});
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
