// A short list scrolling inside a panel (the control centre's pages), after macOS's: the wheel moves
// a target and the list glides there; its ends fade only where there is more past them; an overlay
// scroller (no track) shows while it moves, when the list opens with more than it shows, and fades.
#pragma once

#include "motion.h"
#include "design_tokens.h"

#include <algorithm>
#include <cmath>

namespace atrium {

class ListScroll {
public:
    static constexpr float kFade = 14;                  // DIP: an end's fade, at most
    static constexpr double kShownMs = design::kControlScrollbarFade, kOutMs = 260; // the scroller: up after the last move, then out

    float Offset() const { return offset_; }
    float Max() const { return std::max(0.f, content_ - view_); }
    bool Scrolls() const { return content_ > view_ + 0.5f; }
    // How deep each end fades (DIP): as far as there is more past it, up to kFade, so a fade grows and
    // shrinks with the scrolling instead of popping at an end.
    float TopFade() const { return Scrolls() ? std::min(kFade, offset_) : 0.f; }
    float BottomFade() const { return Scrolls() ? std::min(kFade, Max() - offset_) : 0.f; }

    // The rows' height and the room they show in (DIP); the offset stays in range.
    void Fit(float content, float view)
    {
        content_ = content, view_ = view;
        target_ = std::clamp(target_, 0.f, Max());
        offset_ = std::clamp(offset_, 0.f, Max());
    }
    void Reset()
    {
        offset_ = target_ = 0;
        lastMs_ = 0;
        shownMs_ = -1e9;
    }
    // A wheel or touchpad turn (WHEEL_DELTA units, positive: towards the top), `step` DIP a notch.
    bool Wheel(int delta, float step, double nowMs)
    {
        if (!Scrolls() || delta == 0)
            return false;
        target_ = std::clamp(target_ - float(delta) / 120.f * step, 0.f, Max());
        shownMs_ = nowMs; // at an end too: the scroller says where the list is
        return true;
    }
    // [top, bottom) of the rows (DIP) in view at once (the current row as a page opens).
    void Reveal(float top, float bottom)
    {
        if (top < target_)
            target_ = top;
        else if (bottom > target_ + view_)
            target_ = bottom - view_;
        offset_ = target_ = std::clamp(target_, 0.f, Max());
    }
    void Flash(double nowMs)
    {
        if (Scrolls())
            shownMs_ = nowMs;
    }
    // Glides the offset to the target; true while it moves.
    bool Step(double nowMs)
    {
        const double dt = lastMs_ > 0 ? std::clamp(nowMs - lastMs_, 0.0, 100.0) : 0;
        lastMs_ = nowMs;
        if (std::fabs(target_ - offset_) < 0.25f) {
            offset_ = target_;
            return false;
        }
        offset_ = motion::Approach(offset_, target_, dt, 18);
        shownMs_ = nowMs;
        return true;
    }
    // The scroller's opacity, 0..1.
    float ScrollerAlpha(double nowMs) const
    {
        if (!Scrolls())
            return 0;
        const double since = nowMs - shownMs_;
        return since < kShownMs ? 1.f : float(std::clamp(1 - (since - kShownMs) / kOutMs, 0.0, 1.0));
    }

private:
    float offset_ = 0, target_ = 0, content_ = 0, view_ = 0;
    double lastMs_ = 0, shownMs_ = -1e9;
};

} // namespace atrium
