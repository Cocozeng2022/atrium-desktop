// The now-playing card, opened from the bar's now-playing entry: a card of the bar's glass in the
// spirit of the Dynamic Island's player, its glass the bar's own (nothing laid over it). The album art
// with rounded corners; the title and artist; the five bars, live, in the art's colour; a progress bar
// between its times that follows the track and, where the player allows, is dragged by its knob to
// seek; previous, play/pause and next. Commands leave through onCommand, the state comes back through Update;
// a press shows its result at once and the session's answer confirms it.
#pragma once

#include "motion.h"
#include "render/music_bars.h"
#include "shell/media_snapshot.h"
#include "design_tokens.h"
#include "ui/kit.h"
#include "ui/surface.h"

#include <windows.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace atrium {

// The card's drawing, shared with the music widget (widget_music_face.cpp): album art with the panels'
// continuous corners (`radius` a share of its side), the art's colour, and the transport marks
// (previous, play or pause, next: dir -1, 0, 1) centred on `o`.
IconImage RoundArtwork(const IconImage& src, float radius);
std::optional<D2D1_COLOR_F> ArtworkTint(const IconImage& src);
void PaintMediaMark(Canvas& c, D2D1_POINT_2F o, bool isPlay, bool playing, int dir, D2D1_COLOR_F ink);

// The card's rows at any size (DIP): the art in its corner with the track and the artist beside it and
// the bars at the far end, the progress bar between its times, the controls along the bottom. The card
// is 360 x 150 with the panels' 14 of padding; the music widget is the same rows in a grid cell.
struct NowPlayingLayout {
    float w = 0, h = 0, pad = 0, art = 0, artRadius = 0, textX = 0;
    float barsW = 20, barsRight = 0, barsY = 0, trackY = 0, controlsY = 0, controlStep = 56, playR = 20, controlR = 16;
    float body = design::kTypeBody, caption = design::kTypeCaption;
    D2D1_RECT_F Art() const { return D2D1::RectF(pad, pad, pad + art, pad + art); }
    D2D1_POINT_2F Control(int i) const { return D2D1::Point2F(w / 2 + float(i) * controlStep, controlsY); }
};
NowPlayingLayout NowPlayingLayoutFor(float w, float h, float pad);
// The card's pieces, each in `l`'s places: the track and the artist centred together on the art (up
// to `right`), the five bars (heights 0..1, `heights` null: at rest), and the progress bar between its
// times (track height `th`) with what has played in `played`; returns the bar's two ends.
void PaintNowPlayingTitle(Canvas& c, const NowPlayingLayout& l, const std::wstring& title, const std::wstring& artist, float right, float artistRight,
                          D2D1_COLOR_F text, D2D1_COLOR_F sub);
void PaintNowPlayingBars(Canvas& c, const NowPlayingLayout& l, float cy, const float* heights, D2D1_COLOR_F ink);
std::pair<float, float> PaintNowPlayingTrack(Canvas& c, const NowPlayingLayout& l, const MediaTimeline& tl, int64_t pos, float th, D2D1_COLOR_F sub,
                                             D2D1_COLOR_F rest, D2D1_COLOR_F played);

class NowPlayingCard {
public:
    explicit NowPlayingCard(HINSTANCE instance);

    // entry: the now-playing entry on the bar (screen px); bar: the bar's glass.
    void Open(RECT entry, RECT bar);
    void Close();
    bool Visible() const { return surface_.Visible(); }
    ULONGLONG LastClosed() const { return lastClosed_; }
    void Update(const MediaSnapshot& snapshot);
    void WakeBars();
    // The playing app's level and the motion setting, as the bar's entry reads them.
    void SetFeed(std::shared_ptr<const MusicFeed> feed) { feed_ = std::move(feed); }
    // Follows the bar's popup corner (DESIGN.md §6: clamped to at least Radius S).
    void SetRadius(float dip)
    {
        radius_ = std::max(dip, design::kRadiusS);
        surface_.SetRadius(radius_);
    }
    std::function<void(MediaCommand, int64_t positionUs)> onCommand;
    std::function<void()> onClose;

private:
    enum class Part { None, Track, Previous, Play, Next, Session, Art, Like, Lyrics };

    void Place(bool show);
    void Paint(Canvas& c);
    void PaintHeader(Canvas& c, const Theme& t);
    void PaintProgress(Canvas& c, const Theme& t);
    void PaintControls(Canvas& c, const Theme& t);
    bool Message(UINT m, WPARAM w, LPARAM l, LRESULT& result);
    Part HitAt(POINT pt) const;
    void Send(MediaCommand command, int64_t positionUs = 0);
    void TogglePlayPause();
    void ActivatePart(Part part);
    void ReleaseDrag(bool releaseCapture);
    bool Playing() const; // as shown: a press flips it before the session answers
    int64_t ShownPositionUs(double now) const;
    float TrackFraction(float x) const; // a point along the progress bar, 0..1
    D2D1_RECT_F TrackRect() const;      // where the bar takes a press
    void TakeArtwork(); // the rounded art and its colour, once per picture

    Surface surface_;
    MediaSnapshot media_;
    RECT entry_{}, bar_{};
    float radius_ = 24;
    std::shared_ptr<const MusicFeed> feed_;
    MusicBars bars_;
    double lastBarsMs_ = 0;
    float trackL_ = 58, trackR_ = 302;   // the bar's ends as last painted (DIP): the times beside it decide them
    // The art as drawn: corners rounded; its colour (the bars, the progress).
    IconImage art_;
    uint64_t artVersion_ = 0;
    std::optional<D2D1_COLOR_F> tint_;
    bool liked_ = false, lyricsOn_ = false; // as pressed here, or the heart as the player tells it (NetEase)
    double artMs_ = 0; // a new picture fades in from then
    // Pressed play/pause, until the session agrees (or a second passes).
    std::optional<bool> playingShown_;
    double playingAt_ = 0;
    // Dragging along the progress bar; after the release the bar holds the asked position until the
    // session's timeline catches up.
    bool dragging_ = false;
    bool closing_ = false;
    float dragFraction_ = 0;
    std::optional<int64_t> seekTo_;
    double seekAt_ = 0;
    Part hover_ = Part::None, pressed_ = Part::None;
    bool tracking_ = false;
    ULONGLONG lastClosed_ = 0;
    kit::States states_;
};

} // namespace atrium
