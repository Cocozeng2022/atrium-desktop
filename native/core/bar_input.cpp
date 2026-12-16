#include "bar.h"
#include "clock.h"
#include "localization.h"
#include "log.h"
#include "render/capture.h"
#include "render/ui_font.h"
#include "shell/shell_taskbar.h"
#include "shell/task_rules.h"
#include "ui/surface.h"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace atrium {

LRESULT CALLBACK Bar::InputProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<Bar*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return self ? self->OnInput(h, m, w, l) : DefWindowProcW(h, m, w, l);
}

POINT Bar::LayoutPoint(POINT client) const
{
    RECT cr{};
    GetClientRect(input_, &cr);
    return EdgeFrame{edge_, cr}.FromArea(client);
}

RECT Bar::EdgeZone() const { return BarEdgeZone(edge_, window_, monitor_, scene_.bar); }

std::wstring Bar::HitTest(POINT pt) const
{
    const int pad = touchActive_ ? std::max(2, Px(6, scale_)) : 0;
    for (const auto& hit : hits_) {
        RECT r = hit.rect;
        if (pad > 0)
            InflateRect(&r, pad, pad);
        if (PtInRect(&r, pt))
            return hit.key;
    }
    return {};
}

namespace {

bool IsPopupBarEntry(const std::wstring& hit)
{
    return hit == kStartKey || hit == kNotifyKey || hit == kLaunchpadKey || hit == kSpotlightKey || hit == kTrayKey || hit == kStatusKey || hit == kClockKey ||
           hit == kStacksKey || hit == kMusicKey || hit == kMoreKey;
}

bool IsDismissableForegroundMenu(HWND fg, HWND barInput, HWND barVisual)
{
    if (!fg || fg == barInput || fg == barVisual || !IsWindow(fg))
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId())
        return true; // any Atrium popup or GlassMenu
    wchar_t cls[64] = {};
    GetClassNameW(fg, cls, int(std::size(cls)));
    if (wcscmp(cls, L"#32768") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 || wcscmp(cls, L"NotifyIconOverflowWindow") == 0 ||
        wcscmp(cls, L"Xaml_WindowedPopupClass") == 0)
        return true;
    const LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    const LONG_PTR ex = GetWindowLongPtrW(fg, GWL_EXSTYLE);
    return (style & WS_POPUP) != 0 && (style & WS_CAPTION) == 0 && (ex & WS_EX_APPWINDOW) == 0 && (ex & (WS_EX_TOOLWINDOW | WS_EX_TOPMOST)) != 0;
}

} // namespace

LRESULT Bar::HandleMouseActivate(HWND h, LPARAM l)
{
    onInteract();
    // Never take focus from the user's app when clicking app icons, IME, Show Desktop, or empty
    // bar space with no menu open. Activate for popup-opening entries (so existing menus dismiss
    // and the new panel opens in one click with legal foreground rights) and for empty bar space
    // while a popup/tray menu is in front (#458).
    POINT cur;
    GetCursorPos(&cur);
    ScreenToClient(h, &cur);
    cur = LayoutPoint(cur);
    const std::wstring hit = HitTest(cur);
    if (HIWORD(l) == WM_LBUTTONDOWN && IsPopupBarEntry(hit)) {
        previousForeground_ = GetForegroundWindow();
        if (previousForeground_ == input_ || previousForeground_ == visual_)
            previousForeground_ = nullptr;
        return MA_ACTIVATE;
    }
    if (hit.empty() && HIWORD(l) == WM_LBUTTONDOWN && IsDismissableForegroundMenu(GetForegroundWindow(), input_, visual_))
        return MA_ACTIVATE;
    return MA_NOACTIVATE;
}

void Bar::HandleMouseMove(HWND h, WPARAM w, POINT pt)
{
    onInteract();
    if (dragging_) {
        UpdateDrag(pt);
        return;
    }
    const int baseDrag = std::max(4, GetSystemMetrics(Vertical(edge_) ? SM_CYDRAG : SM_CXDRAG));
    const int alongDrag = touchActive_ ? std::max(baseDrag, Px(28, scale_)) : baseDrag;
    const int dx = std::abs(pt.x - pressPt_.x);
    const int dy = std::abs(pt.y - pressPt_.y);
    if (pressedLeft_ && !pressed_.empty() && !IsEntry(pressed_) && (w & MK_LBUTTON) && dx > alongDrag && dx >= dy) {
        BeginDrag(pt);
        return;
    }
    // Remember brief visits; only the current cursor samples determine approach or retreat above it.
    if (float(pt.y) >= scene_.bar.top)
        near_.Update(scene_.bar, {float(pt.x), float(pt.y)}, scale_, settings_.nearEnter, settings_.nearLeave);
    if (!tracking_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
        tracking_ = TrackMouseEvent(&tme) != FALSE;
        SetRegion(true); // magnified icons reach above the shape
    }
    const std::wstring hover = HitTest(pt);
    const bool magnify = scene_.magnify > 1.001f;
    // Of the pointer's height only its side of the glass's top edge matters to the wave.
    const bool crossed = (scene_.pointerY < scene_.bar.top) != (float(pt.y) < scene_.bar.top);
    if (hover != scene_.hoverKey || (magnify && (scene_.pointerX != float(pt.x) || crossed))) {
        if (hover != scene_.hoverKey) {
            appVolumeWheel_.Reset();
            scene_.hoverKey = hover;
            // Highlighting a button sends a gentle ripple through the glass; a bare
            // move across empty bar stays calm. The full wave is reserved for a press.
            if (!hover.empty() && !pressedLeft_) {
                scene_.rippleX = float(pt.x);
                scene_.rippleY = float(pt.y);
                scene_.rippleMs = ClockMs();
                scene_.rippleSoft = true;
            }
            // With a preview up, the next app's windows follow the pointer without the tooltip's delay.
            const bool quick = previewShown_ || (previewOpen && previewOpen());
            HideTooltip();
            if (!hover.empty())
                SetTimer(h, kTooltipTimer, quick ? kPreviewSwapMs : kTooltipDelayMs, nullptr);
        }
        scene_.pointerX = float(pt.x);
        WatchNear(false); // current cursor Y and near flags belong to this same snapshot
        Publish();
    } else if (magnify && float(pt.y) < scene_.bar.top) {
        WatchNear(); // above the glass a move straight up may end the early response: published if it did
    }
}

bool Bar::HandleInputTimer(HWND h, WPARAM w)
{
    switch (w) {
    case kAudioFeedbackTimer: HideTooltip(); return true;
    case kDisplayTimer: WatchDisplays(); return true;
    case kRenderWatchTimer: WatchRender(); return true;
    case kCoverTimer:
        KillTimer(h, kCoverTimer);
        coverPending_ = false;
        UpdateCover();
        return true;
    case kTooltipTimer:
        KillTimer(h, kTooltipTimer);
        if (pressed_.empty() && !dragging_)
            ShowTooltip();
        return true;
    case kFileHoverTimer:
        KillTimer(h, kFileHoverTimer);
        if (!fileHoverKey_.empty() && !IsEntry(fileHoverKey_) && onFileDragHover)
            onFileDragHover(fileHoverKey_);
        return true;
    case kGuardTimer: {
        const bool wantReserve = visible_ && settings_.bar && settings_.autoHide == L"never" && settings_.barReserve;
        if (wantReserve) {
            if (appBar_.NeedsRefresh())
                Relayout();
        } else if (appBar_.Active()) {
            UpdateAppBar(nullptr, RECT{}, 0);
        }
        GuardStacking(nullptr);
        return true;
    }
    case kSlideTimer:
        KillTimer(h, kSlideTimer);
        if (tucked_ && !slidOut_) {
            slidOut_ = true;
            Log(L"bar: hidden (slid out)");
            Relayout(); // hides the windows; the render thread rests
            WatchNear(); // nothing to answer now: let it fall back
        }
        return true;
    case kPointerTimer: WatchPointer(); return true;
    case kNearTimer: WatchNear(); return true;
    case kTouchHoldTimer: HandleTouchHold(h); return true;
    case kAppBarRemoveTimer:
        if (appBar_.RemovePending())
            UpdateAppBar(nullptr, RECT{}, 0);
        if (!appBar_.RemovePending())
            KillTimer(h, kAppBarRemoveTimer);
        return true;
    default: return false;
    }
}

void Bar::HandleButtonUp(UINT m, WPARAM w, POINT pt)
{
    if (dragging_) {
        // Dropped well above or below the bar: cancel, like the system taskbar.
        const int mid = int((scene_.bar.top + scene_.bar.bottom) / 2);
        EndDrag(std::abs(pt.y - mid) <= int(scene_.bar.bottom - scene_.bar.top));
        ReleaseCapture();
        POINT cur;
        GetCursorPos(&cur);
        if (WindowFromPoint(cur) != input_) { // released off the bar: no hover is left
            tracking_ = false;
            SetRegion(false);
            scene_.hoverKey.clear();
            scene_.pointerX = scene_.pointerY = -1;
            Publish();
        }
        return;
    }
    const std::wstring key = HitTest(pt);
    const bool same = !pressed_.empty() && key == pressed_;
    pressed_.clear();
    pressedLeft_ = false;
    scene_.pressedKey.clear();
    ReleaseCapture();
    Publish();
    if (!same)
        return;
    if (m == WM_LBUTTONUP && (w & MK_CONTROL) && !(w & MK_SHIFT) && HandleAppAudio(key, 0, true))
        return;
    // Shift+click starts a new instance, as on the Windows taskbar.
    const bool launch = m == WM_MBUTTONUP || (w & MK_SHIFT);
    if (IsEntry(key)) {
        if (m == WM_LBUTTONUP)
            ClickEntry(key);
    } else if (launch ? bool(onLaunch) : bool(onActivate)) {
        auto t = std::ranges::find_if(items_, [&](const TaskItem& i) { return i.key == key; });
        // Several windows: when enabled, left click (without Shift) presents the picker (as on the Windows
        // taskbar), so the window is chosen there; only a card in it brings a window forward.
        if (m == WM_LBUTTONUP && !launch && settings_.clickWindowPicker && t != items_.end() && ClickOpensWindowPicker(t->windows.size()) &&
            ShowPreviewFor(key))
            return;
        // Starting an app (or another instance) hops its icon, as in the macOS Dock.
        if (t != items_.end() && (launch || t->windows.empty()))
            Bounce(key);
        (launch ? onLaunch : onActivate)(key);
    }
}

// A click on one of the bar's own entries: what it opens, above its rectangle.
void Bar::ClickEntry(const std::wstring& key)
{
    const RECT anchor = EntryRect(key);
    if (key == kMoreKey && onOverflow)
        onOverflow(hidden_, anchor);
    for (auto [k, f] : {std::pair{kStartKey, &onStartClick}, {kNotifyKey, &onNotifyClick}, {kTrayKey, &onTrayClick}, {kStatusKey, &onStatusClick}})
        if (key == k && *f)
            (*f)(anchor);
    for (auto [k, f] : {std::pair{kClockKey, &onClockClick}, {kDesktopKey, &onDesktopClick}, {kImeKey, &onImeClick}})
        if (key == k && *f)
            (*f)();
    if ((key == kLaunchpadKey || key == kSpotlightKey || key == kMusicKey || key == kStacksKey) && onExtraClick)
        onExtraClick(key, anchor);
}

void Bar::HandleCaptureChanged(HWND h, LPARAM l)
{
    if (reinterpret_cast<HWND>(l) != h && dragging_) {
        EndDrag(false); // capture taken away (e.g. a system menu opened)
        SetRegion(false);
    } else if (reinterpret_cast<HWND>(l) != h && (!pressed_.empty() || pressedLeft_)) {
        pressed_.clear();
        pressedLeft_ = false;
        scene_.pressedKey.clear();
        Publish();
    }
}

void Bar::HandleMouseWheel(HWND h, WPARAM w, LPARAM l)
{
    onInteract();
    POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    ScreenToClient(h, &p);
    const std::wstring over = HitTest(LayoutPoint(p));
    if (dragging_ || !pressed_.empty()) {
        appVolumeWheel_.Reset();
        return;
    }
    if (over == kStatusKey) {
        appVolumeWheel_.Reset();
        const int notches = GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA;
        if (notches && onStatusWheel)
            onStatusWheel(notches);
    } else if (settings_.taskbarAppVolume && !IsEntry(over)) {
        const int notches = appVolumeWheel_.Add(over, GET_WHEEL_DELTA_WPARAM(w));
        if (notches)
            HandleAppAudio(over, notches * static_cast<int>(settings_.taskbarAppVolumeStep), false);
    } else {
        appVolumeWheel_.Reset();
    }
}

void Bar::HandleRightButtonUp(HWND h, POINT pt)
{
    onInteract();
    if (dragging_)
        return;
    const std::wstring key = HitTest(pt);
    // Menus open on the inner side of the bar (beyond icons the pointer magnified), without the tooltip.
    HideTooltip();
    KillTimer(h, kTooltipTimer);
    const POINT screen = EdgeFrame{edge_, window_}.ToArea(POINT{pt.x, 0});
    if (!key.empty() && !IsEntry(key) && onItemMenu)
        onItemMenu(key, screen);
    else if (key == kStartKey && onStartMenu) // the logo: Windows' Start button menu (Win+X)
        onStartMenu(screen);
    else if (onContextMenu)
        onContextMenu(screen);
}

LRESULT Bar::OnInput(HWND h, UINT m, WPARAM w, LPARAM l)
{
    constexpr ULONGLONG kTouchMouseSuppressMs = 600;
    const ULONGLONG tickNow = GetTickCount64();
    if (!touch_.Active() && tickNow - lastTouchTick_ > kTouchMouseSuppressMs) {
        touchActive_ = false;
        suppressTouchMouse_ = false;
    }
    const bool compatMouse = (m == WM_LBUTTONDOWN || m == WM_LBUTTONUP || m == WM_LBUTTONDBLCLK || m == WM_MOUSEMOVE);
    if (compatMouse && (suppressTouchMouse_ || (settings_.touchGestures && touch_.Active() && IsTouchSynthesizedMouse(GetMessageExtraInfo()))))
        return 0;
    if ((m == WM_RBUTTONDOWN || m == WM_RBUTTONUP) && settings_.touchGestures && IsTouchSynthesizedMouse(GetMessageExtraInfo()))
        return 0;
    auto mousePt = [&] { return LayoutPoint({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); };
    if (m == AppBarNotice() && AppBarNotice()) {
        if (w == ABN_POSCHANGED) { // another app bar or the taskbar moved: claim the strip again
            appBar_.InvalidatePos();
            Relayout();
        }
        return 0;
    }
    switch (m) {
    case WM_BAR_AUDIO: ReceiveAppAudio(); return 0;
    case WM_BAR_LAYOUT: {
        layoutPending_ = false;
        const HMONITOR beforeMon = hmonitor_;
        const RECT beforeRect = monitor_;
        const float beforeScale = scale_;
        const BarEdge beforeEdge = edge_;
        if (w == 1)
            RefreshDisplays();
        else
            Relayout();
        if (beforeMon &&
            (hmonitor_ != beforeMon || !EqualRect(&monitor_, &beforeRect) || scale_ != beforeScale || edge_ != beforeEdge || settings_.taskbarApps != L"all"))
            GuardStacking(L"display");
        return 0;
    }
    case WM_MOUSEACTIVATE: return HandleMouseActivate(h, l);
    case WM_CLOSE:
        if (onCloseRequest)
            onCloseRequest();
        return 0;
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERCAPTURECHANGED:
        if (HandleTouchPointer(h, m, w, l))
            return 0;
        break;
    case WM_POINTERLEAVE: HandleTouchPointerLeave(h, w); break;
    case WM_TOUCH: HandleTouchFallback(h, w, l); return 0;
    case WM_MOUSEMOVE: HandleMouseMove(h, w, mousePt()); return 0;
    case WM_TIMER:
        if (HandleInputTimer(h, w))
            return 0;
        break;
    case WM_MOUSELEAVE:
        appVolumeWheel_.Reset();
        tracking_ = false;
        HideTooltip();
        if (!dragging_) {
            SetRegion(false);
            scene_.hoverKey.clear(), scene_.pressedKey.clear(), scene_.pointerX = scene_.pointerY = -1;
            pressed_.clear(), pressedLeft_ = false;
            Publish();
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN: HandleButtonDown(h, m, w, mousePt()); return 0;
    case WM_LBUTTONUP:
    case WM_MBUTTONUP: HandleButtonUp(m, w, mousePt()); return 0;
    case WM_CAPTURECHANGED: HandleCaptureChanged(h, l); return 0;
    case WM_MOUSEWHEEL: HandleMouseWheel(h, w, l); return 0;
    case WM_RBUTTONUP: HandleRightButtonUp(h, mousePt()); return 0;
    default: break;
    }
    return DefWindowProcW(h, m, w, l);
}

void Bar::HandleButtonDown(HWND h, UINT m, WPARAM w, POINT pt)
{
    pressed_ = HitTest(pt);
    // A press drops the window picker — except on an app whose click presents it again (several
    // windows, without Shift): the click that lands there keeps it up instead of blinking it away and back.
    if (m == WM_LBUTTONDOWN && !(w & MK_SHIFT) && ClickShowsWindowPicker(pressed_)) {
        KillTimer(h, kTooltipTimer);
        tooltip_->Hide(false);
    } else {
        HideTooltip();
        if (onPreviewClose)
            onPreviewClose(); // a press on the bar: the preview gives way
        if (m == WM_LBUTTONDOWN && pressed_.empty() && onBlankPress)
            onBlankPress();
    }
    pressedLeft_ = m == WM_LBUTTONDOWN;
    pressPt_ = pt;
    scene_.pressedKey = pressed_;
    if (m == WM_LBUTTONDOWN) { // the glass gives way under the press
        scene_.rippleX = float(pt.x);
        scene_.rippleY = float(pt.y);
        scene_.rippleMs = ClockMs();
        scene_.rippleSoft = false;
    }
    SetCapture(h);
    Publish();
}

void Bar::BeginDrag(POINT pt)
{
    int from = -1;
    for (int i = 0; i < int(scene_.items.size()); ++i)
        if (scene_.items[size_t(i)].key == pressed_)
            from = i;
    if (from < 0)
        return;
    const auto& plate = scene_.items[size_t(from)].plate;
    if (input_)
        KillTimer(input_, kTouchHoldTimer);
    dragging_ = true;
    dragKey_ = pressed_;
    HideTooltip();
    if (onPreviewClose)
        onPreviewClose();
    dragInsert_ = from;
    grabDx_ = pressPt_.x - int((plate.left + plate.right) / 2);
    dragX_ = pt.x;
    scene_.pressedKey.clear();
    Relayout();
}

void Bar::UpdateDrag(POINT pt)
{
    dragX_ = pt.x;
    const int limit = std::max(std::min(shown_, int(items_.size())) - 1, 0);
    if (limit == 0 || pitch_ <= 0) {
        dragInsert_ = 0;
        Relayout();
        return;
    }
    int pinnedShown = 0;
    while (pinnedShown <= limit && items_[size_t(pinnedShown)].pinned)
        ++pinnedShown;
    int from = -1;
    for (int i = 0; i <= limit; ++i)
        if (items_[size_t(i)].key == dragKey_) {
            from = i;
            break;
        }
    int minSlot = 0;
    int maxSlot = limit;
    if (from >= 0) {
        if (items_[size_t(from)].pinned)
            maxSlot = std::max(pinnedShown - 1, 0);
        else
            minSlot = std::min(pinnedShown, limit);
    }
    // Insertion point: the slot whose centre is nearest to the dragged plate's.
    const float centre = float(pt.x - grabDx_);
    const int slot = int(std::lround((centre - float(appsLeft_) - float(plate_) / 2) / float(pitch_)));
    dragInsert_ = std::clamp(slot, minSlot, maxSlot);
    Relayout();
}

void Bar::EndDrag(bool commit)
{
    if (!dragging_)
        return;
    dragging_ = false;
    const std::wstring key = dragKey_;
    dragKey_.clear(), pressed_.clear(), pressedLeft_ = false, scene_.pressedKey.clear();
    const int visibleCount = std::min(shown_, int(items_.size()));
    int from = -1;
    for (int i = 0; i < visibleCount; ++i)
        if (items_[size_t(i)].key == key)
            from = i;
    int insertAt = -1;
    if (from >= 0 && visibleCount > 0) {
        int pinnedShown = 0;
        while (pinnedShown < visibleCount && items_[size_t(pinnedShown)].pinned)
            ++pinnedShown;
        const int minSlot = items_[size_t(from)].pinned ? 0 : std::min(pinnedShown, visibleCount - 1);
        const int maxSlot = items_[size_t(from)].pinned ? std::max(pinnedShown - 1, 0) : (visibleCount - 1);
        insertAt = std::clamp(dragInsert_, minSlot, maxSlot);
    }
    const bool moved = commit && from >= 0 && insertAt >= 0 && insertAt != from && insertAt < int(items_.size());
    if (moved) {
        // Show the new order right away; the model confirms it a moment later
        // with the same order, which then needs no relayout.
        TaskItem t = std::move(items_[size_t(from)]);
        items_.erase(items_.begin() + from);
        items_.insert(items_.begin() + insertAt, std::move(t));
        auto shared = std::ranges::find_if(allItems_, [&](const TaskItem& item) { return item.key == key; });
        if (shared != allItems_.end()) {
            TaskItem movedItem = std::move(*shared);
            allItems_.erase(shared);
            const std::wstring before = insertAt + 1 < int(items_.size()) ? items_[size_t(insertAt) + 1].key : L"";
            auto insertion = std::ranges::find_if(allItems_, [&](const TaskItem& item) { return item.key == before; });
            allItems_.insert(insertion, std::move(movedItem));
        }
    }
    scene_.hoverKey = moved ? key : scene_.hoverKey;
    Relayout(); // the dropped icon slides from the pointer into its slot
    if (moved && onReorder)
        onReorder(key, insertAt);
}

std::wstring Bar::FileDragOver(POINT screen)
{
    onInteract();
    ScreenToClient(input_, &screen);
    std::wstring key = HitTest(LayoutPoint(screen));
    if (IsEntry(key))
        key.clear();
    if (key != fileHoverKey_) {
        fileHoverKey_ = key;
        scene_.hoverKey = key;
        KillTimer(input_, kFileHoverTimer);
        if (!key.empty())
            SetTimer(input_, kFileHoverTimer, kFileHoverDelayMs, nullptr);
        Publish();
    }
    return key;
}

void Bar::FileDragLeave()
{
    KillTimer(input_, kFileHoverTimer);
    fileHoverKey_.clear();
    scene_.hoverKey.clear();
    Publish();
}

RECT Bar::DropBarRect() const
{
    if (!visible_ || tucked_ || slidOut_ || IsRectEmpty(&window_))
        return RECT{};
    return BarRect();
}

bool Bar::ApplyRemoteFileDragOver(POINT screen, std::wstring& keyOut)
{
    keyOut.clear();
    if (!visible_ || tucked_ || slidOut_)
        return false;
    keyOut = FileDragOver(screen);
    return !keyOut.empty() && canOpenFiles && canOpenFiles(keyOut);
}

void Bar::ApplyRemoteFileDragLeave()
{
    if (!fileHoverKey_.empty())
        FileDragLeave();
}

void Bar::ApplyRemoteDropFiles(const std::wstring& key, const std::vector<std::wstring>& files)
{
    FileDragLeave();
    if (!key.empty() && !files.empty() && (!canOpenFiles || canOpenFiles(key)) && onDropFiles)
        onDropFiles(key, files);
}

void Bar::WatchPointer()
{
    if (!covered_ || !visible_) {
        edgeDwell_.Reset();
        KillTimer(input_, kPointerTimer);
        return;
    }
    POINT p{};
    if (!GetCursorPos(&p))
        return;
    const int summonPx = EdgeSummonThicknessPx(RemoteVisible(), scale_);
    const ULONGLONG now = GetTickCount64();
    if (!revealed_) {
        if (!InEdgeSummonZone(edge_, p, monitor_, summonPx)) {
            edgeDwell_.Reset();
            return;
        }
        bool requireDwell = false;
        if (!AllowsMouseEdgeSummon(hmonitor_, &requireDwell)) {
            edgeDwell_.Reset();
            return;
        }
        const EdgeSummonVerdict verdict = requireDwell ? EdgeSummonVerdict::Dwell : EdgeSummonVerdict::Immediate;
        if (!EdgeDwellSatisfied(verdict, edgeDwell_, now))
            return;
        edgeDwell_.Reset();
        revealed_ = true;
        revealedOverGame_ = false;
        leftAt_ = 0;
        UpdateAutoHide();
        return;
    }
    edgeDwell_.Reset();
    const bool blocked = BlocksEdgeReveal(hmonitor_);
    if (revealedOverGame_ && !blocked) {
        revealedOverGame_ = false;
    } else if (!revealedOverGame_ && blocked) {
        revealed_ = false;
        leftAt_ = 0;
        UpdateAutoHide();
        return;
    }
    if (InEdgeRevealZone(edge_, p, window_, monitor_, scene_.bar, summonPx) || dragging_ || (keepShown && keepShown()) || now < summonGraceUntil_) {
        leftAt_ = 0;
        return;
    }
    if (!leftAt_)
        leftAt_ = now;
    else if (now - leftAt_ >= kLeaveMs) {
        revealed_ = false;
        revealedOverGame_ = false;
        leftAt_ = 0;
        UpdateAutoHide();
    }
}

void Bar::WatchNear(bool publish)
{
    const bool available = visible_ && !tucked_ && !slidOut_;
    const bool watching = available && scene_.magnify > 1.001f && (scene_.earlyRise || scene_.earlyMagnify);
    POINT screenP{};
    POINT p{};
    bool hasCursor = false;
    if (watching || scene_.pointerX >= 0) {
        if (!GetCursorPos(&screenP))
            return;
        p = screenP;
        if (!ScreenToClient(input_, &p))
            return;
        p = LayoutPoint(p);
        hasCursor = true;
    }
    const bool changed = near_.Sample(scene_, {float(p.x), float(p.y)}, settings_.nearEnter, settings_.nearLeave, available);
    nearX_ = scene_.nearX, nearRise_ = scene_.nearRise, nearMagnify_ = scene_.nearMagnify;
    if (changed && publish)
        Publish();
    if (nearTimerMs_ != 0 && input_ && hasCursor) {
        const bool moved = screenP.x != lastNearCursor_.x || screenP.y != lastNearCursor_.y;
        lastNearCursor_ = screenP;
        const float margin = (float(std::max(settings_.nearEnter, settings_.nearLeave)) + 48.f) * scale_;
        const bool closeToBar = float(p.x) >= scene_.bar.left - margin && float(p.x) <= scene_.bar.right + margin && float(p.y) >= scene_.bar.top - margin &&
                                float(p.y) <= scene_.bar.bottom + margin;
        const UINT wantMs = (available && (changed || (moved && (closeToBar || scene_.nearX >= 0)))) ? kNearMs : kNearIdleMs;
        if (wantMs != nearTimerMs_) {
            nearTimerMs_ = wantMs;
            SetTimer(input_, kNearTimer, nearTimerMs_, nullptr);
        }
    }
}

void Bar::UpdateNearWatch()
{
    const bool wanted = settings_.magnify > 1.001f && ((settings_.hoverRise && settings_.riseNear) || settings_.magnifyNear);
    if (visible_ && !tucked_ && !slidOut_ && wanted) {
        if (nearTimerMs_ == 0) {
            nearTimerMs_ = kNearMs;
            SetTimer(input_, kNearTimer, nearTimerMs_, nullptr);
        }
    } else {
        KillTimer(input_, kNearTimer);
        nearTimerMs_ = 0;
        near_.Reset();
        if (nearX_ >= 0 || nearRise_ || nearMagnify_) {
            nearX_ = scene_.nearX = -1;
            nearRise_ = nearMagnify_ = scene_.nearRise = scene_.nearMagnify = false;
            Publish();
        }
    }
}

// An app with several windows: a click on it presents them (the picker) instead of one window in turn.
bool Bar::ClickShowsWindowPicker(const std::wstring& key) const
{
    if (!settings_.clickWindowPicker || IsEntry(key))
        return false;
    auto item = std::ranges::find_if(items_, [&](const TaskItem& t) { return t.key == key; });
    return item != items_.end() && ClickOpensWindowPicker(item->windows.size());
}

// An app with windows: its windows, previewed, above its icon (as the Windows taskbar). The hover
// shows them after a moment; a click on an app with several opens them at once.
bool Bar::ShowPreviewFor(const std::wstring& key)
{
    if (!onPreview || IsEntry(key))
        return false;
    auto hit = std::ranges::find_if(hits_, [&](const Hit& h) { return h.key == key; });
    auto item = std::ranges::find_if(items_, [&](const TaskItem& t) { return t.key == key; });
    if (hit == hits_.end() || item == items_.end() || item->windows.empty())
        return false;
    const int rise = scene_.magnify > 1.001f ? rise_ : 0;
    const POINT tip = EdgeFrame{edge_, window_}.ToArea(POINT{(hit->rect.left + hit->rect.right) / 2, int(scene_.bar.top) - rise});
    tooltip_->Hide(false);
    previewShown_ = true;
    onPreview(key, item->windows, tip);
    return true;
}

std::wstring FormatNetworkTooltip(const SystemStatus& st)
{
    auto wifiLine = [](const std::wstring& n, int s) { return s >= 0 ? TrFormat(L"Wi-Fi %s · signal %d%%", n.c_str(), s) : TrFormat(L"Wi-Fi %s", n.c_str()); };
    if (st.links.size() < 2)
        return !st.connected ? (st.airplane ? Tr(L"Airplane mode") : Tr(L"No network")) : st.wifi ? wifiLine(st.network, st.signal) : st.network;
    std::wstring out;
    size_t n = 0;
    auto add = [&](bool primary) {
        for (const auto& l : st.links)
            if (l.primary == primary && n < 3) {
                const std::wstring& name = l.network.empty() ? l.alias : l.network;
                out += (n++ ? L"\n" : L"") + (l.kind == NetworkLink::Kind::Wifi ? wifiLine(name, l.signal) : name);
            }
    };
    add(true);
    add(false);
    return st.links.size() > 3 ? out + L'\n' + TrFormat(L"+%d more", int(st.links.size() - 3)) : out;
}

std::wstring Bar::TooltipText(const std::wstring& key) const
{
    if (key == kStartKey)
        return Tr(L"Start");
    if (key == kLaunchpadKey)
        return Tr(L"Launchpad");
    if (key == kSpotlightKey)
        return Tr(L"Spotlight");
    if (key == kMusicKey)
        return musicTip_.empty() ? std::wstring(Tr(L"Now Playing")) : musicTip_;
    if (key == kStacksKey)
        return Tr(L"File Stacks");
    if (key == kNotifyKey) {
        if (dnd_)
            return unread_ ? TrFormat(L"%d unread notifications · Do Not Disturb", int(unread_)) : Tr(L"Notifications · Do Not Disturb");
        return unread_ ? TrFormat(L"%d unread notifications", int(unread_)) : Tr(L"Notifications");
    }
    if (key == kTrayKey)
        return Tr(L"Tray");
    if (key == kImeKey)
        return Tr(L"Input method");
    if (key == kDesktopKey)
        return Tr(L"Show Desktop");
    if (key == kStatusKey) {
        const SystemStatus& st = status_;
        std::wstring net = FormatNetworkTooltip(st);
        std::wstring more;
        if (st.battery)
            more = st.charging ? TrFormat(L"\nBattery %d%% · plugged in", st.batteryPercent) : TrFormat(L"\nBattery %d%%", st.batteryPercent);
        if (st.audio)
            more += st.muted ? Tr(L"\nMuted") : TrFormat(L"\nVolume %d%%", st.volume);
        return net + more;
    }
    if (key == kMoreKey)
        return TrFormat(L"%d more apps", int(hidden_.size()));
    if (key == kClockKey) {
        wchar_t buf[128] = {};
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, nullptr, nullptr, buf, 128, nullptr);
        return buf;
    }
    for (const auto& t : items_)
        if (t.key == key)
            return t.windows.size() > 1 ? TrFormat(L"%s · %d windows", t.name.c_str(), int(t.windows.size())) : t.name;
    return {};
}

void Bar::ShowTooltip()
{
    if (!visible_ || slidOut_) {
        HideTooltip();
        return;
    }
    const std::wstring& key = scene_.hoverKey;
    const bool audio = settings_.taskbarAppVolume && key == audioFeedbackKey_ && !audioFeedbackText_.empty();
    if (!audio && ShowPreviewFor(key))
        return; // an app with windows: their preview stands in for the tooltip
    auto hit = std::ranges::find_if(hits_, [&](const Hit& h) { return h.key == key; });
    const int rise = scene_.magnify > 1.001f ? rise_ : 0;
    const POINT tip =
        hit != hits_.end() ? EdgeFrame{edge_, window_}.ToArea(POINT{(hit->rect.left + hit->rect.right) / 2, int(scene_.bar.top) - rise}) : POINT{};
    if (previewShown_) { // its last window went: back to the tooltip
        previewShown_ = false;
        if (onPreviewClose)
            onPreviewClose();
    }
    std::wstring text = audio ? audioFeedbackText_ : TooltipText(key);
    if (hit == hits_.end() || text.empty()) {
        tooltip_->Hide(false);
        return;
    }
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(hmonitor_, &mi)) {
        tooltip_->Hide(false);
        return;
    }
    const int margin = Px(8, scale_);
    const float maxTextW = std::min(320.f - 2 * kTooltipPadX, float(mi.rcWork.right - mi.rcWork.left - 2 * margin) / scale_ - 2 * kTooltipPadX);
    winrt::com_ptr<IDWriteTextFormat> format;
    winrt::com_ptr<IDWriteTextLayout> layout;
    // UiTextFormat/UiTextLayout take physical pixels: the tooltip's size is
    // DIP, so measure at the monitor's scale and divide the metrics back.
    if (FAILED(UiTextFormat(dwrite_.get(), kTooltipFont * scale_, DWRITE_FONT_WEIGHT_NORMAL, format.put())))
        return;
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    if (FAILED(UiTextLayout(dwrite_.get(), text, format.get(), maxTextW * scale_, 1000 * scale_, layout.put())))
        return;
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    tooltipText_ = std::move(text);
    tooltipSize_ = D2D1::SizeF(std::min(maxTextW, std::ceil(metrics.widthIncludingTrailingWhitespace / scale_)) + 2 * kTooltipPadX,
                               std::max(kTooltipMinH, std::ceil(metrics.height / scale_) + 2 * design::kSpaceXs));
    const int w = Px(tooltipSize_.width, scale_), h = Px(tooltipSize_.height, scale_);
    const int minX = int(mi.rcWork.left) + margin, maxX = std::max(minX, int(mi.rcWork.right) - margin - w);
    const int minY = int(mi.rcWork.top) + margin, maxY = std::max(minY, int(mi.rcWork.bottom) - margin - h);
    int left = std::clamp(int(tip.x) - w / 2, minX, maxX), top = std::clamp(int(tip.y) - h / 2, minY, maxY);
    if (edge_ == BarEdge::Bottom)
        top = std::max(minY, int(tip.y) - h - margin);
    else if (edge_ == BarEdge::Top)
        top = std::min(maxY, int(tip.y) + margin);
    else if (edge_ == BarEdge::Left)
        left = std::min(maxX, int(tip.x) + margin);
    else
        left = std::max(minX, int(tip.x) - w - margin);
    const bool tail = edge_ == BarEdge::Bottom;
    const RECT rect{left, top, left + w, top + h + (tail ? Px(kTooltipTailH, scale_) : 0)};
    const float radius = std::min(design::kRadiusM, tooltipSize_.height / 2);
    tooltip_->SetRadius(radius);
    if (tail) {
        tooltipTailX_ = std::clamp(float(tip.x - left) / scale_, 0.f, tooltipSize_.width);
        ShapeDip label{D2D1::RectF(0, 0, tooltipSize_.width, tooltipSize_.height), radius};
        label.tailX = tooltipTailX_, label.tailHalfWidth = kTooltipTailHalfW, label.tailHeight = kTooltipTailH, label.tailInset = kTooltipTailInset;
        tooltip_->SetShapes({label});
    } else {
        tooltip_->SetShapes({});
    }
    POINT anchor{tip.x, rect.bottom}; // it grows out of the side facing the icon
    switch (edge_) {
    case BarEdge::Top: anchor.y = rect.top; break;
    case BarEdge::Left: anchor = {rect.left, tip.y}; break;
    case BarEdge::Right: anchor = {rect.right, tip.y}; break;
    case BarEdge::Bottom: break;
    }
    if (tooltip_->Visible()) {
        tooltip_->Move(rect);
        tooltip_->Invalidate();
    } else {
        tooltip_->Show(rect, false, anchor);
    }
}

void Bar::HideTooltip()
{
    audioFeedbackKey_.clear();
    audioFeedbackText_.clear();
    audioRequest_ = 0;
    KillTimer(input_, kAudioFeedbackTimer);
    KillTimer(input_, kTooltipTimer);
    if (previewShown_) {
        previewShown_ = false;
        if (onPreviewLeave)
            onPreviewLeave();
    }
    tooltip_->Hide();
}

void Bar::UpdateTooltips()
{
    if (!visible_ || slidOut_) {
        HideTooltip();
        return;
    }
    if (tooltip_->Visible() || previewShown_)
        ShowTooltip(); // e.g. the window count changed while hovering
}

void Bar::SetVisible(bool visible)
{
    const bool changed = visible_ != visible;
    visible_ = visible;
    if (!visible_) {
        if (dragging_)
            EndDrag(false);
        if (input_ && GetCapture() == input_)
            ReleaseCapture();
        pressed_.clear();
        pressedLeft_ = false;
        scene_.pressedKey.clear();
        UninstallStackingHooks();
        tracking_ = false;
        scene_.hoverKey.clear();
        scene_.pointerX = -1;
        fileHoverKey_.clear();
        if (previewShown_) {
            previewShown_ = false;
            if (onPreviewClose)
                onPreviewClose();
        }
        HideTooltip();
        if (tooltip_)
            tooltip_->Hide(false);
        UpdateCover();
        if (input_) {
            KillTimer(input_, kGuardTimer);
            KillTimer(input_, kCoverTimer);
            KillTimer(input_, kFileHoverTimer);
            KillTimer(input_, kRenderWatchTimer);
        }
        coverPending_ = false;
    } else {
        InstallStackingHooks();
        if (input_) {
            SetTimer(input_, kGuardTimer, kGuardMs, nullptr);
            SetTimer(input_, kRenderWatchTimer, kRenderWatchMs, nullptr);
        }
    }
    Relayout();
    if (visible_)
        UpdateCover();
    WatchDisplaysIfNeeded();
    UpdateNearWatch();
    if (changed && onTuckChanged)
        onTuckChanged();
}

} // namespace atrium
