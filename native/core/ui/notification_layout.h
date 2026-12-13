// Stable popup viewport: arrivals move cards instead of resizing their glass window.
#pragma once

#include "bar_edge.h"
#include "notice.h"

#include <shellapi.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace atrium::notification {

struct PopupLayout {
    RECT rect;
    float viewHeight, contentHeight;
    float contentTop; // notification centre reserves its control capsule above the cards
};

// A column in a corner of the work area, its full height: the newest card at the corner. The
// notification centre's controls are at the corner's end (above the cards at the top, below them
// at the bottom), so scrolling never hides them.
inline PopupLayout CornerLayout(const RECT& work, float scale, float width, float card, float gap, float edge, size_t count, float controls, bool left,
                                bool bottom)
{
    const int availableW = std::max(1L, work.right - work.left), availableH = std::max(1L, work.bottom - work.top);
    const int margin = std::clamp(int(std::lround(edge * scale)), 0, (std::min(availableW, availableH) - 1) / 2);
    const int w = std::clamp(int(std::lround(width * scale)), 1, availableW - 2 * margin);
    const int h = availableH - 2 * margin;
    const LONG x = left ? work.left + margin : work.right - margin - w, top = work.top + margin;
    const float reserved = std::min(controls, float(h) / scale);
    return {{x, top, x + w, top + h}, float(h) / scale - reserved, count ? float(count) * card + float(count - 1) * gap : 0.f, bottom ? 0.f : reserved};
}

inline PopupLayout TopRightLayout(const RECT& work, float scale, float width, float card, float gap, float edge, size_t count, float controls = 0)
{
    return CornerLayout(work, scale, width, card, gap, edge, count, controls, false, false);
}

// Centre a popup on the clicked bell along the bar, retaining PopupRect's monitor margins.
inline RECT AtBell(RECT button, RECT bell, RECT work, BarEdge edge, LONG margin)
{
    const LONG w = button.right - button.left, h = button.bottom - button.top;
    if (w <= 0 || h <= 0 || work.right - work.left < w + 2 * margin || work.bottom - work.top < h + 2 * margin)
        return {};
    if (Vertical(edge)) {
        const LONG y = std::clamp(bell.top + (bell.bottom - bell.top - h) / 2, work.top + margin, work.bottom - margin - h);
        button.top = y;
        button.bottom = y + h;
    } else {
        const LONG x = std::clamp(bell.left + (bell.right - bell.left - w) / 2, work.left + margin, work.right - margin - w);
        button.left = x;
        button.right = x + w;
    }
    return button;
}

// A corner centre uses a full-height scrolling window. Keep its far end clear of the button,
// even when a long list is open. If its own controls are here already, use those instead.
inline bool ReserveQuickClear(RECT& work, RECT column, RECT button, bool bottom, LONG minimumHeight, LONG gap)
{
    if (button.right + gap <= column.left || button.left - gap >= column.right || button.bottom + gap <= column.top || button.top - gap >= column.bottom)
        return true;
    if (bottom) {
        if (column.bottom - button.bottom < minimumHeight + gap)
            return false;
        work.top = button.bottom;
    } else {
        if (button.top - column.top < minimumHeight + gap)
            return false;
        work.bottom = button.top;
    }
    return true;
}

inline float CardTop(size_t index, float card, float gap, float scroll) { return float(index) * (card + gap) - scroll; }

inline bool AcceptsNotificationPopup(QUERY_USER_NOTIFICATION_STATE state, bool quietIsOurs, bool fullScreenInFront, bool notifyFullscreen, bool gameInFront)
{
    switch (state) {
    case QUNS_ACCEPTS_NOTIFICATIONS:
    case QUNS_APP:
    case QUNS_BUSY: return !fullScreenInFront || (notifyFullscreen && !gameInFront);
    case QUNS_QUIET_TIME: return quietIsOurs && (!fullScreenInFront || (notifyFullscreen && !gameInFront));
    case QUNS_RUNNING_D3D_FULL_SCREEN:
    case QUNS_PRESENTATION_MODE:
    case QUNS_NOT_PRESENT:
    default: return false;
    }
}

bool HasExternalId(const Notice& notice, uint32_t externalId);
void AddExternalId(Notice& notice, uint32_t externalId);
// True when `existing` should be removed by `withdrawal` (`unread == false`).
// For `externalId != 0`, removes that id from `existing.externalIds` and returns true only once none remain.
bool WithdrawNotice(Notice& existing, const Notice& withdrawal);

} // namespace atrium::notification
