#include "ui/tray_panel.h"
#include "design_tokens.h"

#include "clock.h"
#include "localization.h"
#include "log.h"
#include "motion.h"
#include "render/ui_font.h"
#include "shell/keyboard_hook.h"
#include "shell/task_rules.h"

#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace atrium {

namespace {

constexpr float kCell = 40, kIcon = 20, kAir = (kCell - kIcon) / 2;
constexpr float kSplit = design::kSpaceM, kFooterH = design::kControlButtonHeightSmall;
constexpr double kStageMs = 240, kStaggerMs = 14, kRippleMs = 520;
constexpr UINT_PTR kRefreshTimer = 0x5452415A, kTipTimer = 0x5A15, kHoverTimer = 0x5A17, kClickTimer = 0x5A11;
constexpr UINT kHoverMs = 50;

bool In(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

std::optional<size_t> FindTargetIndex(const std::vector<TrayIcon>& icons, const tray::TargetKey& key)
{
    if (!key.shell.Valid())
        return std::nullopt;
    std::optional<size_t> found;
    for (size_t i = 0; i < icons.size(); ++i) {
        const auto cand = icons[i].Target();
        if (cand.shell != key.shell ||
            (!key.identity.empty() && !cand.identity.empty() ? key.identity != cand.identity : key.runtime.empty() || key.runtime != cand.runtime))
            continue;
        if (found)
            return std::nullopt;
        found = i;
    }
    return found;
}

} // namespace

std::optional<size_t> TrayPanel::IconIndex(std::wstring_view id)
{
    if (!id.starts_with(L"icon:") || id.size() == 5)
        return std::nullopt;
    size_t value = 0;
    for (wchar_t ch : id.substr(5)) {
        if (ch < L'0' || ch > L'9' || value > (SIZE_MAX - static_cast<size_t>(ch - L'0')) / 10)
            return std::nullopt;
        value = value * 10 + static_cast<size_t>(ch - L'0');
    }
    return value;
}

TrayPanel::TrayPanel(HINSTANCE instance, TrayModel& model) : surface_(instance, L"Atrium Tray", true), model_(model)
{
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.put()));
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };
    surface_.onDismiss = [this] { Close(); };
    tip_ = std::make_unique<Surface>(instance, L"Atrium Tray Tooltip", false, 6.f, false, true);
    tip_->SetGlassless(true);
    tip_->SetRadius(design::kControlTooltipHeight / 2);
    tip_->paint = [this](Canvas& c) { kit::Tooltip(c, Theme::For(tipLight_), D2D1::RectF(0, 0, tipSize_.width, tipSize_.height), tipText_); };
    wchar_t privacy[8] = {};
    private_ = GetEnvironmentVariableW(L"ATRIUM_PRIVACY", privacy, 8) && privacy[0] == L'1';
}

TrayPanel::~TrayPanel()
{
    if (mouseWatcherToken_ > 0) {
        KeyboardHook::Instance().RemoveMouseDownWatcher(mouseWatcherToken_);
        mouseWatcherToken_ = 0;
    }
    HideTip();
    tip_.reset();
    EndPopupSession();
    StopMenuFollow();
}

float TrayPanel::Margin() const { return std::clamp(radius_ * 0.65f, 14.f, 22.f); }

int TrayPanel::Cols() const
{
    if (columns_)
        return columns_;
    const int n = int(icons_.size()), rows = std::max(1, (n + 5) / 6);
    return std::clamp((n + rows - 1) / rows, 4, 6);
}

D2D1_SIZE_F TrayPanel::Size() const
{
    int cols = Cols(), rows = std::max(1, int((icons_.size() + size_t(cols) - 1) / size_t(cols)));
    const float m = Margin();
    return D2D1::SizeF(2 * (m - kAir) + float(cols) * kCell, (m - kAir) + float(rows) * kCell - kAir + 2 * kSplit + kFooterH + m);
}

D2D1_RECT_F TrayPanel::CellRect(size_t i) const
{
    const size_t cols = size_t(Cols()), row = i / cols;
    const float pad = Margin() - kAir;
    return D2D1::RectF(pad + float(i % cols) * kCell, pad + float(row) * kCell, pad + float(i % cols + 1) * kCell, pad + float(row + 1) * kCell);
}

void TrayPanel::Place()
{
    RECT r = PopupRect(bar_, Size(), PopupAlign::Right);
    if (surface_.Visible())
        surface_.Move(r, sessionMode_ != SessionMode::None || yieldedTopmost_); // keep open popups/overflow above panel
    else
        surface_.Show(r, true, PopupOrigin(bar_, r, anchor_));
}

void TrayPanel::Open(RECT anchor, RECT bar, HWND previous)
{
    yieldedTopmost_ = false, hoverSettle_ = false, reflowOnRefresh_ = true;
    EndPopupSession();
    previous_ = previous, anchor_ = anchor, bar_ = bar;
    icons_ = model_.Icons(), columns_ = 0, columns_ = Cols();
    hover_.clear(), pressed_.clear(), states_.Clear(), openedMs_ = ClockMs();
    model_.Refresh();
    model_.SetHostPlaces(anchor);
    SetTimer(surface_.Hwnd(), kRefreshTimer, 1500, nullptr);
    Place();
    if (!mouseWatcherToken_)
        if (HWND hwnd = surface_.Hwnd())
            mouseWatcherToken_ = KeyboardHook::Instance().AddMouseDownWatcher(hwnd, kOutsideClickMsg);
    Log(L"tray: panel opened (%zu icons)", icons_.size());
}

void TrayPanel::Close()
{
    if (mouseWatcherToken_ > 0) {
        KeyboardHook::Instance().RemoveMouseDownWatcher(mouseWatcherToken_);
        mouseWatcherToken_ = 0;
    }
    for (const auto& kv : bitmaps_)
        surface_.ForgetImage(kv.first);
    bitmaps_.clear();
    yieldedTopmost_ = false, hoverSettle_ = false;
    EndPopupSession();
    model_.Hover(nullptr);
    HideTip();
    for (UINT_PTR id : {kRefreshTimer, kClickTimer, kSettleTimer, kHoverTimer})
        KillTimer(surface_.Hwnd(), id);
    lastClick_.reset();
    if (!surface_.Visible())
        return;
    surface_.Hide();
    lastClosed_ = GetTickCount64();
}

void TrayPanel::Refresh()
{
    if (!surface_.Visible() || !pressed_.empty())
        return;
    const bool hadIconHover = hover_.starts_with(L"icon:"), hadTip = !tipFor_.empty();
    const auto hoverIdx = IconIndex(hover_), tipIdx = IconIndex(tipFor_);
    const auto hoverTarget = hoverIdx && *hoverIdx < icons_.size() ? std::optional(icons_[*hoverIdx].Target()) : std::nullopt;
    const auto tipTarget = tipIdx && *tipIdx < icons_.size() ? std::optional(icons_[*tipIdx].Target()) : std::nullopt;
    auto fresh = model_.Icons();
    std::vector<tray::TargetKey> oldKeys, freshKeys;
    for (const auto& icon : icons_)
        oldKeys.push_back(icon.Target());
    for (const auto& icon : fresh)
        freshKeys.push_back(icon.Target());
    icons_.clear();
    for (size_t i : tray::StableOrder(oldKeys, freshKeys))
        icons_.push_back(std::move(fresh[i]));
    if (!bitmaps_.empty()) {
        std::unordered_set<uint64_t> activeVersions;
        for (const auto& icon : icons_)
            if (icon.image)
                activeVersions.insert(icon.imageVersion);
        for (auto it = bitmaps_.begin(); it != bitmaps_.end();) {
            if (!activeVersions.contains(it->second)) {
                surface_.ForgetImage(it->first);
                it = bitmaps_.erase(it);
            } else {
                ++it;
            }
        }
    }
    // The panel was sized from the list the model had when it opened; the count here is the live one. It is
    // settled on the first refresh of the session only: a count that changes while the panel is up must not
    // widen or narrow it under the user. Nothing under the pointer may move either.
    if (std::exchange(reflowOnRefresh_, false) && hover_.empty() && sessionMode_ == SessionMode::None)
        columns_ = 0, columns_ = Cols();
    if (const auto newHoverIdx = hoverTarget ? FindTargetIndex(icons_, *hoverTarget) : std::nullopt)
        hover_ = L"icon:" + std::to_wstring(*newHoverIdx);
    else if (hadIconHover)
        hover_.clear(), KillTimer(surface_.Hwnd(), kHoverTimer), model_.Hover(nullptr);
    Place(), surface_.Invalidate();
    if (hadTip) {
        if (const auto newTipIdx = tipTarget ? FindTargetIndex(icons_, *tipTarget) : std::nullopt) {
            tipFor_ = L"icon:" + std::to_wstring(*newTipIdx);
            if (tipFor_ == hover_ && tip_ && tip_->Visible())
                ShowTip();
        } else
            HideTip();
    }
}

void TrayPanel::ArmTip()
{
    HideTip();
    const std::optional<size_t> idx = IconIndex(hover_);
    if (!idx || *idx >= icons_.size() || private_ || icons_[*idx].appTooltip || icons_[*idx].tip.empty())
        return;
    tipFor_ = hover_;
    SetTimer(surface_.Hwnd(), kTipTimer, UINT(design::kControlTooltipDelay), nullptr);
}

RECT TrayPanel::CellScreenRect(size_t i) const
{
    const RECT win = surface_.Rect();
    const float s = surface_.Scale();
    const D2D1_RECT_F cell = CellRect(i);
    return {win.left + LONG(cell.left * s), win.top + LONG(cell.top * s), win.left + LONG(cell.right * s), win.top + LONG(cell.bottom * s)};
}

void TrayPanel::ShowTip()
{
    const std::optional<size_t> idx = IconIndex(tipFor_);
    if (!tip_ || tipFor_ != hover_ || !idx || *idx >= icons_.size() || !surface_.Visible())
        return;
    const size_t i = *idx;
    const RECT win = surface_.Rect(), cellPx = CellScreenRect(i);
    const float s = surface_.Scale();
    const D2D1_RECT_F cell = CellRect(i);
    std::wstring text;
    for (wchar_t ch : icons_[i].tip)
        if (ch != L'\r')
            text.push_back(ch);
    while (!text.empty() && (text.back() == L'\n' || text.back() == L' '))
        text.pop_back();
    if (text.empty())
        return;
    if (tip_->Visible() && text == tipText_ && EqualRect(&cellPx, &tipCell_))
        return;
    constexpr float kMaxW = 320.f, kPadX = design::kControlTooltipPadX, kPadY = design::kSpaceXs, kMinH = design::kControlTooltipHeight;
    float wDip = 120.f, hDip = kMinH;
    winrt::com_ptr<IDWriteTextFormat> fmt;
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (dwrite_ && SUCCEEDED(UiTextFormat(dwrite_.get(), design::kTypeFootnote * s, DWRITE_FONT_WEIGHT_NORMAL, fmt.put()))) {
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        if (SUCCEEDED(UiTextLayout(dwrite_.get(), text, fmt.get(), (kMaxW - 2 * kPadX) * s, 10000 * s, layout.put()))) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(layout->GetMetrics(&tm))) {
                wDip = std::clamp(std::ceil(tm.widthIncludingTrailingWhitespace / s) + 2 * kPadX, 40.f, kMaxW);
                hDip = std::max(kMinH, std::ceil(tm.height / s) + 2 * kPadY);
            }
        }
    }
    tipSize_ = D2D1::SizeF(wDip, hDip);
    const int w = std::max(1, int(std::lround(wDip * s))), h = std::max(1, int(std::lround(hDip * s)));
    const int gap = int(std::lround(design::kControlTooltipGap * s));
    POINT at{win.left + LONG((cell.left + cell.right) / 2 * s) - w / 2, win.top + LONG(cell.top * s) - h - gap};
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromWindow(surface_.Hwnd(), MONITOR_DEFAULTTONEAREST), &mi)) {
        at.x = std::clamp(at.x, mi.rcWork.left, std::max(mi.rcWork.left, mi.rcWork.right - w));
        if (at.y < mi.rcWork.top)
            at.y = win.top + LONG(cell.bottom * s) + gap;
    }
    tipText_ = std::move(text), tipCell_ = cellPx;
    tip_->Show(RECT{at.x, at.y, at.x + w, at.y + h}, false, POINT{at.x + w / 2, at.y + h}, false, true);
    tip_->Invalidate();
}

void TrayPanel::HideTip()
{
    KillTimer(surface_.Hwnd(), kTipTimer), tipFor_.clear(), tipText_.clear(), tipCell_ = {};
    if (tip_ && tip_->Visible())
        tip_->Hide(false);
}

void TrayPanel::HoverAt(POINT pt)
{
    const std::wstring h = HitAt(pt);
    if (h == hover_)
        return;
    hover_ = h;
    const std::optional<size_t> idx = IconIndex(h);
    const bool hosted = idx && *idx < icons_.size() && !icons_[*idx].hostKey.empty();
    model_.Hover(hosted ? &icons_[*idx] : nullptr, hosted ? CellScreenRect(*idx) : RECT{});
    ArmTip(), surface_.Invalidate();
}

void TrayPanel::LeaveHover()
{
    const std::optional<size_t> idx = IconIndex(hover_);
    const size_t i = idx.value_or(icons_.size());
    if (i < icons_.size() && surface_.Visible()) {
        POINT cur{};
        HWND under = GetCursorPos(&cur) ? WindowFromPoint(cur) : nullptr;
        if (under == surface_.Hwnd() && HitAt(surface_.ScreenToContent(cur)) == hover_) {
            KillTimer(surface_.Hwnd(), kHoverTimer);
            if (!tracking_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
                tracking_ = TrackMouseEvent(&tme) != FALSE;
            }
            return;
        }
        DWORD pid = 0;
        if (under && GetWindowThreadProcessId(under, &pid) && MatchesIconProcess(pid, icons_[i])) {
            SetTimer(surface_.Hwnd(), kHoverTimer, kHoverMs, nullptr);
            return;
        }
    }
    KillTimer(surface_.Hwnd(), kHoverTimer), model_.Hover(nullptr), hover_.clear(), surface_.Invalidate();
}

void TrayPanel::SetAttention(const std::vector<TaskItem>& tasks)
{
    std::vector<std::wstring> next;
    std::vector<DWORD> nextPids;
    for (const auto& task : tasks) {
        if (!task.attention)
            continue;
        const std::wstring baseKey = BaseTaskKey(task.key);
        if (task.pid != 0 && std::ranges::find(nextPids, task.pid) == nextPids.end())
            nextPids.push_back(task.pid);
        bool hasWinPid = false;
        for (DWORD pid = 0; HWND w : task.windows)
            if (GetWindowThreadProcessId(w, &pid) && pid) {
                hasWinPid = true;
                if (std::ranges::find(nextPids, pid) == nextPids.end())
                    nextPids.push_back(pid);
            }
        if (!IsMultiInstanceMessenger(baseKey) || (task.pid == 0 && !hasWinPid))
            next.push_back(baseKey);
    }
    if (next != attention_ || nextPids != attentionPids_)
        attention_ = std::move(next), attentionPids_ = std::move(nextPids), surface_.Invalidate();
}

bool TrayPanel::HasAttention(const TrayIcon& icon) const
{
    if (icon.flashing)
        return true;
    const DWORD iconPid = icon.pid ? icon.pid : tray::RecordPid(icon.recordId);
    if (iconPid != 0) {
        if (std::ranges::find(attentionPids_, iconPid) != attentionPids_.end())
            return true;
        if (IsMultiInstanceMessenger(icon.exe))
            return false;
    }
    return !icon.exe.empty() && std::ranges::find(attention_, icon.exe) != attention_.end();
}

void TrayPanel::PaintIconCell(Canvas& c, size_t i, float plateR, int iconPx, std::unordered_map<std::wstring, uint64_t>& frame)
{
    const Theme& t = c.theme;
    const TrayIcon& icon = icons_[i];
    const D2D1_RECT_F cell = CellRect(i);
    const std::wstring id = L"icon:" + std::to_wstring(i);
    const float e = motion::EaseOut(float((c.now - openedMs_ - kStaggerMs * double(std::min<size_t>(i, 18))) / kStageMs));
    if (e < 1)
        c.Continue();
    c.BeginGroup(e, 1, (cell.left + cell.right) / 2, (cell.top + cell.bottom) / 2, 0, 6 * (1 - e));
    const kit::State s = states_.Of(c, id, hover_ == id, pressed_ == id);
    const D2D1_RECT_F plate = D2D1::RectF(cell.left + 2, cell.top + 2, cell.right - 2, cell.bottom - 2);
    if (s.hover > 0.001f || s.press > 0.001f)
        c.Fill(plate, plateR, kit::Plate(t, s));
    if (rippleId_ == id && c.now - rippleMs_ < kRippleMs) {
        c.Ripple(plate, plateR, rippleX_, rippleY_, float((c.now - rippleMs_) / kRippleMs), kit::RippleColor(t));
        c.Continue();
    }
    const float cx = (cell.left + cell.right) / 2, cy = (cell.top + cell.bottom) / 2;
    const D2D1_RECT_F ir = D2D1::RectF(cx - kIcon / 2, cy - kIcon / 2, cx + kIcon / 2, cy + kIcon / 2);
    c.BeginGroup(1, s.press > 0.01f ? kit::PressScale(s.press) : 1 + 0.1f * s.hover, cx, cy);
    if (icon.image) {
        const float dark = icon.inked ? c.DarkAt(ir) : 0.f, inked = !icon.inked ? 0.f : icon.inkedOnLight ? dark : 1 - dark;
        wchar_t key[64];
        if (inked < 0.999f) {
            swprintf_s(key, L"tray|%llu|normal|%d", icon.imageVersion, iconPx);
            c.Image(key, *icon.image, ir, 1 - inked);
            frame[key] = icon.imageVersion;
        }
        if (inked > 0.001f) {
            swprintf_s(key, L"tray|%llu|inked|%d", icon.imageVersion, iconPx);
            c.Image(key, *icon.inked, ir, inked);
            frame[key] = icon.imageVersion;
        }
    } else {
        const std::wstring title = TrayModel::Title(icon.tip);
        kit::IconPlaceholder(c, t, ir, std::nullopt, title.empty() ? L"?" : title);
    }
    c.EndGroup(), c.EndGroup();
    if (HasAttention(icon)) {
        const float pulse = 0.72f + 0.28f * float(std::sin((c.now - openedMs_) * 0.006));
        kit::BadgeDot(c, t, ir, kit::BadgeTone::Red, pulse);
        c.Continue();
    }
    hits_.push_back({cell, id});
}

void TrayPanel::PaintFooter(Canvas& c, float w, float footTop, float divider)
{
    const Theme& t = c.theme;
    const float m = Margin();
    c.Line(m, divider, w - m, divider, t.divider);
    std::wstring label;
    if (const auto idx = IconIndex(hover_); idx && *idx < icons_.size())
        label = private_ ? Tr(L"Tray icon") : TrayModel::Title(icons_[*idx].tip);
    if (label.empty())
        label = icons_.empty() ? Tr(L"Tray") : TrFormat(L"%d icons", int(icons_.size()));
    const std::wstring sys = Tr(L"System tray");
    const float bw = kit::ButtonWidth(c, sys, std::nullopt, true, kit::Style::Tinted);
    const D2D1_RECT_F b = D2D1::RectF(w - m - bw, footTop, w - m, footTop + kFooterH);
    c.Text(label, D2D1::RectF(m, footTop, b.left - 10, footTop + kFooterH), design::kTypeFootnote, hover_.starts_with(L"icon:") ? t.text : t.subtext);
    const kit::State bs = states_.Of(c, L"system", hover_ == L"system", pressed_ == L"system");
    kit::Button(c, t, b, sys, std::nullopt, kit::Style::Tinted, bs);
    hits_.push_back({b, L"system"});
}

void TrayPanel::Paint(Canvas& c)
{
    const Theme& t = c.theme;
    const D2D1_SIZE_F size = Size();
    const float w = size.width, h = size.height, m = Margin(), gridTop = m - kAir, footTop = h - m - kFooterH, divider = footTop - kSplit;
    hits_.clear();
    if (c.panel)
        c.Fill(D2D1::RectF(0, 0, w, h), radius_, t.panel);
    tipLight_ = t.light;
    if (icons_.empty()) {
        const D2D1_RECT_F box = D2D1::RectF(m, gridTop, w - m, gridTop + kCell);
        if (!model_.Loaded())
            kit::ActivityLabel(c, t, box, Tr(L"Reading…"), openedMs_);
        else
            kit::EmptyState(c, t, box, {std::nullopt, model_.Available() ? Tr(L"No tray icons") : Tr(L"The system tray is unavailable")});
    }
    const float plateR = std::clamp(radius_ - m - 2, 6.f, 12.f);
    const int iconPx = int(std::lround(kIcon * c.scale));
    std::unordered_map<std::wstring, uint64_t> frame;
    for (size_t i = 0; i < icons_.size(); ++i)
        PaintIconCell(c, i, plateR, iconPx, frame);
    for (const auto& kv : bitmaps_)
        if (!frame.contains(kv.first))
            surface_.ForgetImage(kv.first);
    bitmaps_ = std::move(frame);
    PaintFooter(c, w, footTop, divider);
}

std::wstring TrayPanel::HitAt(POINT pt) const
{
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    for (const Hit& h : hits_)
        if (In(h.rect, x, y))
            return h.id;
    return {};
}

void TrayPanel::Activate(const std::wstring& id, bool right)
{
    if (id == L"system") {
        if (!right)
            Close(), onSystemTray ? onSystemTray() : void();
        return;
    }
    const std::optional<size_t> idx = IconIndex(id);
    if (!idx || *idx >= icons_.size())
        return;
    ActivateIcon(pressedIcon_.value_or(icons_[*idx]), CellScreenRect(*idx), right);
}

void TrayPanel::ActivateIcon(const TrayIcon& selected, RECT cell, bool right)
{
    if (!surface_.Visible())
        previous_ = GetForegroundWindow(); // from the menu bar: focus comes back to the app in front
    POINT at{};
    GetCursorPos(&at);
    if (right) {
        const DWORD menuPid = selected.pid ? selected.pid : tray::RecordPid(selected.recordId);
        FollowMenuAt(at, selected.exe, menuPid), lastClick_.reset();
        KillTimer(surface_.Hwnd(), kClickTimer), KillTimer(surface_.Hwnd(), kSettleTimer);
        hoverSettle_ = false;
        StartMenuSession(selected);
        // Our panel is topmost, which hides the native menu the app is about to
        // open in response to the forwarded right click. Step aside after the
        // session starts (its EndPopupSession could restore topmost) so the menu
        // can appear and be followed; the menu session restores topmost on exit.
        YieldTopmostForPointerFallback();
        model_.Click(selected, true, cell);
        return;
    }
    EndPopupSession();
    const bool second = lastClick_ && tray::SameGestureTarget(lastClick_->Target(), selected.Target()) &&
                        GetTickCount64() - lastWhen_ <= GetDoubleClickTime() && std::abs(at.x - lastAt_.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
                        std::abs(at.y - lastAt_.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
    if (second) {
        model_.DoubleClick(selected, true, cell), lastClick_.reset(), Close();
    } else {
        model_.Click(selected, false, cell);
        lastClick_ = selected, lastAt_ = at, lastWhen_ = GetTickCount64();
        SetTimer(surface_.Hwnd(), kClickTimer, GetDoubleClickTime(), nullptr);
    }
}

bool TrayPanel::OnTimerMessage(WPARAM w)
{
    if (w == kTipTimer)
        return KillTimer(surface_.Hwnd(), kTipTimer), ShowTip(), true;
    if (w == kSettleTimer)
        return HandleSettleTimer(), true;
    if (w == kClickTimer)
        return KillTimer(surface_.Hwnd(), kClickTimer), lastClick_.reset(), sessionMode_ == SessionMode::None ? Close() : void(), true;
    if (w == kRefreshTimer)
        return surface_.Visible() ? model_.Refresh() : void(), true;
    if (w == kHoverTimer)
        return LeaveHover(), true;
    if (w == kMenuTimer && sessionMode_ != SessionMode::None) {
        if (sessionMode_ == SessionMode::Menu)
            HandleMenuSessionTimer();
        else
            HandleHoverSessionTimer();
        return true;
    }
    return false;
}

void TrayPanel::OnMouseDownMessage(POINT pt)
{
    HideTip();
    pressed_ = HitAt(pt), pressedIcon_.reset();
    if (const auto idx = IconIndex(pressed_); idx && *idx < icons_.size())
        pressedIcon_ = icons_[*idx];
    if (!pressed_.empty()) {
        const float s = surface_.Scale();
        rippleId_ = pressed_, rippleX_ = float(pt.x) / s, rippleY_ = float(pt.y) / s, rippleMs_ = ClockMs();
        surface_.Ripple(rippleX_, rippleY_);
    }
    surface_.Invalidate();
}

void TrayPanel::OnMouseUpMessage(UINT m, POINT pt)
{
    const std::wstring h = HitAt(pt);
    const bool same = !h.empty() && h == pressed_;
    pressed_.clear(), surface_.Invalidate();
    if (same)
        Activate(h, m == WM_RBUTTONUP);
    pressedIcon_.reset();
}

bool TrayPanel::Message(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    (void)result;
    if (m == kOutsideClickMsg)
        return OnOutsideMouseDown(l), true;
    const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
    case WM_TIMER: return OnTimerMessage(w);
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && surface_.Visible()) {
            HandleDeactivate(reinterpret_cast<HWND>(l));
        } else if (LOWORD(w) != WA_INACTIVE) {
            if (sessionMode_ != SessionMode::None)
                EndPopupSession();
            RestoreTopmostIfYielded();
        }
        return false;
    case WM_MOUSEMOVE:
        KillTimer(surface_.Hwnd(), kHoverTimer);
        if (!tracking_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
            tracking_ = TrackMouseEvent(&tme) != FALSE;
        }
        return HoverAt(pt), true;
    case WM_MBUTTONUP:
        if (const auto idx = IconIndex(HitAt(pt)); idx && *idx < icons_.size() && !icons_[*idx].hostKey.empty())
            model_.MiddleClick(icons_[*idx], CellScreenRect(*idx));
        return true;
    case WM_MOUSELEAVE:
        tracking_ = false, HideTip();
        if (!pressed_.empty())
            pressed_.clear(), surface_.Invalidate();
        return LeaveHover(), true;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: return OnMouseDownMessage(pt), true;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: return OnMouseUpMessage(m, pt), true;
    case WM_KEYDOWN: return w == VK_ESCAPE ? (Close(), true) : false;
    default: break;
    }
    return false;
}

} // namespace atrium
