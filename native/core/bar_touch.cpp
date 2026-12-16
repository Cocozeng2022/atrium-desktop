// Touch and pen pointer input for the Atrium taskbar (WM_POINTER* primary with WM_TOUCH fallback).
#include "bar.h"
#include "clock.h"
#include "ui/surface.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace atrium {

void Bar::CaptureForegroundForKey(const std::wstring& key)
{
    if (key != kStartKey && key != kNotifyKey && key != kLaunchpadKey && key != kSpotlightKey)
        return;
    previousForeground_ = GetForegroundWindow();
    if (previousForeground_ == input_ || previousForeground_ == visual_)
        previousForeground_ = nullptr;
}

void Bar::HandleTouchDown(HWND h, uint32_t id, POINT pt, ULONGLONG now)
{
    if (!revealed_) {
        revealed_ = true;
        revealedOverGame_ = false;
        leftAt_ = 0;
        summonGraceUntil_ = now + 1200;
        UpdateAutoHide();
    }
    if (tracking_) {
        tracking_ = false;
        SetRegion(false);
    }
    touch_.Down(id, pt, now);
    SetTimer(h, kTouchHoldTimer, kTouchHoldMs, nullptr);
    onInteract();
    pressPt_ = pt;
    pressed_ = HitTest(pt);
    touchPressed_ = pressed_;
    CaptureForegroundForKey(pressed_);
    if (ClickShowsWindowPicker(pressed_)) {
        KillTimer(h, kTooltipTimer);
        tooltip_->Hide(false);
    } else {
        HideTooltip();
        if (onPreviewClose)
            onPreviewClose();
    }
    pressedLeft_ = true;
    scene_.hoverKey.clear();
    scene_.pointerX = scene_.pointerY = -1;
    scene_.pressedKey = pressed_;
    scene_.rippleX = float(pt.x);
    scene_.rippleY = float(pt.y);
    scene_.rippleMs = ClockMs();
    scene_.rippleSoft = false;
    Publish();
}

void Bar::HandleTouchMove(HWND h, uint32_t id, POINT pt, ULONGLONG now)
{
    if (!touch_.Active() || id != touch_.Id() || touch_.LongPressFired())
        return;
    touch_.Move(id, pt, now);
    if (!touch_.WithinHoldSlop(std::max(10, Px(14, scale_))))
        KillTimer(h, kTouchHoldTimer);
    if (dragging_) {
        UpdateDrag(pt);
        return;
    }
    if (pressedLeft_ && !pressed_.empty() && !IsEntry(pressed_) && std::abs(pt.y - pressPt_.y) < Px(18, scale_)) {
        const int baseDrag = std::max(4, GetSystemMetrics(Vertical(edge_) ? SM_CYDRAG : SM_CXDRAG));
        const int alongDrag = std::max(baseDrag, Px(28, scale_));
        const int dx = std::abs(pt.x - pressPt_.x);
        const int dy = std::abs(pt.y - pressPt_.y);
        if (dx > alongDrag && dx >= dy)
            BeginDrag(pt);
    }
}

void Bar::HandleTouchUp(HWND h, uint32_t id, POINT pt, ULONGLONG now)
{
    if (!touch_.Active() || id != touch_.Id())
        return;
    KillTimer(h, kTouchHoldTimer);
    if (touch_.LongPressFired()) {
        touch_.Cancel();
        pressed_.clear();
        touchPressed_.clear();
        pressedLeft_ = false;
        scene_.pressedKey.clear();
        Publish();
        return;
    }
    const TouchGesture gesture = touch_.Up(id, pt, now, std::max(36, Px(56, scale_)), std::max(8, Px(12, scale_)));
    if (dragging_) {
        HandleButtonUp(WM_LBUTTONUP, MK_LBUTTON, pt);
        touchPressed_.clear();
        return;
    }
    if (gesture == TouchGesture::SwipeUp || gesture == TouchGesture::SwipeDown) {
        pressed_.clear();
        touchPressed_.clear();
        pressedLeft_ = false;
        scene_.pressedKey.clear();
        Publish();
        const std::wstring target = gesture == TouchGesture::SwipeUp ? kStartKey : kNotifyKey;
        CaptureForegroundForKey(target);
        ClickEntry(target);
        return;
    }
    if (gesture == TouchGesture::Tap || !touchPressed_.empty()) {
        pressed_ = touchPressed_;
        HandleButtonUp(WM_LBUTTONUP, MK_LBUTTON, pressPt_);
    } else {
        pressed_.clear();
        pressedLeft_ = false;
        scene_.pressedKey.clear();
        Publish();
    }
    touchPressed_.clear();
}

void Bar::HandleTouchCancel(HWND h)
{
    KillTimer(h, kTouchHoldTimer);
    touch_.Cancel();
    if (dragging_) {
        EndDrag(false);
        SetRegion(false);
    }
    pressed_.clear();
    touchPressed_.clear();
    pressedLeft_ = false;
    scene_.pressedKey.clear();
    ReleaseCapture();
    Publish();
}

void Bar::HandleTouch(HWND h, TouchPhase phase, uint32_t id, POINT screen, ULONGLONG now)
{
    if (!settings_.touchGestures)
        return;
    if (phase != TouchPhase::Cancel && touch_.Active() && id != touch_.Id())
        return;
    POINT client = screen;
    ScreenToClient(h, &client);
    const POINT pt = LayoutPoint(client);
    lastTouchTick_ = now;
    touchActive_ = true;
    suppressTouchMouse_ = true;
    touchPointerId_ = id;

    switch (phase) {
    case TouchPhase::Down: HandleTouchDown(h, id, pt, now); break;
    case TouchPhase::Move: HandleTouchMove(h, id, pt, now); break;
    case TouchPhase::Up: HandleTouchUp(h, id, pt, now); break;
    case TouchPhase::Cancel: HandleTouchCancel(h); break;
    }
}

void Bar::HandleTouchHold(HWND h)
{
    KillTimer(h, kTouchHoldTimer);
    if (!settings_.touchGestures || dragging_ || !touch_.Active())
        return;
    const ULONGLONG now = GetTickCount64();
    if (!touch_.TriggerLongPress(now, std::max(10, Px(14, scale_)), kTouchHoldMs))
        return;
    lastTouchTick_ = now;
    touchActive_ = true;
    suppressTouchMouse_ = true;
    pressed_.clear();
    touchPressed_.clear();
    pressedLeft_ = false;
    scene_.pressedKey.clear();
    Publish();
    HandleRightButtonUp(h, pressPt_);
}

bool Bar::HandleTouchPointer(HWND h, UINT message, WPARAM w, LPARAM l)
{
    if (!settings_.touchGestures)
        return false;

    const uint32_t id = GET_POINTERID_WPARAM(w);
    POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    POINTER_INPUT_TYPE type = PT_POINTER;
    POINTER_INFO info{};
    const bool hasInfo = GetPointerInfo(id, &info) != FALSE;
    if (hasInfo) {
        type = info.pointerType;
        screen = info.ptPixelLocation;
    } else {
        GetPointerType(id, &type);
    }
    const bool inContact = IS_POINTER_INCONTACT_WPARAM(w) || (hasInfo && (info.pointerFlags & POINTER_FLAG_INCONTACT) != 0);
    const bool secondButton = IS_POINTER_SECONDBUTTON_WPARAM(w) || (hasInfo && (info.pointerFlags & POINTER_FLAG_SECONDBUTTON) != 0);

    const TaskbarPointerRoute route = ClassifyTaskbarPointer(message, type, inContact, secondButton, touch_.Active(), id == touchPointerId_);
    if (route == TaskbarPointerRoute::ClearTouchAndPassToMouse) {
        touchActive_ = false;
        suppressTouchMouse_ = false;
        return false;
    }
    if (route == TaskbarPointerRoute::PassToMouse)
        return false;

    const ULONGLONG now = GetTickCount64();
    lastPointerTick_ = now;
    TouchPhase phase = TouchPhase::Cancel;
    switch (message) {
    case WM_POINTERDOWN: phase = TouchPhase::Down; break;
    case WM_POINTERUPDATE: phase = TouchPhase::Move; break;
    case WM_POINTERUP: phase = TouchPhase::Up; break;
    default: break;
    }
    HandleTouch(h, phase, id, screen, now);
    return true;
}

void Bar::HandleTouchPointerLeave(HWND, WPARAM w)
{
    if (touch_.Active() || dragging_)
        return;
    const uint32_t id = GET_POINTERID_WPARAM(w);
    POINTER_INPUT_TYPE type = PT_POINTER;
    if (!GetPointerType(id, &type) || type != PT_PEN || IS_POINTER_INRANGE_WPARAM(w))
        return;
    if (!tracking_ && scene_.pointerX < 0 && scene_.hoverKey.empty())
        return;
    appVolumeWheel_.Reset();
    tracking_ = false;
    HideTooltip();
    SetRegion(false);
    scene_.hoverKey.clear();
    scene_.pointerX = scene_.pointerY = -1;
    Publish();
}

void Bar::HandleTouchFallback(HWND h, WPARAM w, LPARAM l)
{
    auto* const touch = reinterpret_cast<HTOUCHINPUT>(l);
    const ULONGLONG now = GetTickCount64();
    const UINT count = LOWORD(w);
    if (settings_.touchGestures && now - lastPointerTick_ >= 2000 && count > 0) {
        std::vector<TOUCHINPUT> inputs(count);
        if (GetTouchInputInfo(touch, count, inputs.data(), sizeof(TOUCHINPUT))) {
            for (const TOUCHINPUT& in : inputs) {
                TouchPhase phase = TouchPhase::Cancel;
                if ((in.dwFlags & TOUCHEVENTF_DOWN) != 0)
                    phase = TouchPhase::Down;
                else if ((in.dwFlags & TOUCHEVENTF_UP) != 0)
                    phase = TouchPhase::Up;
                else if ((in.dwFlags & TOUCHEVENTF_MOVE) != 0)
                    phase = TouchPhase::Move;
                else
                    continue;
                const POINT screen{std::lround(in.x / 100.0), std::lround(in.y / 100.0)};
                HandleTouch(h, phase, in.dwID, screen, now);
            }
        }
    }
    CloseTouchInputHandle(touch);
}

} // namespace atrium
