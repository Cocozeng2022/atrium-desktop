#include "ui/now_playing_card.h"
#include "design_tokens.h"

#include "bar_edge.h"
#include "clock.h"
#include "localization.h"
#include "log.h"
#include "render/corner_profile.h"

#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <tuple>

namespace atrium {

namespace {

// The card, DIP, long as the Dynamic Island playing music, in the panels' type (Body for the track and
// the artist, Caption for the times) and the right-hand popups' width and content padding: the art with
// the two lines beside it, the five bars at the far end; the progress bar between its times; the three
// controls with the heart to their left and the lyrics to their right.
constexpr float kW = design::kPopupWidth, kPad = design::kPopupPadContent, kCaption = design::kTypeCaption;
constexpr float kArt = design::kRowL, kArtRadius = design::kRadiusM;
// The bars sit in from the card's side by their own width's air, as the art sits in its corner.
constexpr float kBarsW = 20, kBarsRight = kW - kPad - design::kSpaceS, kBarsY = kPad + kArt / 2;
constexpr float kTrackY = kPad + kArt + design::kSpaceL, kTimeW = 40;
constexpr float kControlsY = kTrackY + design::kSpaceXxl, kControlStep = 56;
constexpr float kControlR = design::kControlIconButtonStandard / 2, kPlayR = design::kControlIconButtonLarge / 2;
constexpr float kH = kControlsY + kPlayR + kPad;
constexpr D2D1_COLOR_F kHeart = kit::Argb(design::kColorPink);
constexpr double kArtFadeMs = 260;
constexpr UINT_PTR kTickTimer = 0x4E50;
constexpr UINT kTickMs = 250; // the progress bar's pace while nothing else animates

D2D1_RECT_F ArtRect() { return D2D1::RectF(kPad, kPad, kPad + kArt, kPad + kArt); }
D2D1_RECT_F SessionRect() { return D2D1::RectF(kW - kPad - 48, kPad + kArt - design::kControlButtonHeightSmall, kW - kPad, kPad + kArt); }
D2D1_POINT_2F ControlCentre(int i) { return D2D1::Point2F(kW / 2 + float(i) * kControlStep, kControlsY); }

// "1:23", or "1:02:03" past an hour.
std::wstring Clock(int64_t us)
{
    const int64_t s = std::max<int64_t>(0, us / 1000000);
    wchar_t text[32];
    if (s >= 3600)
        swprintf_s(text, L"%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    else
        swprintf_s(text, L"%lld:%02lld", s / 60, s % 60);
    return text;
}

// Rounds a premultiplied picture's corners with the G3 continuous corner every panel has
// (corner_profile.h): each pixel keeps the share of it inside the outline (`radius` a share of the side).
IconImage RoundCorners(const IconImage& src, float radius)
{
    std::vector<uint8_t> px = src.Bytes();
    const float w = float(src.width), h = float(src.height);
    const CornerProfile profile = CornerFor(w, h, radius * std::min(w, h));
    for (int y = 0; y < src.height; ++y)
        for (int x = 0; x < src.width; ++x) {
            const float cover = CornerCoverage(float(x) + 0.5f, float(y) + 0.5f, w, h, profile);
            if (cover >= 1)
                continue;
            uint8_t* p = &px[(size_t(y) * size_t(src.width) + size_t(x)) * 4];
            for (int c = 0; c < 4; ++c)
                p[c] = uint8_t(std::lround(float(p[c]) * cover));
        }
    return IconImage::FromBgra(src.width, src.height, std::move(px));
}

// The picture's colour: its pixels weighted by how vivid they are, then lifted to read on glass.
// None for a grey picture.
std::optional<D2D1_COLOR_F> Tint(const IconImage& src)
{
    double r = 0, g = 0, b = 0, weight = 0;
    const auto& data = src.Bytes();
    for (size_t i = 0; i + 3 < data.size(); i += 16) { // every fourth pixel is plenty
        const float a = float(data[i + 3]) / 255.f;
        if (a < 0.5f)
            continue;
        const float pb = float(data[i]) / 255.f / a, pg = float(data[i + 1]) / 255.f / a, pr = float(data[i + 2]) / 255.f / a;
        const float hi = std::max({pr, pg, pb}), lo = std::min({pr, pg, pb});
        const float vivid = (hi - lo) * hi; // saturated and bright counts most
        r += pr * vivid;
        g += pg * vivid;
        b += pb * vivid;
        weight += vivid;
    }
    if (weight < 1e-3 * (double(data.size()) / 16 + 1))
        return std::nullopt;
    const float k = float(weight), top = float(std::max({r, g, b}) / weight);
    const float lift = 0.95f / std::max(top, 0.05f);
    return D2D1::ColorF(std::min(1.f, float(r) / k * lift), std::min(1.f, float(g) / k * lift), std::min(1.f, float(b) / k * lift), 1.f);
}

void PaintTransportMark(Canvas& c, D2D1_POINT_2F o, bool isPlay, bool playing, int dir, D2D1_COLOR_F ink)
{
    // The marks (MainWindow.ExtrasScenes.cs draws the same): pause as two bars, play as a
    // triangle, previous and next as two triangles pointing the way the track goes.
    if (isPlay && playing) {
        c.Fill(D2D1::RectF(o.x - 7.5f, o.y - 8.5f, o.x - 2.5f, o.y + 8.5f), 1.8f, ink);
        c.Fill(D2D1::RectF(o.x + 2.5f, o.y - 8.5f, o.x + 7.5f, o.y + 8.5f), 1.8f, ink);
    } else if (isPlay) {
        const std::array<D2D1_POINT_2F, 3> play{{{o.x - 4.5f, o.y - 8}, {o.x + 8.5f, o.y}, {o.x - 4.5f, o.y + 8}}};
        c.Polygon(play, ink, 2);
    } else {
        const float d = float(dir);
        for (float base : {-9.5f, 0.f}) {
            const std::array<D2D1_POINT_2F, 3> tri{{{o.x + d * base, o.y - 6}, {o.x + d * (base + 8.5f), o.y}, {o.x + d * base, o.y + 6}}};
            c.Polygon(tri, ink, 1.5f);
        }
    }
}

// The card's own rows, from the shared layout (the constants above are the same numbers).
const NowPlayingLayout& CardLayout()
{
    static const NowPlayingLayout kCard = NowPlayingLayoutFor(kW, kH, kPad);
    return kCard;
}

} // namespace

IconImage RoundArtwork(const IconImage& src, float radius) { return RoundCorners(src, radius); }
std::optional<D2D1_COLOR_F> ArtworkTint(const IconImage& src) { return Tint(src); }
void PaintMediaMark(Canvas& c, D2D1_POINT_2F o, bool isPlay, bool playing, int dir, D2D1_COLOR_F ink) { PaintTransportMark(c, o, isPlay, playing, dir, ink); }

NowPlayingLayout NowPlayingLayoutFor(float w, float h, float pad)
{
    NowPlayingLayout l;
    l.w = w, l.h = h, l.pad = pad;
    // The card's proportions: the art 52 of its 122 inner height, its corner 12 of that.
    l.art = std::round((h - 2 * pad) * 52.f / 122.f);
    l.artRadius = l.art * 12.f / 52.f;
    l.textX = pad + l.art + 12;
    l.barsRight = w - pad - 6;
    l.barsY = pad + l.art / 2;
    l.controlsY = h - pad - l.playR;
    // The progress bar 16 under the art, of the 30 between the art and the controls' circles.
    const float artBottom = pad + l.art;
    l.trackY = artBottom + (l.controlsY - l.playR - artBottom) * 16.f / 30.f;
    return l;
}

void PaintNowPlayingTitle(Canvas& c, const NowPlayingLayout& l, const std::wstring& title, const std::wstring& artist, float right, float artistRight,
                          D2D1_COLOR_F text, D2D1_COLOR_F sub)
{
    const float mid = l.pad + l.art / 2;
    c.Text(title, D2D1::RectF(l.textX, mid - 19, right, mid), l.body, text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(artist, D2D1::RectF(l.textX, mid + 1, artistRight, mid + 20), l.body, sub);
}

void PaintNowPlayingBars(Canvas& c, const NowPlayingLayout& l, float cy, const float* heights, D2D1_COLOR_F ink)
{
    const float bw = l.barsW / 9, gap = (l.barsW - 5 * bw) / 4;
    c.BeginInkArea(D2D1::RectF(l.barsRight - l.barsW, cy - l.barsW / 2, l.barsRight, cy + l.barsW / 2));
    for (size_t i = 0; i < MusicBars::kCount; ++i) {
        const float x = l.barsRight - l.barsW + float(i) * (bw + gap), bh = std::max(bw, l.barsW * (heights ? heights[i] : 0.f));
        c.Fill(D2D1::RectF(x, cy - bh / 2, x + bw, cy + bh / 2), bw / 2, ink);
    }
    c.EndInkArea();
}

std::pair<float, float> PaintNowPlayingTrack(Canvas& c, const NowPlayingLayout& l, const MediaTimeline& tl, int64_t pos, float th, D2D1_COLOR_F sub,
                                             D2D1_COLOR_F rest, D2D1_COLOR_F played)
{
    // The times either side of the bar, as the Dynamic Island has them, each flush with the side (and
    // with the art above the left one); past an hour they take the room they need from the bar.
    const int64_t length = tl.endUs - tl.startUs;
    const std::wstring done = Clock(pos - tl.startUs), left = L"-" + Clock(tl.endUs - pos);
    const float timeW = std::max({kTimeW, c.TextWidth(done, l.caption), c.TextWidth(left, l.caption)}) + 2;
    const float from = l.pad + timeW + 6, to = l.w - l.pad - timeW - 6;
    c.Text(done, D2D1::RectF(l.pad, l.trackY - 8, from - 6, l.trackY + 8), l.caption, sub);
    c.Text(left, D2D1::RectF(to + 6, l.trackY - 8, l.w - l.pad, l.trackY + 8), l.caption, sub, DWRITE_FONT_WEIGHT_NORMAL, 2);
    const D2D1_RECT_F track = D2D1::RectF(from, l.trackY - th / 2, to, l.trackY + th / 2);
    c.Fill(track, th / 2, rest);
    const float f = std::clamp(float(double(pos - tl.startUs) / double(std::max<int64_t>(1, length))), 0.f, 1.f);
    if (f > 0)
        c.Fill(D2D1::RectF(track.left, track.top, std::max(track.left + th, track.left + (track.right - track.left) * f), track.bottom), th / 2, played);
    return {from, to};
}

NowPlayingCard::NowPlayingCard(HINSTANCE instance) : surface_(instance, L"Atrium Now Playing", true)
{
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };
    surface_.onDismiss = [this] { Close(); };
}

void NowPlayingCard::Open(RECT entry, RECT bar)
{
    entry_ = entry;
    bar_ = bar;
    hover_ = pressed_ = Part::None;
    dragging_ = closing_ = false;
    states_.Clear();
    Place(true);
    SetTimer(surface_.Hwnd(), kTickTimer, kTickMs, nullptr);
}

void NowPlayingCard::Close()
{
    if (closing_)
        return;
    if (const HWND h = surface_.Hwnd())
        KillTimer(h, kTickTimer);
    ReleaseDrag(true);
    hover_ = Part::None;
    if (!surface_.Visible())
        return;
    closing_ = true;
    surface_.Hide();
    lastClosed_ = GetTickCount64();
    if (onClose)
        onClose();
    closing_ = false;
}

// kPopupGapDip off the bar's glass: over a horizontal bar its right side lines up with the bar's,
// beside a vertical one it is centred on the entry; inside the work area.
void NowPlayingCard::Place(bool show)
{
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromRect(&bar_, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& work = mi.rcWork;
    const float s = PopupScale(bar_);
    const LONG w = std::lround(kW * s), h = std::lround(kH * s), gap = std::lround(kPopupGapDip * s);
    const LONG ex = (entry_.left + entry_.right) / 2, ey = (entry_.top + entry_.bottom) / 2;
    const BarEdge edge = EdgeOf(bar_);
    RECT r{};
    r.left = edge == BarEdge::Left ? bar_.right + gap : edge == BarEdge::Right ? bar_.left - gap - w : bar_.right - w;
    r.top = Vertical(edge) ? ey - h / 2 : edge == BarEdge::Top ? bar_.bottom + gap : bar_.top - gap - h;
    r.left = std::clamp(r.left, work.left + gap, std::max(work.left + gap, work.right - gap - w));
    r.top = std::clamp(r.top, work.top + gap, std::max(work.top + gap, work.bottom - gap - h));
    r.right = r.left + w;
    r.bottom = r.top + h;
    if (show)
        surface_.Show(r, true, POINT{ex, ey});
    else
        surface_.Move(r);
}

void NowPlayingCard::Update(const MediaSnapshot& snapshot)
{
    const double now = ClockMs();
    // Another track: its heart and lyrics are not known to be on, unless the player tells (NetEase's heart).
    if (snapshot.sessionId != media_.sessionId || snapshot.title != media_.title || snapshot.artist != media_.artist) {
        liked_ = snapshot.liked.value_or(false);
        seekTo_.reset();
        playingShown_.reset();
    }
    if (snapshot.appId != media_.appId || !snapshot.canLyrics)
        lyricsOn_ = false;
    // When the length goes (or never comes), and from what: why the bar is empty, read off the log.
    if (snapshot.active && snapshot.timeline.Seekable() != media_.timeline.Seekable() && !snapshot.timeline.Seekable())
        Log(L"now playing: no length from %s (%s, %s track)", snapshot.appId.c_str(),
            snapshot.state == MediaPlaybackState::Playing ? L"playing" : L"not playing", snapshot.title == media_.title ? L"same" : L"another");
    if (snapshot.liked && snapshot.liked != media_.liked)
        liked_ = *snapshot.liked; // given or taken in the player (or here, once the player has it)
    media_ = snapshot;
    if (!media_.timeline.Seekable() || !media_.canSeek) {
        const Part keepPressed = pressed_ == Part::Track ? Part::None : pressed_;
        ReleaseDrag(true);
        pressed_ = keepPressed;
    }
    // The session agrees with the press (or never answered): its state shows again.
    if (playingShown_ && (*playingShown_ == (media_.state == MediaPlaybackState::Playing) || now - playingAt_ > 1500))
        playingShown_.reset();
    if (seekTo_ && (std::llabs(media_.timeline.PositionUs(now) - *seekTo_) < 1500000 || now - seekAt_ > 2500))
        seekTo_.reset();
    if (media_.artworkVersion != artVersion_)
        TakeArtwork();
    if (!media_.active)
        Close();
    else
        surface_.Invalidate();
}

void NowPlayingCard::WakeBars()
{
    if (surface_.Visible())
        surface_.Invalidate();
}

void NowPlayingCard::TakeArtwork()
{
    artVersion_ = media_.artworkVersion;
    surface_.ForgetImage(L"np|art");
    const IconImage* art = media_.artwork.get();
    if (!art || art->Empty() || art->ByteSize() < size_t(art->width) * size_t(art->height) * 4) {
        art_ = IconImage{};
        tint_.reset();
        return;
    }
    artMs_ = ClockMs();
    art_ = RoundCorners(*art, kArtRadius / kArt);
    tint_ = Tint(*art);
}

bool NowPlayingCard::Playing() const { return playingShown_ ? *playingShown_ : media_.state == MediaPlaybackState::Playing; }

int64_t NowPlayingCard::ShownPositionUs(double now) const
{
    const MediaTimeline& t = media_.timeline;
    if (dragging_)
        return t.startUs + int64_t(double(t.endUs - t.startUs) * dragFraction_);
    if (seekTo_)
        return *seekTo_;
    return t.PositionUs(now);
}

float NowPlayingCard::TrackFraction(float x) const { return std::clamp((x - trackL_) / (trackR_ - trackL_), 0.f, 1.f); }

D2D1_RECT_F NowPlayingCard::TrackRect() const { return D2D1::RectF(trackL_ - 6, kTrackY - 11, trackR_ + 6, kTrackY + 11); }

void NowPlayingCard::Send(MediaCommand command, int64_t positionUs)
{
    if (onCommand)
        onCommand(command, positionUs);
}

void NowPlayingCard::TogglePlayPause()
{
    playingShown_ = !Playing();
    playingAt_ = ClockMs();
    Send(MediaCommand::PlayPause);
    surface_.Invalidate();
}

void NowPlayingCard::ReleaseDrag(bool releaseCapture)
{
    if (releaseCapture) {
        if (const HWND h = surface_.Hwnd(); h && GetCapture() == h)
            ReleaseCapture();
    }
    dragging_ = false;
    pressed_ = Part::None;
}

void NowPlayingCard::ActivatePart(Part part)
{
    if (part == Part::Play && media_.canPlayPause) {
        TogglePlayPause();
    } else if (part == Part::Previous && media_.canPrevious) {
        Send(MediaCommand::Previous);
    } else if (part == Part::Next && media_.canNext) {
        Send(MediaCommand::Next);
    } else if (part == Part::Like && media_.canLike) {
        liked_ = !liked_;
        Send(MediaCommand::Like);
    } else if (part == Part::Lyrics && media_.canLyrics) {
        lyricsOn_ = !lyricsOn_;
        Send(MediaCommand::Lyrics);
    } else if (part == Part::Session) {
        Send(MediaCommand::NextSession);
    } else if (part == Part::Art) {
        Send(MediaCommand::ActivateApp);
        Close();
    }
}

void NowPlayingCard::Paint(Canvas& c)
{
    const Theme& t = c.theme;
    const D2D1_RECT_F card = D2D1::RectF(0, 0, kW, kH);
    if (c.panel)
        c.Fill(card, radius_, t.panel);
    // The art fades in over the glass (PaintHeader).
    const float artIn = motion::EaseOut(float((c.now - artMs_) / kArtFadeMs));
    if (!art_.Empty() && artIn < 1)
        c.Continue();
    PaintHeader(c, t);
    PaintProgress(c, t);
    PaintControls(c, t);
}

void NowPlayingCard::PaintHeader(Canvas& c, const Theme& t)
{
    const float artIn = motion::EaseOut(float((c.now - artMs_) / kArtFadeMs));
    const D2D1_RECT_F art = ArtRect();
    if (!art_.Empty()) {
        c.Image(L"np|art", art_, art, artIn);
    } else {
        kit::IconPlaceholder(c, t, art, Icon::Music);
    }
    const bool several = media_.sessionCount > 1;
    const float right = kBarsRight - kBarsW - 10;
    const float artistRight = several ? std::min(right, SessionRect().left - 6) : right;
    const std::wstring title = media_.title.empty() ? std::wstring(Tr(L"Not playing")) : media_.title;
    PaintNowPlayingTitle(c, CardLayout(), title, media_.artist, right, artistRight, t.text, t.subtext);
    if (several) {
        const D2D1_RECT_F s = SessionRect();
        const kit::State ss = states_.Of(c, std::to_wstring(int(Part::Session)), hover_ == Part::Session, pressed_ == Part::Session);
        const std::wstring badge = std::to_wstring(media_.sessionIndex + 1) + L"/" + std::to_wstring(media_.sessionCount) + L" ›";
        kit::Button(c, t, s, badge, std::nullopt, kit::Style::Tinted, ss);
    }
    // The five bars, live, in the art's colour.
    const double dt = lastBarsMs_ == 0 ? 16 : c.now - lastBarsMs_;
    lastBarsMs_ = c.now;
    const float peak = feed_ ? feed_->EffectivePeak() : 0.f, intensity = feed_ ? feed_->intensity.load() : 1.f;
    if (bars_.Step(peak, Playing(), intensity, dt))
        c.Continue();
    else if (feed_ && Playing() && intensity > 0.f)
        feed_->needWake.store(true, std::memory_order_release);
    std::array<float, MusicBars::kCount> heights{};
    for (size_t i = 0; i < heights.size(); ++i)
        heights[i] = bars_.Height(i);
    PaintNowPlayingBars(c, CardLayout(), several ? kPad + 12 : kBarsY, heights.data(), tint_ ? *tint_ : t.text);
}

void NowPlayingCard::PaintProgress(Canvas& c, const Theme& t)
{
    const MediaTimeline& tl = media_.timeline;
    if (!tl.Seekable()) {
        // No length known (a stream, a player that tells none, a track not yet looked up): the bar's
        // line alone, so the card keeps its rows.
        kit::Scrubber(c, t, kPad, kW - kPad, kTrackY, 0.f, false, t.text, {});
        return;
    }
    const int64_t pos = ShownPositionUs(c.now), length = tl.endUs - tl.startUs;
    const std::wstring done = Clock(pos - tl.startUs), left = L"-" + Clock(tl.endUs - pos);
    const float timeW = std::max({kTimeW, c.TextWidth(done, kCaption), c.TextWidth(left, kCaption)}) + 2;
    const float from = kPad + timeW + 6, to = kW - kPad - timeW - 6;
    c.Text(done, D2D1::RectF(kPad, kTrackY - 8, from - 6, kTrackY + 8), kCaption, t.subtext);
    c.Text(left, D2D1::RectF(to + 6, kTrackY - 8, kW - kPad, kTrackY + 8), kCaption, t.subtext, DWRITE_FONT_WEIGHT_NORMAL, 2);
    trackL_ = from, trackR_ = to;
    const float played = std::clamp(float(double(pos - tl.startUs) / double(std::max<int64_t>(1, length))), 0.f, 1.f);
    const std::wstring trackId = std::to_wstring(int(Part::Track));
    const kit::State ts = media_.canSeek ? states_.Of(c, trackId, hover_ == Part::Track || dragging_, dragging_) : kit::State{};
    kit::Scrubber(c, t, from, to, kTrackY, played, true, tint_ ? kit::Mix(t.text, *tint_, ts.hover) : t.text, ts);
}

void NowPlayingCard::PaintControls(Canvas& c, const Theme& t)
{
    struct Control {
        Part part;
        int at;
        float r;
        bool enabled;
    };
    // The three light up in circles of one size, the play button's.
    const std::array<Control, 3> controls{
        {{Part::Previous, -1, kPlayR, media_.canPrevious}, {Part::Play, 0, kPlayR, media_.canPlayPause}, {Part::Next, 1, kPlayR, media_.canNext}}};
    for (const auto& k : controls) {
        const D2D1_POINT_2F o = ControlCentre(k.at);
        kit::State s = k.enabled ? states_.Of(c, std::to_wstring(int(k.part)), hover_ == k.part, pressed_ == k.part) : kit::State{};
        s.disabled = !k.enabled;
        c.Circle(o.x, o.y, k.r, kit::Plate(t, s));
        c.BeginGroup(1, kit::PressScale(s.press), o.x, o.y);
        const D2D1_RECT_F box = D2D1::RectF(o.x - k.r, o.y - k.r, o.x + k.r, o.y + k.r);
        c.BeginInkArea(box); // one ink for the whole mark
        PaintTransportMark(c, o, k.part == Part::Play, Playing(), k.at, k.enabled ? t.text : t.faint);
        c.EndInkArea();
        c.EndGroup();
    }
    // Either side: the heart (the player's own like) and its lyrics, where the player takes them.
    if (media_.canLike) {
        const D2D1_POINT_2F o = ControlCentre(-2);
        const kit::State ls = states_.Of(c, std::to_wstring(int(Part::Like)), hover_ == Part::Like, pressed_ == Part::Like);
        if (!liked_) {
            kit::IconButton(c, t, o, design::kControlIconButtonStandard, Icon::Heart, kit::Style::Plain, ls);
        } else {
            c.Circle(o.x, o.y, kControlR, kit::Plate(t, ls));
            c.BeginGroup(1, kit::PressScale(ls.press), o.x, o.y);
            c.Icon(Icon::HeartFilled, D2D1::RectF(o.x - kControlR, o.y - kControlR, o.x + kControlR, o.y + kControlR), kIconSm, kHeart);
            c.EndGroup();
        }
    }
    if (media_.canLyrics) {
        const D2D1_POINT_2F o = ControlCentre(2);
        const kit::State ls = states_.Of(c, std::to_wstring(int(Part::Lyrics)), hover_ == Part::Lyrics, pressed_ == Part::Lyrics);
        c.Circle(o.x, o.y, kControlR, lyricsOn_ ? kit::Mix(t.cardHot, t.press, ls.press) : kit::Plate(t, ls));
        c.BeginGroup(1, kit::PressScale(ls.press), o.x, o.y);
        const D2D1_RECT_F box = D2D1::RectF(o.x - kControlR, o.y - kControlR, o.x + kControlR, o.y + kControlR);
        const std::wstring lyrics = Tr(L"Lyrics", L"button"); // 词: one character where it reads so
        c.Text(lyrics, box, lyrics.size() > 2 ? design::kTypeCaption : design::kTypeHeadline, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        c.EndGroup();
    }
}

NowPlayingCard::Part NowPlayingCard::HitAt(POINT pt) const
{
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    auto in = [&](const D2D1_RECT_F& r) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
    if (media_.timeline.Seekable() && media_.canSeek && in(TrackRect()))
        return Part::Track;
    if (media_.sessionCount > 1 && in(SessionRect()))
        return Part::Session;
    if (in(ArtRect()))
        return Part::Art;
    struct ControlHit {
        Part part;
        int at;
        bool enabled;
    };
    const std::array<ControlHit, 5> controls{{{Part::Like, -2, media_.canLike},
                                              {Part::Previous, -1, media_.canPrevious},
                                              {Part::Play, 0, media_.canPlayPause},
                                              {Part::Next, 1, media_.canNext},
                                              {Part::Lyrics, 2, media_.canLyrics}}};
    for (const auto& k : controls) {
        if (!k.enabled)
            continue;
        const D2D1_POINT_2F o = ControlCentre(k.at);
        if (std::hypot(x - o.x, y - o.y) <= kPlayR + 4)
            return k.part;
    }
    return Part::None;
}

bool NowPlayingCard::Message(UINT m, WPARAM w, LPARAM l, LRESULT&)
{
    const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    const float x = float(pt.x) / surface_.Scale();
    switch (m) {
    case WM_TIMER:
        if (w != kTickTimer)
            return false;
        if (Playing())
            surface_.Invalidate(); // the progress bar and the time move on
        return true;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            Close();
        return false;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(l) != surface_.Hwnd()) {
            ReleaseDrag(false);
            surface_.Invalidate();
        }
        return false;
    case WM_CANCELMODE:
        ReleaseDrag(true);
        surface_.Invalidate();
        return false;
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
            tracking_ = TrackMouseEvent(&tme) != FALSE;
        }
        if (dragging_)
            dragFraction_ = TrackFraction(x);
        const Part next = dragging_ ? Part::Track : HitAt(pt);
        if (dragging_ || next != hover_) {
            hover_ = next;
            surface_.Invalidate();
        }
        return true;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (!dragging_)
            hover_ = pressed_ = Part::None;
        surface_.Invalidate();
        return true;
    case WM_LBUTTONDOWN:
        pressed_ = HitAt(pt);
        if (pressed_ == Part::Track) {
            dragging_ = true;
            dragFraction_ = TrackFraction(x);
            SetCapture(surface_.Hwnd());
        }
        surface_.Invalidate();
        return true;
    case WM_LBUTTONUP: {
        const Part was = pressed_;
        const Part at = HitAt(pt);
        if (dragging_) {
            ReleaseDrag(true);
            const MediaTimeline& tl = media_.timeline;
            if (tl.Seekable() && media_.canSeek) {
                seekTo_ = tl.startUs + int64_t(double(tl.endUs - tl.startUs) * TrackFraction(x));
                seekAt_ = ClockMs();
                Send(MediaCommand::Seek, *seekTo_);
            }
        } else {
            pressed_ = Part::None;
            if (was == at)
                ActivatePart(at);
        }
        surface_.Invalidate();
        return true;
    }
    case WM_KEYDOWN:
        if (w == VK_ESCAPE)
            Close();
        else if (w == VK_SPACE && media_.canPlayPause)
            TogglePlayPause();
        else
            return false;
        return true;
    default: return false;
    }
}

} // namespace atrium
