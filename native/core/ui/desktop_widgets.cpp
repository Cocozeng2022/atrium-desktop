#include "ui/widget_internal.h"
#include "ui/widget_refresh_policy.h"
#include "ui/widget_stacking.h"

#include "clock.h"
#include "localization.h"
#include "log.h"
#include "motion.h"
#include "../posted.h"
#include "shell/displays.h"
#include "shell/media_session.h"
#include "ui/now_playing_card.h"

#include <ole2.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>

namespace atrium {

using namespace widget_detail;

namespace {

DesktopWidgets* g_widgets = nullptr; // the WinEvent hook's way back

HWND CreateLayerHelper(HINSTANCE instance, DWORD exStyle, const wchar_t* title)
{
    constexpr wchar_t kClass[] = L"AtriumWidgetsLayerHelper";
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    return CreateWindowExW(exStyle, kClass, title, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
}

bool HasDropFiles(IDataObject* data)
{
    FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return data && data->QueryGetData(&fe) == S_OK;
}

std::vector<std::wstring> ReadDropPaths(IDataObject* data)
{
    std::vector<std::wstring> paths;
    if (!data)
        return paths;
    FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM sm{};
    if (FAILED(data->GetData(&fe, &sm)))
        return paths;
    if (auto* drop = static_cast<HDROP>(GlobalLock(sm.hGlobal))) {
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count && i < kMaxShelfPins; ++i) {
            if (const UINT len = DragQueryFileW(drop, i, nullptr, 0); len > 0) {
                std::wstring p(len + 1, L'\0');
                if (const UINT copied = DragQueryFileW(drop, i, p.data(), UINT(p.size())); copied > 0) {
                    p.resize(copied);
                    paths.push_back(std::move(p));
                }
            }
        }
        GlobalUnlock(sm.hGlobal);
    }
    ReleaseStgMedium(&sm);
    return paths;
}

void PruneWidgetShelfKeys(std::unordered_set<std::wstring>& prev, Surface& surface, WidgetKind kind, const WidgetContent& content, const WidgetWorld& world)
{
    std::unordered_set<std::wstring> live;
    if (world.shelf) {
        for (size_t idx : ShelfVisibleItems(kind, content, *world.shelf)) {
            const ShelfItem& it = (*world.shelf)[idx];
            if (it.icon && !it.icon->Empty())
                live.insert(L"shelf|" + it.path + L"|" + std::to_wstring(it.modified) + L"|" + std::to_wstring(it.icon->width));
        }
    }
    for (const std::wstring& k : prev)
        if (!live.contains(k))
            surface.ForgetImage(k);
    prev = std::move(live);
}

struct ShelfDropTarget : winrt::implements<ShelfDropTarget, IDropTarget> {
    bool hasFiles = false;
    std::function<void(bool)> onHover;
    std::function<void(const std::vector<std::wstring>&)> onDrop;

    ShelfDropTarget(std::function<void(bool)> hoverFn, std::function<void(const std::vector<std::wstring>&)> dropFn)
        : onHover(std::move(hoverFn)),
          onDrop(std::move(dropFn))
    {
    }

    HRESULT __stdcall DragEnter(IDataObject* data, DWORD, POINTL, DWORD* effect) override
    {
        hasFiles = HasDropFiles(data);
        *effect = hasFiles ? DROPEFFECT_LINK : DROPEFFECT_NONE;
        if (hasFiles && onHover)
            onHover(true);
        return S_OK;
    }

    HRESULT __stdcall DragOver(DWORD, POINTL, DWORD* effect) override
    {
        *effect = hasFiles ? DROPEFFECT_LINK : DROPEFFECT_NONE;
        return S_OK;
    }

    HRESULT __stdcall DragLeave() override
    {
        hasFiles = false;
        if (onHover)
            onHover(false);
        return S_OK;
    }

    HRESULT __stdcall Drop(IDataObject* data, DWORD, POINTL, DWORD* effect) override
    {
        const bool ok = hasFiles || HasDropFiles(data);
        hasFiles = false;
        if (onHover)
            onHover(false);
        *effect = ok ? DROPEFFECT_LINK : DROPEFFECT_NONE;
        if (!ok || !onDrop)
            return S_OK;
        if (const std::vector<std::wstring> paths = ReadDropPaths(data); !paths.empty())
            onDrop(paths);
        return S_OK;
    }
};

} // namespace

DesktopWidgets::DesktopWidgets(HINSTANCE instance)
    : instance_(instance),
      host_([instance] {
          WNDCLASSEXW wc{sizeof(wc)};
          wc.lpfnWndProc = HostProc;
          wc.hInstance = instance;
          wc.lpszClassName = kHostClass;
          RegisterClassExW(&wc);
          // A hidden top-level window: timers, display changes, the menu's owner.
          return CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"Atrium Widgets", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
      }()),
      zSentinel_(CreateLayerHelper(instance, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Atrium Z Sentinel")),
      topmostFloor_(CreateLayerHelper(instance, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"Atrium Topmost Floor")),
      oleReady_(SUCCEEDED(OleInitialize(nullptr))),
      weather_(std::make_unique<WeatherSource>(host_, WM_WIDGET_WEATHER)),
      bluetooth_(std::make_unique<BluetoothBatteries>(host_, WM_WIDGET_BLUETOOTH)),
      network_(std::make_unique<NetworkMonitor>()),
      shelf_(std::make_unique<DesktopShelf>(host_, WM_WIDGET_SHELF))
{
    g_widgets = this;
    SetWindowLongPtrW(host_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    PinSentinelBottom();
    ParkTopmostFloor();
    world_.city = LocalCity();
    world_.lunar = &lunar_;
    world_.weather = weather_->Latest(); // the last one, until the first fetch
    world_.network = network_.get();
}

void DesktopWidgets::SetMaterial(WidgetMaterial material)
{
    if (material == material_)
        return;
    material_ = material;
    for (auto& w : widgets_) {
        if (material_ != WidgetMaterial::Color)
            w->shadow = {};
        if (w->surface) {
            w->surface->SetGlassless(material_ == WidgetMaterial::Color);
            w->surface->Invalidate();
        }
    }
}

void DesktopWidgets::SetLocation(const WidgetLocationConfig& location)
{
    WeatherLocationOverride ov;
    ov.manual = location.manual;
    ov.country = location.country;
    ov.region = location.region;
    ov.city = location.city;
    double lat = 0, lon = 0;
    if (ParseWeatherCoords(location.coords, lat, lon)) {
        ov.lat = lat;
        ov.lon = lon;
    }
    if (location == location_ && WeatherCacheMatches(world_.weather, ov, LanguageIsEnglish()))
        return;
    location_ = location;
    if (weather_) {
        weather_->SetLocation(ov);
        world_.weather = weather_->Latest();
    }
    world_.city = ResolveWidgetCity();
    InvalidateKind(WidgetKind::Clock);
    InvalidateKind(WidgetKind::Digital);
    InvalidateKind(WidgetKind::Weather);
}

SYSTEMTIME DesktopWidgets::ResolveWidgetClockTime() const
{
    SYSTEMTIME out{};
    if (location_.manual) {
        if (ResolveWidgetTimeZone(location_.timezone, out))
            return out;
        if (world_.weather.hasUtcOffset) {
            SYSTEMTIME utc{};
            GetSystemTime(&utc);
            return ApplyUtcOffsetSeconds(utc, world_.weather.utcOffsetSeconds);
        }
    }
    GetLocalTime(&out);
    return out;
}

std::wstring DesktopWidgets::ResolveWidgetCity() const
{
    if (location_.manual && !location_.city.empty())
        return location_.city;
    if (!world_.weather.city.empty())
        return world_.weather.city;
    return LocalCity();
}

void DesktopWidgets::ReloadLanguage()
{
    if (weather_)
        weather_->Refresh();
    for (auto& w : widgets_)
        if (w->surface)
            w->surface->Invalidate();
}

DesktopWidgets::~DesktopWidgets()
{
    SetEnabled(false);
    EndAnyEdit();
    DestroyEditHost();
    {
        std::lock_guard g(photoMu_);
        photoStop_ = true;
        photoJobs_.clear();
    }
    photoCv_.notify_one();
    if (photoWorker_.joinable())
        photoWorker_.join();
    shelf_.reset();
    media_.reset();
    beat_.reset();
    weather_.reset();
    bluetooth_.reset();
    network_.reset();
    if (zSentinel_)
        DestroyWindow(zSentinel_);
    if (topmostFloor_)
        DestroyWindow(topmostFloor_);
    if (host_)
        DestroyWindow(host_);
    g_widgets = nullptr;
    if (oleReady_)
        OleUninitialize();
}

void DesktopWidgets::SetEnabled(bool on)
{
    if (on == enabled_)
        return;
    enabled_ = on;
    if (on) {
        if (onStatusRequest)
            onStatusRequest();
        SampleSystem();
        Load();
        PinSentinelBottom();
        SetTimer(host_, kTickTimer, 1000, nullptr);
        SetTimer(host_, kSafetyTimer, kSafetyNormalMs, nullptr);
        Build();
        Tick();
        const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnWinEvent, 0, 0, flags);
        minHook_ = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, OnWinEvent, 0, 0, flags);
        // A window that appears without taking the foreground, or uncloaks
        // after it did (WinUI), must also send raised widgets back down.
        showHook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, OnWinEvent, 0, 0, flags);
        uncloakHook_ = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, OnWinEvent, 0, 0, flags);
        Restack();
        Log(L"widgets: on (%zu)", widgets_.size());
    } else {
        for (HWINEVENTHOOK* h : {&hook_, &minHook_, &showHook_, &uncloakHook_})
            if (*h)
                UnhookWinEvent(std::exchange(*h, nullptr));
        KillTimer(host_, kTickTimer);
        KillTimer(host_, kSafetyTimer);
        KillTimer(host_, kRestackFollowupTimer);
        wasShowDesktop_ = false;
        restackPosted_ = false;
        safetyDirty_ = false;
        restackFollowupStage_ = 0;
        weather_->SetActive(false);
        bluetooth_->SetActive(false);
        network_->SetActive(false);
        EndAnyEdit();
        DestroyEditHost();
        KillTimer(host_, kCaretTimer);
        if (KillTimer(host_, kSaveTimer))
            Save(); // typing not saved yet
        Clear();
        UpdateSources();
        ParkTopmostFloor();
        Log(L"widgets: off");
    }
}

void DesktopWidgets::ClearAddTarget()
{
    addTargetDisplay_.clear();
    addTargetWindow_ = nullptr;
}

void DesktopWidgets::OnShellRestart()
{
    PinSentinelBottom();
    if (!enabled_)
        return;
    if (wasShowDesktop_) {
        wasShowDesktop_ = false;
        SetTimer(host_, kSafetyTimer, kSafetyNormalMs, nullptr);
    }
    Restack();
    ScheduleRestackFollowup();
}

void DesktopWidgets::SetStatus(const SystemStatus& status)
{
    bool batteryChanged =
        world_.status.battery != status.battery || world_.status.batteryPercent != status.batteryPercent || world_.status.charging != status.charging;
    world_.status = status;
    if (batteryChanged)
        InvalidateKind(WidgetKind::Battery);
}

void DesktopWidgets::SetOnRight(bool onRight)
{
    if (onRight == onRight_)
        return;
    onRight_ = onRight;
    if (enabled_)
        RefitToGrid(true);
}

// ---- windows -----------------------------------------------------------------

DesktopWidgets::Widget& DesktopWidgets::Create(WidgetKind kind, WidgetSize size, int col, int row, const std::wstring& display)
{
    Widget w;
    w.kind = kind;
    w.size = size;
    w.col = col;
    w.row = row;
    w.savedCol = col;
    w.savedRow = row;
    w.display = display;
    w.displayActive = IsDisplayActive(display);
    widgets_.push_back(std::make_unique<Widget>(std::move(w)));
    return *widgets_.back();
}

bool DesktopWidgets::Has(const Widget* w) const
{
    return std::ranges::any_of(widgets_, [&](const auto& p) { return p.get() == w; });
}

void DesktopWidgets::BuildWidget(Widget& w)
{
    if (w.surface || !w.displayActive)
        return;
    // All widget surfaces stay WS_EX_NOACTIVATE; inline editing routes keyboard/IME via editHost_.
    w.surface = std::make_unique<Surface>(instance_, L"Atrium Widget", false, 14.f, true);
    w.surface->SetRadius(kWidgetRadius);
    w.surface->SetMaterial(MaterialSurface::Widgets);
    w.surface->SetGlassless(material_ == WidgetMaterial::Color); // its own face, no glass under it
    w.surface->paint = [this, &w](Canvas& c) { Paint(w, c); };
    w.surface->message = [this, &w](UINT m, WPARAM wp2, LPARAM lp, LRESULT& r) { return Message(w, m, wp2, lp, r); };
    if (w.kind == WidgetKind::DeskFiles || w.kind == WidgetKind::DeskApps)
        AttachDropTarget(w);
    Place(w, false);
    if (w.kind == WidgetKind::Photos && !w.overflowHidden)
        LoadPhoto(w, true);
}

void DesktopWidgets::Build()
{
    for (auto& wp : widgets_)
        BuildWidget(*wp);
}

void DesktopWidgets::Clear()
{
    EndAnyEdit();
    DestroyEditHost();
    ClearAddTarget();
    for (auto& w : widgets_) {
        DetachDropTarget(*w);
        if (w->surface)
            w->surface->Hide(false);
    }
    widgets_.clear();
    seededDisplays_.clear();
}

void DesktopWidgets::AttachDropTarget(Widget& w)
{
    if (!oleReady_ || !w.surface || w.dropTarget)
        return;
    Widget* target = &w;
    w.dropTarget = winrt::make<ShelfDropTarget>([this, target](bool hovering) { OnShelfDropHover(target, hovering); },
                                                [this, target](const std::vector<std::wstring>& paths) { OnShelfDropFiles(target, paths); });
    if (FAILED(RegisterDragDrop(w.surface->Hwnd(), w.dropTarget.get())))
        w.dropTarget = nullptr;
}

void DesktopWidgets::DetachDropTarget(Widget& w)
{
    if (w.dropTarget && w.surface)
        RevokeDragDrop(w.surface->Hwnd());
    w.dropTarget = nullptr;
}

void DesktopWidgets::OnShelfDropHover(Widget* w, bool hovering)
{
    if (!Has(w) || !w->surface || w->content.dropHover == hovering)
        return;
    w->content.dropHover = hovering;
    w->surface->Invalidate();
}

void DesktopWidgets::OnShelfDropFiles(Widget* w, const std::vector<std::wstring>& paths)
{
    if (!Has(w) || (w->kind != WidgetKind::DeskFiles && w->kind != WidgetKind::DeskApps))
        return;
    w->content.dropHover = false;
    if (ShelfAddPaths(w->kind, w->content, paths, kMaxShelfPins)) {
        w->content.scroll = 0;
        Save();
        UpdateSources();
        Log(L"widgets: dropped %zu item(s) onto %s", paths.size(), NameOf(w->kind));
    }
    if (w->surface)
        w->surface->Invalidate();
}

void DesktopWidgets::Place(Widget& w, bool glide)
{
    const WidgetDisplay* display = w.displayActive ? FindActiveDisplay(w.display) : nullptr;
    if (!display || w.overflowHidden) {
        if (w.content.editing)
            EndEdit(w, false);
        w.glideMs = 0;
        w.shadow = {};
        if (w.surface && w.surface->Visible())
            w.surface->Hide(false);
        return;
    }
    if (!w.surface)
        return;
    RECT to = WidgetDisplayCellRect(*display, w.col, w.row, w.size, onRight_);
    if (!w.surface->Visible()) {
        w.surface->Show(to, false, POINT{(to.left + to.right) / 2, (to.top + to.bottom) / 2}, true);
        Restack();
        return;
    }
    if (!glide) {
        w.glideMs = 0;
        w.surface->Move(to);
        return;
    }
    RECT current = w.surface->Rect();
    if (current.right - current.left != to.right - to.left || current.bottom - current.top != to.bottom - to.top)
        w.surface->ReserveResize(D2D1::SizeF(WidgetWidth(WidgetSupports(w.kind, WidgetSize::Medium) ? WidgetSize::Medium : WidgetSize::Small),
                                             WidgetHeight(WidgetSupports(w.kind, WidgetSize::Large) ? WidgetSize::Large : WidgetSize::Small)));
    w.glideFrom = w.surface->Rect();
    w.glideTo = to;
    w.glideMs = ClockMs();
    SetTimer(host_, kGlideTimer, 8, nullptr);
}

void DesktopWidgets::RefitToGrid(bool glide)
{
    bool anyRestored = false;
    bool visibilityChanged = false;
    for (auto& wp : widgets_) {
        Widget& w = *wp;
        if (!IsDisplayActive(w.display)) {
            if (w.displayActive && !w.overflowHidden)
                visibilityChanged = true;
            w.displayActive = false;
            Place(w, false);
        }
    }
    for (const WidgetDisplay& display : displays_) {
        if (!IsDisplayActive(display.id))
            continue;
        std::vector<size_t> indices;
        std::vector<WidgetGridSlot> slots;
        for (size_t i = 0; i < widgets_.size(); ++i) {
            if (widgets_[i]->display != display.id)
                continue;
            indices.push_back(i);
            slots.push_back({widgets_[i]->size, widgets_[i]->savedCol, widgets_[i]->savedRow, widgets_[i]->col, widgets_[i]->row, widgets_[i]->overflowHidden});
        }
        RefitWidgetGrid(slots, WidgetDisplayCols(display), WidgetDisplayRows(display));
        for (size_t k = 0; k < indices.size(); ++k) {
            Widget& w = *widgets_[indices[k]];
            const bool wasVisible = w.displayActive && !w.overflowHidden;
            w.displayActive = true;
            w.col = slots[k].col;
            w.row = slots[k].row;
            w.overflowHidden = slots[k].overflowHidden;
            const bool nowVisible = !w.overflowHidden;
            if (wasVisible != nowVisible)
                visibilityChanged = true;
            if (!wasVisible && nowVisible) {
                anyRestored = true;
                if (enabled_ && !w.surface)
                    BuildWidget(w);
                else if (w.kind == WidgetKind::Photos && !w.content.image && w.surface)
                    LoadPhoto(w, true);
            }
            Place(w, glide && wasVisible);
        }
    }
    if (visibilityChanged)
        Tick();
    if (anyRestored)
        Restack();
}

void DesktopWidgets::Glide()
{
    bool any = false;
    double now = ClockMs();
    for (auto& w : widgets_) {
        if (w->glideMs <= 0 || !w->surface)
            continue;
        float k = motion::EaseOut(float((now - w->glideMs) / kGlideMs));
        // Size changes too (a widget made larger or smaller).
        auto lerp = [&](LONG a, LONG b) { return LONG(std::lround(float(a) + float(b - a) * k)); };
        RECT r{lerp(w->glideFrom.left, w->glideTo.left), lerp(w->glideFrom.top, w->glideTo.top), lerp(w->glideFrom.right, w->glideTo.right),
               lerp(w->glideFrom.bottom, w->glideTo.bottom)};
        w->surface->Move(r);
        if (k >= 1) {
            w->glideMs = 0;
            if (!w->resizing)
                w->surface->ReserveResize(D2D1::SizeF());
        } else
            any = true;
    }
    if (!any)
        KillTimer(host_, kGlideTimer);
}

bool DesktopWidgets::Add(WidgetKind kind, WidgetSize size, const std::wstring& displayId)
{
    EnsureDisplays();
    std::wstring targetId = displayId;
    if (targetId.empty() && !addTargetDisplay_.empty()) {
        if ((!addTargetWindow_ || IsWindow(addTargetWindow_)) && IsDisplayActive(addTargetDisplay_)) {
            if (!addTargetWindow_)
                addTargetWindow_ = GetForegroundWindow();
            targetId = addTargetDisplay_;
        } else {
            ClearAddTarget();
        }
    }
    if (targetId.empty())
        targetId = desktopDisplayId_;
    const WidgetDisplay* target = FindActiveDisplay(targetId);
    if (!target)
        target = FindActiveDisplay(desktopDisplayId_);
    if (!target)
        return false;
    if (!WidgetSupports(kind, size))
        size = DefaultWidgetSize(kind);
    int c = 0, r = 0;
    if (!FreeCellNear(*target, 0, 0, size, nullptr, c, r)) {
        Log(L"widgets: no room for another");
        return false;
    }
    Create(kind, size, c, r, target->id);
    if (std::ranges::find(seededDisplays_, target->id) == seededDisplays_.end())
        seededDisplays_.push_back(target->id);
    if (enabled_)
        Build();
    Save();
    Log(L"widgets: added %s %s at %d,%d", NameOf(kind), SizeName(size), c, r);
    return true;
}

// Its window may be handling the message that asked for this.
void DesktopWidgets::Remove(Widget& w) { PostMessageW(host_, WM_WIDGET_REMOVE, 0, reinterpret_cast<LPARAM>(&w)); }

void DesktopWidgets::RemoveNow(Widget& w)
{
    auto it = std::ranges::find_if(widgets_, [&](const auto& p) { return p.get() == &w; });
    if (it == widgets_.end())
        return;
    EndEdit(w);
    if (editingWidget_ == &w)
        editingWidget_ = nullptr;
    std::unique_ptr<Widget> gone = std::move(*it);
    widgets_.erase(it);
    DetachDropTarget(*gone);
    if (gone->surface)
        gone->surface->Hide(false);
    Save();
    Log(L"widgets: removed %s", NameOf(gone->kind));
}

void DesktopWidgets::Resize(Widget& w, WidgetSize size)
{
    if (w.size == size || !WidgetSupports(w.kind, size))
        return;
    const WidgetDisplay* display = FindActiveDisplay(w.display);
    if (!display)
        return;
    int c = w.col, r = w.row;
    if (!Fits(*display, c, r, size, &w) && !FreeCellNear(*display, float(c), float(r), size, &w, c, r))
        return;
    w.size = size;
    w.col = c;
    w.row = r;
    w.savedCol = c;
    w.savedRow = r;
    w.overflowHidden = false;
    if (w.kind == WidgetKind::DeskFiles && size != WidgetSize::Large) {
        w.content.text.clear();
        w.content.scroll = 0;
    }
    Place(w, true);
    w.surface->Invalidate();
    if (w.kind == WidgetKind::Photos)
        LoadPhoto(w, false); // the same photo, cropped for the new size
    Save();
}

bool DesktopWidgets::IsOurs(HWND h) const
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

// ---- the layer -----------------------------------------------------------------

void CALLBACK DesktopWidgets::OnWinEvent(HWINEVENTHOOK, DWORD event, HWND h, LONG obj, LONG child, DWORD, DWORD)
{
    if (!g_widgets || obj != OBJID_WINDOW || child != CHILDID_SELF || !h || GetAncestor(h, GA_ROOT) != h)
        return;
    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    const bool isOurs = g_widgets->IsOurs(h);
    const bool topmost = (ex & WS_EX_TOPMOST) != 0;
    const bool toolwindow = (ex & WS_EX_TOOLWINDOW) != 0;
    const bool owned = GetWindow(h, GW_OWNER) != nullptr && !(ex & WS_EX_APPWINDOW);
    const bool clickThrough = (ex & (WS_EX_TRANSPARENT | WS_EX_LAYERED)) == (WS_EX_TRANSPARENT | WS_EX_LAYERED);
    if (!ShouldWidgetWinEventTriggerRestack(event, isOurs, topmost, toolwindow, owned, clickThrough, g_widgets->wasShowDesktop_))
        return;
    g_widgets->safetyDirty_ = true;
    if (!g_widgets->restackPosted_) {
        g_widgets->restackPosted_ = true; // a burst of events, one restack right after it
        PostMessageW(g_widgets->host_, WM_WIDGET_RESTACK, 0, 0);
    }
    if (event == EVENT_SYSTEM_FOREGROUND || event == EVENT_SYSTEM_MINIMIZESTART || event == EVENT_SYSTEM_MINIMIZEEND)
        g_widgets->ScheduleRestackFollowup();
}

void DesktopWidgets::PinSentinelBottom()
{
    if (zSentinel_)
        SetWindowPos(zSentinel_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_NOOWNERZORDER);
}

void DesktopWidgets::ParkTopmostFloor()
{
    if (topmostFloor_ && (GetWindowLongPtrW(topmostFloor_, GWL_EXSTYLE) & WS_EX_TOPMOST))
        SetWindowPos(topmostFloor_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING | SWP_NOOWNERZORDER);
}

void DesktopWidgets::ScheduleRestackFollowup()
{
    restackFollowupStage_ = 1;
    SetTimer(host_, kRestackFollowupTimer, kFollowupFirstMs, nullptr);
}

void DesktopWidgets::LogRestackAnomaly(const WidgetStackPlan& plan, HWND fg, DWORD swpErr, bool transition, bool restoredVisibility)
{
    const std::wstring fgCls = fg ? WindowClassOf(fg) : L"(none)", hostCls = plan.desktopClass.empty() ? L"(none)" : plan.desktopClass,
                       lowCls = plan.lowestClass.empty() ? L"(none)" : plan.lowestClass;
    const std::wstring sig = std::to_wstring(plan.showDesktop) + L"|" + std::to_wstring(plan.desktopRaised) + L"|" + std::to_wstring(plan.topmostFloor) + L"|" +
                             std::to_wstring(restoredVisibility) + L"|" + std::to_wstring(plan.topmostAnchors.size()) + L"|" + hostCls + L"|" + lowCls + L"|" +
                             fgCls + L"|" + std::to_wstring(swpErr);
    const ULONGLONG now = GetTickCount64();
    if (!transition && sig == lastRestackSig_ && now - lastRestackLog_ < 30000)
        return;
    lastRestackSig_ = sig;
    lastRestackLog_ = now;
    const wchar_t* kind = swpErr != 0 ?
                              L"swp-failed" :
                              (restoredVisibility && !plan.showDesktop ? L"visibility-restored" : (plan.showDesktop ? L"show-desktop" : L"show-desktop-exit"));
    Log(L"widgets: restack %s (host=%s, lowest=%s, fg=%s, raised=%d, topmost=%d, restored=%d, anchors=%zu, err=%lu)", kind, hostCls.c_str(), lowCls.c_str(),
        fgCls.c_str(), int(plan.desktopRaised), int(plan.topmostFloor), int(restoredVisibility), plan.topmostAnchors.size(), swpErr);
}

void DesktopWidgets::Restack()
{
    if (!enabled_ || widgets_.empty())
        return;
    zMoving_ = true;
    std::vector<HWND> hwnds;
    RECT unionRect{};
    bool haveRect = false;
    for (auto& w : widgets_) {
        if (!ShouldStayVisible(*w))
            continue;
        hwnds.push_back(w->surface->Hwnd());
        if (const WidgetDisplay* d = FindDisplay(w->display)) {
            RECT b = d->bounds;
            if (IsRectEmpty(&b) && d->monitor) {
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(d->monitor, &mi))
                    b = mi.rcMonitor;
            }
            if (!IsRectEmpty(&b)) {
                if (!haveRect) {
                    unionRect = b;
                    haveRect = true;
                } else {
                    UnionRect(&unionRect, &unionRect, &b);
                }
            }
        }
    }
    if (hwnds.empty()) {
        zMoving_ = false;
        return;
    }
    if (!haveRect) {
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
        unionRect = mi.rcMonitor;
    }
    HWND fg = GetForegroundWindow();
    const WidgetStackPlan plan =
        ComputeWidgetStackPlan(CollectStackSnapshot(hwnds, zSentinel_), unionRect, fg ? GetAncestor(fg, GA_ROOT) : nullptr, fg && IsOurs(fg), wasShowDesktop_);
    const bool transition = plan.showDesktop != wasShowDesktop_;
    wasShowDesktop_ = plan.showDesktop;
    if (transition)
        SetTimer(host_, kSafetyTimer, plan.showDesktop ? kSafetyShowDesktopMs : kSafetyNormalMs, nullptr);
    DWORD swpErr = 0;
    bool restoredVisibility = false;
    ApplyWidgetZOrder(hwnds, plan, topmostFloor_, swpErr, &restoredVisibility);
    if (restoredVisibility) {
        for (auto& w : widgets_)
            if (ShouldStayVisible(*w))
                w->surface->Invalidate();
    }
    if (transition || plan.showDesktop || swpErr != 0 || restoredVisibility)
        LogRestackAnomaly(plan, fg, swpErr, transition, restoredVisibility);
    if (!plan.desktopRaised && !plan.sentinelAtBottom)
        PinSentinelBottom();
    zMoving_ = false;
}

void DesktopWidgets::OnDisplayChanged()
{
    if (!enabled_)
        return;
    const auto connected = ConnectedDisplays();
    std::vector<WidgetDisplay> updated;
    updated.reserve(connected.size());
    for (const DisplayInfo& d : connected) {
        if (const WidgetDisplay* prev = FindDisplay(d.id))
            updated.push_back({d.id, d.monitor, d.bounds, d.work, d.primary, prev->stageSide, prev->barEdge, 0.f});
    }
    if (!updated.empty())
        displays_ = std::move(updated);
    RefitToGrid(false);
    Restack();
}

void DesktopWidgets::BlinkCaret()
{
    bool any = false;
    for (auto& wd : widgets_) {
        if (!wd->content.editing)
            continue;
        wd->content.caretOn = !wd->content.caretOn;
        wd->surface->Invalidate();
        any = true;
    }
    if (!any)
        KillTimer(host_, kCaretTimer);
}

void DesktopWidgets::OnHostTimer(WPARAM timerId)
{
    switch (timerId) {
    case kTickTimer: Tick(); break;
    case kSafetyTimer:
        if (std::exchange(safetyDirty_, false) || wasShowDesktop_ ||
            std::ranges::any_of(widgets_, [this](const auto& w) { return NeedsVisibilityRestore(*w); }))
            Restack();
        break;
    case kRestackFollowupTimer:
        if (restackFollowupStage_ == 1) {
            restackFollowupStage_ = 2;
            SetTimer(host_, kRestackFollowupTimer, kFollowupSecondMs, nullptr);
        } else {
            KillTimer(host_, kRestackFollowupTimer);
            restackFollowupStage_ = 0;
        }
        Restack();
        break;
    case kGlideTimer: Glide(); break;
    case kShelfDragTimer: ShelfDragTick(); break;
    case kSaveTimer:
        KillTimer(host_, kSaveTimer);
        Save();
        break;
    case kCaretTimer: BlinkCaret(); break;
    default: break;
    }
}

void DesktopWidgets::OnPhotoReady(LPARAM lp)
{
    auto read = TakePosted<PhotoRead>(lp);
    auto* wd = static_cast<Widget*>(read->widget);
    if (!Has(wd) || read->gen != wd->photoGen || !wd->surface)
        return; // removed, or a newer photo is on its way
    WidgetContent& c = wd->content;
    if (!c.imageKey.empty())
        wd->surface->ForgetImage(c.imageKey);
    c.photo = read->path;
    c.image = read->image.Empty() ? nullptr : std::make_shared<const IconImage>(std::move(read->image));
    c.imageKey = L"photo:" + std::to_wstring(read->gen);
    wd->photoAt = GetTickCount64();
    wd->surface->Invalidate();
}

void DesktopWidgets::InvalidateKind(WidgetKind kind)
{
    for (auto& wd : widgets_)
        if (wd->kind == kind && wd->displayActive && !wd->overflowHidden && wd->surface)
            wd->surface->Invalidate();
}

LRESULT CALLBACK DesktopWidgets::HostProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<DesktopWidgets*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!self)
        return DefWindowProcW(h, m, w, l);
    switch (m) {
    case WM_TIMER: self->OnHostTimer(w); return 0;
    case WM_WIDGET_RESTACK:
        self->restackPosted_ = false;
        self->Restack();
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED: self->OnDisplayChanged(); return 0;
    case WM_SETTINGCHANGE:
        if (w == SPI_SETWORKAREA)
            self->OnDisplayChanged();
        return 0;
    case WM_WIDGET_REMOVE:
        if (auto* gone = reinterpret_cast<Widget*>(l); self->Has(gone))
            self->RemoveNow(*gone);
        return 0;
    case WM_WIDGET_PHOTO: self->OnPhotoReady(l); return 0;
    case WM_WIDGET_WEATHER:
        self->world_.weather = self->weather_->Latest();
        self->world_.city = self->ResolveWidgetCity();
        self->InvalidateKind(WidgetKind::Weather);
        self->InvalidateKind(WidgetKind::Clock);
        self->InvalidateKind(WidgetKind::Digital);
        return 0;
    case WM_WIDGET_MEDIA: self->OnMedia(l); return 0;
    case WM_WIDGET_BEAT: self->InvalidateKind(WidgetKind::Music); return 0;
    case WM_WIDGET_SHELF:
        self->shelfItems_ = self->shelf_->Latest();
        self->world_.shelf = self->shelf_->Read() ? &self->shelfItems_ : nullptr;
        self->InvalidateKind(WidgetKind::DeskFiles);
        self->InvalidateKind(WidgetKind::DeskApps);
        return 0;
    case WM_WIDGET_BLUETOOTH:
        self->world_.bluetooth = self->bluetooth_->Latest();
        self->world_.bluetoothRead = self->bluetooth_->Read();
        self->InvalidateKind(WidgetKind::Bluetooth);
        return 0;
    case WM_TIMECHANGE:
        self->world_.city = self->ResolveWidgetCity();
        self->lastMinute_ = -1;
        self->Tick();
        return 0;
    default: break;
    }
    return DefWindowProcW(h, m, w, l);
}

void DesktopWidgets::Tick()
{
    if (addTargetWindow_ && !IsWindow(addTargetWindow_))
        ClearAddTarget();
    auto active = [](const auto& w) { return w->displayActive && !w->overflowHidden; };
    SYSTEMTIME t = ResolveWidgetClockTime();
    bool minute = t.wMinute != lastMinute_;
    lastMinute_ = t.wMinute;
    if ((minute || t.wSecond % 30 == 0) && onStatusRequest)
        onStatusRequest();
    bool sample = t.wSecond % 2 == 0 && std::ranges::any_of(widgets_, [&](const auto& w) { return active(w) && w->kind == WidgetKind::System; });
    if (sample)
        SampleSystem();
    ULONGLONG now = GetTickCount64();
    // The forecast is fetched while a weather widget shows (or a clock needs UTC offset for a custom city).
    const bool needWeather = std::ranges::any_of(widgets_, [&](const auto& w) {
        return active(w) && (w->kind == WidgetKind::Weather ||
                             (location_.manual && location_.timezone.empty() && (w->kind == WidgetKind::Clock || w->kind == WidgetKind::Digital)));
    });
    weather_->SetActive(needWeather);
    // The Bluetooth batteries are read while a Bluetooth widget is.
    bluetooth_->SetActive(std::ranges::any_of(widgets_, [&](const auto& w) { return active(w) && w->kind == WidgetKind::Bluetooth; }));
    // The link's rates and the minute of them behind them, once a second while a network widget is up.
    UpdateSources();
    const bool playing = mediaSnap_.active && mediaSnap_.state == MediaPlaybackState::Playing;
    const bool watching = std::ranges::any_of(widgets_, [&](const auto& w) { return active(w) && w->kind == WidgetKind::Network; });
    network_->SetActive(watching);
    if (watching)
        network_->Sample();
    for (auto& w : widgets_) {
        if (!w->surface || !active(w))
            continue;
        if (w->kind == WidgetKind::Clock || (minute && WidgetNeedsMinuteRefresh(w->kind)) || (sample && w->kind == WidgetKind::System) ||
            (watching && w->kind == WidgetKind::Network) || (playing && w->kind == WidgetKind::Music))
            w->surface->Invalidate();
        if (w->kind == WidgetKind::Photos && w->photoAt && now - w->photoAt > kPhotoMs)
            LoadPhoto(*w, true);
    }
}

void DesktopWidgets::UpdateSources()
{
    auto shows = [&](WidgetKind kind) {
        return enabled_ && std::ranges::any_of(widgets_, [&](const auto& w) { return w->displayActive && !w->overflowHidden && w->kind == kind; });
    };
    if (shows(WidgetKind::Music) && !media_) {
        // The player's level, sampled as for the bar's entry: the bars move with it, and wake after a quiet.
        beat_ = std::make_shared<MusicFeed>();
        media_ = std::make_unique<MediaSessionWatcher>(host_, WM_WIDGET_MEDIA, [feed = beat_, host = host_](float peak, bool sampling) {
            feed->peak.store(peak, std::memory_order_relaxed);
            feed->playing.store(sampling, std::memory_order_relaxed);
            if (sampling && MusicBars::Loudness(peak) > 0.f && feed->needWake.exchange(false, std::memory_order_acq_rel))
                PostMessageW(host, WM_WIDGET_BEAT, 0, 0);
        });
        media_->SetSamplingActive(true);
        media_->SetFilter(true, L"all", {});
    } else if (!shows(WidgetKind::Music) && media_) {
        media_.reset();
        beat_.reset();
        mediaSnap_ = {};
        world_.media = nullptr;
    }
    // The organizers' icons at the size the larger boxes draw them, on the highest-DPI active display, and what was added to them.
    shelf_->SetActive(shows(WidgetKind::DeskFiles) || shows(WidgetKind::DeskApps), int(std::lround(52 * MaxActiveScale())));
    std::vector<ShelfPin> pins;
    for (const auto& w : widgets_)
        if (w->displayActive && !w->overflowHidden && (w->kind == WidgetKind::DeskFiles || w->kind == WidgetKind::DeskApps))
            pins.insert(pins.end(), w->content.pins.begin(), w->content.pins.end());
    shelf_->SetPins(std::move(pins));
}

void DesktopWidgets::OnMedia(LPARAM lp)
{
    const auto snapshot = TakePosted<MediaSnapshot>(lp);
    if (!media_ || !snapshot)
        return;
    if (snapshot->appId != mediaSnap_.appId || !snapshot->canLyrics)
        world_.mediaLyricsOn = false; // another player's lyrics are not known to be on
    mediaSnap_ = *snapshot;
    world_.media = &mediaSnap_;
    if (mediaSnap_.artworkVersion != mediaArtVersion_) {
        mediaArtVersion_ = mediaSnap_.artworkVersion;
        for (auto& w : widgets_)
            if (w->kind == WidgetKind::Music && w->surface)
                w->surface->ForgetImage(L"wm|art");
        world_.mediaArt = mediaSnap_.artwork && !mediaSnap_.artwork->Empty() ? RoundArtwork(*mediaSnap_.artwork, 12.f / 52.f) : IconImage{};
        world_.mediaArtVersion = mediaArtVersion_;
        world_.mediaTint = mediaSnap_.artwork && !mediaSnap_.artwork->Empty() ? ArtworkTint(*mediaSnap_.artwork) : std::nullopt;
    }
    InvalidateKind(WidgetKind::Music);
}

void DesktopWidgets::SampleSystem()
{
    auto u64 = [](FILETIME f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    FILETIME idle, kernel, user;
    if (GetSystemTimes(&idle, &kernel, &user)) {
        uint64_t i = u64(idle), total = u64(kernel) + u64(user); // kernel time includes idle time
        if (cpuTotal_ && total > cpuTotal_)
            world_.cpu = std::clamp(1.f - float(double(i - cpuIdle_) / double(total - cpuTotal_)), 0.f, 1.f);
        cpuIdle_ = i;
        cpuTotal_ = total;
    }
    constexpr double kGb = 1024.0 * 1024 * 1024;
    if (MEMORYSTATUSEX ms{sizeof(ms)}; GlobalMemoryStatusEx(&ms)) {
        world_.memory = float(ms.dwMemoryLoad) / 100.f;
        world_.memoryTotalGb = double(ms.ullTotalPhys) / kGb;
        world_.memoryGb = double(ms.ullTotalPhys - ms.ullAvailPhys) / kGb;
    }
    if (const ULONGLONG now = GetTickCount64(); ShouldSampleDisk(diskSampled_, now, lastDiskSampleMs_)) {
        diskSampled_ = true;
        lastDiskSampleMs_ = now;
        wchar_t windows[MAX_PATH] = {};
        GetWindowsDirectoryW(windows, MAX_PATH);
        ULARGE_INTEGER avail{}, total{}, free{};
        if (GetDiskFreeSpaceExW(std::wstring(windows).substr(0, 3).c_str(), &avail, &total, &free) && total.QuadPart) {
            world_.disk = 1.f - float(double(free.QuadPart) / double(total.QuadPart));
            world_.diskFreeGb = double(avail.QuadPart) / kGb;
        }
    }
}

// ---- painting ------------------------------------------------------------------

// Without glass there is no glass shadow: a soft one of its own in the margin, drawn behind
// the opaque rounded face via DESTINATION_OVER so the opaque face occludes the interior.
void DesktopWidgets::PaintShadow(Widget& w, Canvas& c, D2D1_RECT_F face)
{
    ID2D1DeviceContext* d2d = c.D2D();
    winrt::com_ptr<ID2D1Device> dev;
    d2d->GetDevice(dev.put());
    const float fw = face.right - face.left, fh = face.bottom - face.top;
    auto& entry = w.shadow;
    if (!entry.shadow || entry.device.get() != dev.get() || entry.w != fw || entry.h != fh || entry.scale != c.scale) {
        entry = {};
        winrt::com_ptr<ID2D1CommandList> shadow;
        winrt::com_ptr<ID2D1SolidColorBrush> brush;
        if (FAILED(d2d->CreateCommandList(shadow.put())) || FAILED(d2d->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.018f), brush.put())))
            return;
        winrt::com_ptr<ID2D1Image> target;
        D2D1_MATRIX_3X2_F transform{};
        d2d->GetTarget(target.put());
        d2d->GetTransform(&transform);
        d2d->SetTarget(shadow.get());
        d2d->SetTransform(D2D1::Matrix3x2F::Identity());
        for (int i = 9; i >= 1; --i) {
            const D2D1_RECT_F px = c.Px(D2D1::RectF(face.left - float(i), face.top - float(i) + 2, face.right + float(i), face.bottom + float(i) + 2));
            const float r = (kWidgetRadius + float(i)) * c.scale;
            d2d->FillRoundedRectangle(D2D1::RoundedRect(px, r, r), brush.get());
        }
        d2d->SetTarget(target.get());
        d2d->SetTransform(transform);
        if (FAILED(shadow->Close()))
            return;
        entry.device = std::move(dev);
        entry.shadow = std::move(shadow);
        entry.w = fw;
        entry.h = fh;
        entry.scale = c.scale;
    }
    d2d->DrawImage(entry.shadow.get(), nullptr, nullptr, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, D2D1_COMPOSITE_MODE_DESTINATION_OVER);
}

// The bars as the card moves them (MusicBars), frame by frame while they move; settled while the
// music plays, they wait for the sampler's wake (WM_WIDGET_BEAT).
void DesktopWidgets::StepBars(Widget& w, Canvas& c)
{
    const bool playing = mediaSnap_.active && mediaSnap_.state == MediaPlaybackState::Playing;
    const double dt = w.barsMs > 0 ? c.now - w.barsMs : 16;
    w.barsMs = c.now;
    const float peak = beat_ ? beat_->EffectivePeak() : 0.f;
    if (w.bars.Step(peak, playing, 1.f, dt))
        c.Continue();
    else if (beat_ && playing)
        beat_->needWake.store(true, std::memory_order_release);
    for (size_t i = 0; i < MusicBars::kCount; ++i)
        world_.mediaBars[i] = w.bars.Height(i);
}

// An organizer's view on its way to where the wheel sent it: an exponential follow (about 70 ms to
// cover two thirds of the way), frame by frame, so a notch glides instead of jumping a row.
float DesktopWidgets::GlideScroll(Widget& w, Canvas& c)
{
    const float target = w.content.scroll;
    const double dt = w.scrollMs > 0 ? std::min(c.now - w.scrollMs, 50.0) : 16.0;
    w.shownScroll += (target - w.shownScroll) * (1.f - std::exp(-float(dt) / 70.f));
    if (std::abs(target - w.shownScroll) < 0.5f) {
        w.shownScroll = target;
        w.scrollMs = 0;
    } else {
        w.scrollMs = c.now;
        c.Continue();
    }
    return w.shownScroll;
}

void DesktopWidgets::Paint(Widget& w, Canvas& c)
{
    RECT rect = w.surface->Rect();
    const float width = float(rect.right - rect.left) / c.scale, height = float(rect.bottom - rect.top) / c.scale;
    const auto bounds = D2D1::RectF(0, 0, width, height);
    // Preserve each size's layout. Only its viewport grows or shrinks, so a
    // large face is revealed without squeezing its columns into a small one.
    c.Clip(bounds);
    if (c.panel && material_ != WidgetMaterial::Color)
        c.Fill(bounds, 0, c.theme.panel);
    if (w.kind == WidgetKind::Clock || w.kind == WidgetKind::Digital)
        world_.now = ResolveWidgetClockTime();
    else
        GetLocalTime(&world_.now);
    world_.city = ResolveWidgetCity();
    if (w.kind == WidgetKind::Reminders)
        w.content.scroll = std::clamp(w.content.scroll, 0.f, ReminderScrollMax(w.content, w.size));
    if (w.kind == WidgetKind::Music)
        StepBars(w, c);
    const float scrollTo = w.content.scroll;
    if (w.kind == WidgetKind::DeskFiles || w.kind == WidgetKind::DeskApps) {
        PruneWidgetShelfKeys(w.shelfKeys, *w.surface, w.kind, w.content, world_);
        w.content.scroll = GlideScroll(w, c);
    }
    PaintWidget(c, w.kind, w.size, material_, w.content, world_, w.hits);
    w.content.scroll = scrollTo;
    if (Resizable(w.kind)) {
        // Both corners use the same quiet arc; either can be dragged to resize.
        const float a = w.gripFade.Step((w.hover || w.resizing) && !w.dragging, c.now);
        if (w.gripFade.moving)
            c.Continue();
        if (a > 0.005f) {
            const float r = kWidgetRadius, h = height;
            const D2D1_COLOR_F grip = kit::Alpha(c.theme.subtext, c.theme.subtext.a * a);
            c.Arc(r, h - r, r - 6, 100.f, 170.f, grip, 3.5f);
            c.Arc(width - r, h - r, r - 6, 10.f, 80.f, grip, 3.5f);
        }
    }
    c.Unclip();
    c.MaskRounded(bounds, kWidgetRadius);
    if (material_ == WidgetMaterial::Color)
        PaintShadow(w, c, bounds);
    if (w.content.editing)
        PlaceImeWindow(w);
}

} // namespace atrium
