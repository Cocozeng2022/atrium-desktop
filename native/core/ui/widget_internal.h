// Internal types, constants, and helpers shared across desktop widget modules.
#pragma once

#include "motion.h"
#include "ui/desktop_widgets.h"

#include <oleidl.h>

#include <string>
#include <unordered_set>
#include <vector>

namespace atrium {

struct DesktopWidgets::Widget {
    WidgetKind kind = WidgetKind::Clock;
    WidgetSize size = WidgetSize::Small;
    int col = 0, row = 0, downCol = 0;
    int savedCol = 0, savedRow = 0;
    bool overflowHidden = false;
    std::wstring display;
    bool displayActive = true;
    std::unique_ptr<Surface> surface;
    bool down = false, dragging = false;
    bool hover = false;    // the mouse is over it: the resize grip shows
    motion::Follow gripFade;
    bool tracking = false; // TrackMouseEvent asked for its WM_MOUSELEAVE
    bool resizing = false; // dragged by the grip
    bool selecting = false; // pressed in the note being typed: a drag selects its text
    bool growLeft = false; // the selected grip is at the bottom left
    WidgetSize downSize = WidgetSize::Small;
    POINT downAt{};
    RECT downRect{}, glideFrom{}, glideTo{};
    double glideMs = 0;
    WidgetContent content;
    MusicBars bars;              // a music widget's five bars, following the player's level
    double barsMs = 0;           // their last step
    float shownScroll = 0;       // an organizer's view, gliding to content.scroll
    double scrollMs = 0;         // its last frame while it glides
    std::vector<WidgetHit> hits; // of the last paint
    winrt::com_ptr<IDropTarget> dropTarget;
    std::wstring shelfDragPath;
    bool shelfDragging = false;
    int shelfPending = -1;   // the gap the pointer rests over, taken after kShelfRestMs
    double shelfPendingMs = 0;
    int shelfEdge = 0;       // ShelfDragEdge where the pointer rests, and since when
    double shelfEdgeMs = 0;
    ULONGLONG photoAt = 0;       // when the photo was last changed
    unsigned photoGen = 0;       // the photo being read
    struct ShadowCache {
        winrt::com_ptr<ID2D1Device> device;
        winrt::com_ptr<ID2D1CommandList> shadow;
        float w = 0, h = 0, scale = 0;
    } shadow;
    std::unordered_set<std::wstring> shelfKeys;
};

namespace widget_detail {

inline constexpr float kMargin = design::kWidgetMargin;
inline constexpr float kGrip = design::kSpaceXxl; // DIP: the corner that resizes a widget when dragged
inline constexpr double kGlideMs = 240;
inline constexpr UINT_PTR kTickTimer = 1, kGlideTimer = 3, kSafetyTimer = 4, kCaretTimer = 5, kSaveTimer = 6, kRestackFollowupTimer = 7;
inline constexpr UINT_PTR kShelfDragTimer = 8;
inline constexpr double kShelfRestMs = 180, kShelfEdgeMs = 450; // as Launchpad's: neighbours slide aside, a page turns
inline constexpr UINT kCaretMs = 530, kSaveMs = 800;
inline constexpr UINT kSafetyNormalMs = 3000, kSafetyShowDesktopMs = 250, kFollowupFirstMs = 40, kFollowupSecondMs = 140;
inline constexpr ULONGLONG kPhotoMs = 10 * 60 * 1000; // a new photo every ten minutes
inline constexpr size_t kMaxNoteText = 8192, kMaxReminderText = 512, kMaxShelfPins = 200;
inline constexpr const wchar_t* kHostClass = L"AtriumWidgetsHost";
inline constexpr UINT WM_WIDGET_REMOVE = WM_APP + 1;    // lParam Widget*: removed once its own message is done
inline constexpr UINT WM_WIDGET_RESTACK = WM_APP + 2;   // a burst of window events, one restack
inline constexpr UINT WM_WIDGET_PHOTO = WM_APP + 3;     // lParam PhotoRead*: a photo was read
inline constexpr UINT WM_WIDGET_WEATHER = WM_APP + 4;   // a new forecast (WeatherSource::Latest)
inline constexpr UINT WM_WIDGET_BLUETOOTH = WM_APP + 5; // the Bluetooth batteries changed (BluetoothBatteries::Latest)
inline constexpr UINT WM_WIDGET_MEDIA = WM_APP + 6;     // lParam: a MediaSnapshot (TakePosted), the music widget's session
inline constexpr UINT WM_WIDGET_SHELF = WM_APP + 7;     // the desktop's items changed (DesktopShelf::Latest)
inline constexpr UINT WM_WIDGET_BEAT = WM_APP + 8;      // the music came back after a quiet: the bars move again

struct PhotoRead {
    void* widget;
    unsigned gen;
    std::wstring path;
    IconImage image;
};

const wchar_t* NameOf(WidgetKind kind);
bool ParseKind(const std::wstring& name, WidgetKind& kind);
std::wstring ClampText(std::wstring text, size_t max);
std::wstring LocalCity();

inline const wchar_t* SizeName(WidgetSize s) { return s == WidgetSize::Small ? L"small" : s == WidgetSize::Medium ? L"medium" : L"large"; }
inline WidgetSize ParseSize(const std::wstring& s) { return s == L"large" ? WidgetSize::Large : s == L"medium" ? WidgetSize::Medium : WidgetSize::Small; }
inline bool Editable(WidgetKind k) { return k == WidgetKind::Notes || k == WidgetKind::Reminders; }
inline bool Resizable(WidgetKind k)
{
    return (int(WidgetSupports(k, WidgetSize::Small)) + int(WidgetSupports(k, WidgetSize::Medium)) + int(WidgetSupports(k, WidgetSize::Large))) > 1;
}
inline WidgetSize DefaultWidgetSize(WidgetKind k)
{
    for (WidgetSize s : {WidgetSize::Medium, WidgetSize::Large, WidgetSize::Small})
        if (WidgetSupports(k, s))
            return s;
    return WidgetSize::Small;
}

} // namespace widget_detail

} // namespace atrium
