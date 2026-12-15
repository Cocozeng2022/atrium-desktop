#include "ui/launchpad.h"
#include "design_tokens.h"

#include "clock.h"
#include "localization.h"
#include "shell/keyboard_hook.h"
#include "shell/launchpad_categories.h"
#include "ui/launchpad_page_ids.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string_view>

namespace atrium {

namespace launchpad {

constexpr double kOpenMs = 300, kCloseMs = 200, kCatRevealMs = 200;
constexpr double kLoadWaitMs = 4000; // the longest the spinner waits for the icons
// The window: about two thirds of the work area, within these bounds (DIP), and 24 DIP clear of its edges.
constexpr float kMinW = 680, kMaxW = 960, kMinH = 480, kMaxH = 656, kMinRadius = design::kRadiusXl, kClear = design::kSpaceXl;
constexpr float kSearchW = 288, kSearchH = design::kControlFieldHeight, kSearchTop = design::kSpaceXxl;
constexpr float kLabel = design::kTypeFootnote, kLabelH = design::kTypeFootnoteLine, kLabelGap = design::kSpaceS;
constexpr float kDotsFromBottom = 40, kDotStep = design::kControlDotsStep;
constexpr motion::Spring kPageSpring{0.42f, 0.9f};

} // namespace launchpad

using namespace launchpad;

namespace {

using kit::Alpha;

} // namespace

Launchpad::Launchpad(HINSTANCE instance, AppCatalog& catalog) : surface_(instance, L"Atrium Launchpad", true, 0), catalog_(catalog)
{
    surface_.SetMaterial(MaterialSurface::Launchpad);
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };
    surface_.onDismiss = [this] {
        if (!DialogOpen())
            Close(false);
    };
}

Launchpad::~Launchpad()
{
    if (alive_)
        *alive_ = false;
    if (dialogState_)
        *dialogState_ = false;
    if (mouseWatcherToken_ > 0)
        KeyboardHook::Instance().RemoveMouseDownWatcher(std::exchange(mouseWatcherToken_, 0));
    if (auto done = std::exchange(pickDone_, {}))
        done(std::nullopt);
}

void Launchpad::Open(RECT work, HWND previous)
{
    if (DialogOpen())
        return;
    if (auto done = std::exchange(pickDone_, {})) // opened anew while apps were chosen for another list
        done(std::nullopt);
    previous_ = previous;
    layout_ = LoadLaunchpadLayout();
    if (!layout_.categoriesInitialized)
        layout_.categories = DefaultLaunchpadCategories();
    activeCategory_ = kAllCategoryId;
    pickCategory_.clear();
    picked_.clear();
    pickedBefore_.clear();
    pickOrder_.clear();
    catScrollX_ = catMaxScroll_ = 0.f;
    ensureCatVisible_ = false;
    catDragHover_ = -1;
    lifted_ = -1;
    liftedFromFolder_ = dragInFolder_ = false;
    mergeTarget_ = dragPendingSlot_ = -1;
    dragEdge_ = 0;
    stale_ = false;
    inlineEdit_ = InlineEdit::None;
    editCatId_.clear();
    nameDraft_.clear();
    tilePos_.clear();
    BuildStartFolderMap();
    apps_ = LaunchableApps();
    Split();
    openFolder_.clear();
    query_.clear();
    composition_.clear();
    searchFocused_ = false;
    caretX_ = 0;
    shown_.clear();
    Size(work);
    iconPx_ = IconPx(work);
    const float s = PopupScale(work);
    const LONG cx = (work.left + work.right) / 2, cy = (work.top + work.bottom) / 2;
    const LONG halfW = std::lround(w_ * s / 2), halfH = std::lround(h_ * s / 2);
    const RECT rect = full_ ? Monitor(work) : RECT{cx - halfW, cy - halfH, cx + halfW, cy + halfH};
    page_ = 0;
    pageShown_ = pageSpeed_ = 0;
    sel_ = hover_ = pressed_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    down_ = dragging_ = closing_ = launched_ = false;
    wheel_ = 0;
    states_.Clear();
    KillTimer(surface_.Hwnd(), kCloseTimer);
    openedMs_ = lastPaint_ = revealedMs_ = ClockMs();
    gridRevealMs_ = 0;
    pageIconIds_ = PageIconIds(page_);
    loading_ = !pageIconIds_.empty() && !catalog_.IconsReady(pageIconIds_, iconPx_); // current page icons first
    surface_.SetRadius(Radius());
    surface_.SetRegion({}); // Restore the full sheet before it becomes interactive.
    surface_.Show(rect, true, POINT{cx, cy}, false);
    if (mouseWatcherToken_ <= 0)
        mouseWatcherToken_ = KeyboardHook::Instance().AddMouseDownWatcher(surface_.Hwnd(), kOutsideClickMsg);
    UpdatePageTargets(false);
    PublishGlass(openedMs_);
    if (const UINT blink = GetCaretBlinkTime(); blink != INFINITE)
        SetTimer(surface_.Hwnd(), kCaretTimer, std::max(1u, blink), nullptr);
    PlaceIme();
    catalog_.Refresh();
}

void Launchpad::SetHideLabels(bool on)
{
    if (hideLabels_ == on)
        return;
    hideLabels_ = on;
    if (surface_.Visible())
        surface_.Invalidate();
}

void Launchpad::Size(RECT work)
{
    const float s = PopupScale(work);
    if (full_) { // the monitor, the bar's included
        const RECT m = Monitor(work);
        w_ = float(m.right - m.left) / s;
        h_ = float(m.bottom - m.top) / s;
        grid_ = ComputeLaunchpadGrid(w_, h_, true);
        return;
    }
    const float workW = float(work.right - work.left) / s, workH = float(work.bottom - work.top) / s;
    w_ = std::min(std::clamp(workW * 0.62f, kMinW, kMaxW), workW - 2 * kClear);
    h_ = std::min(std::clamp(workH * 0.66f, kMinH, kMaxH), workH - 2 * kClear);
    grid_ = ComputeLaunchpadGrid(w_, h_);
}

RECT Launchpad::Monitor(RECT work)
{
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromRect(&work, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcMonitor;
}

std::vector<CatalogApp> Launchpad::LaunchableApps() const
{
    std::vector<CatalogApp> apps = catalog_.Apps();
    std::erase_if(apps, [](const CatalogApp& a) { return !AppCatalog::IsLaunchable(a); });
    // Windows' own places among them, named and drawn by Windows (ReadPlaces): This PC, the Recycle Bin, the
    // network and Control Panel; the user's folders stay in File Explorer.
    for (const CatalogApp& app : catalog_.StartApps())
        for (const wchar_t* place : {L"shell:MyComputerFolder", L"shell:RecycleBinFolder", L"shell:NetworkPlacesFolder", L"shell:ControlPanelFolder"})
            if (app.searchOnly && app.id == place)
                apps.push_back(app);
    // As on macOS: Windows' own first, then the apps in the order they came (by name among equals).
    std::ranges::stable_sort(apps, {}, &CatalogApp::installed);
    for (const LaunchpadCustomApp& custom : layout_.customApps) {
        if (custom.path.empty())
            continue;
        if (std::ranges::any_of(apps, [&](const CatalogApp& a) { return SameLaunchpadId(a.id, custom.path); }))
            continue;
        apps.push_back(BuildCachedCustomCatalogApp(custom.path, custom.name, custom.target, custom.args, custom.aumid, custom.workDir));
    }
    return apps;
}

std::vector<std::wstring> Launchpad::PageIconIds(int page) const
{
    return ExpandLaunchpadPageIds(Shown(), page, grid_.perPage, [&](std::wstring_view id) { return FolderApps(id); });
}

void Launchpad::UpdatePageTargets(bool prioritize)
{
    pageIconIds_ = PageIconIds(page_);
    if (!surface_.Visible() || closing_)
        return;
    std::vector<std::wstring> adjacent;
    const int pages = Pages();
    if (page_ + 1 < pages)
        adjacent = PageIconIds(page_ + 1);
    if (page_ > 0) {
        std::vector<std::wstring> prev = PageIconIds(page_ - 1);
        adjacent.insert(adjacent.end(), prev.begin(), prev.end());
    }
    catalog_.SetAheadIcons(adjacent, iconPx_);
    if (prioritize && !pageIconIds_.empty())
        catalog_.IconsReady(pageIconIds_, iconPx_);
}

int Launchpad::IconPx(RECT work) const { return int(std::lround(grid_.iconDip * PopupScale(work))); }

void Launchpad::Prewarm(RECT work)
{
    if (surface_.Visible() || !catalog_.Loaded())
        return;
    layout_ = LoadLaunchpadLayout();
    if (!layout_.categoriesInitialized)
        layout_.categories = DefaultLaunchpadCategories();
    activeCategory_ = kAllCategoryId;
    BuildStartFolderMap();
    apps_ = LaunchableApps();
    Split();
    Size(work);
    const int px = IconPx(work);
    auto lookup = [&](std::wstring_view id) { return FolderApps(id); };
    std::vector<std::wstring> page0 = ExpandLaunchpadPageIds(tiles_, 0, grid_.perPage, lookup);
    std::vector<std::wstring> page1 =
        PageCount(tiles_.size(), grid_.perPage) > 1 ? ExpandLaunchpadPageIds(tiles_, 1, grid_.perPage, lookup) : std::vector<std::wstring>{};
    std::vector<std::wstring> keyIds = page0;
    keyIds.insert(keyIds.end(), page1.begin(), page1.end());
    if (prewarmed_ == std::make_pair(px, keyIds))
        return;
    prewarmed_ = {px, std::move(keyIds)};
    catalog_.SetAheadIcons(page0, px);
    if (!page1.empty())
        catalog_.PrefetchIcons(page1, px);
}

void Launchpad::Close(bool launched)
{
    if (DialogOpen() || !surface_.Visible() || closing_)
        return;
    if (pickCategory_ == kExternalPick) {
        FinishExternalPick(false); // closes Launchpad, the list hears nothing was chosen
        return;
    }
    closing_ = true;
    launched_ = launched;
    if (mouseWatcherToken_ > 0)
        KeyboardHook::Instance().RemoveMouseDownWatcher(std::exchange(mouseWatcherToken_, 0));
    KillTimer(surface_.Hwnd(), kCaretTimer);
    down_ = dragging_ = false;
    pressed_ = -1;
    CancelDrag();
    if (GetCapture() == surface_.Hwnd())
        ReleaseCapture();
    closedMs_ = ClockMs();
    lastClosed_ = GetTickCount64();
    composition_.clear();
    searchFocused_ = false;
    inlineEdit_ = InlineEdit::None;
    editCatId_.clear();
    SetTimer(surface_.Hwnd(), kCloseTimer, UINT(kCloseMs) + 20, nullptr);
    surface_.Invalidate();
}

void Launchpad::Finish()
{
    KillTimer(surface_.Hwnd(), kCloseTimer);
    closing_ = false;
    // The topmost HWND survives closing and display changes. Drop its hit area
    // once the fade ends, even when the sheet covered the entire monitor.
    surface_.SetRegionNone();
    surface_.Hide(false); // the sheet has already faded
    catalog_.SetVisibleIcons(VisibleIconsOwner::Launchpad, {});
    askedIcons_.clear();
    if (!launched_ && previous_ && IsWindow(previous_)) {
        const HWND fg = GetForegroundWindow();
        wchar_t cls[64] = {};
        if (fg && fg != surface_.Hwnd())
            GetClassNameW(fg, cls, int(std::size(cls)));
        if (!fg || fg == surface_.Hwnd() || std::wstring_view(cls) == L"AtriumBarInput")
            SetForegroundWindow(previous_);
    }
}

void Launchpad::Refresh(bool listChanged)
{
    if (!surface_.Visible() || closing_)
        return;
    if (listChanged) {
        if (lifted_ >= 0) {
            stale_ = true;
            return;
        }
        auto apps = LaunchableApps();
        const bool changed = apps.size() != apps_.size() || !std::equal(apps.begin(), apps.end(), apps_.begin(), [](const CatalogApp& a, const CatalogApp& b) {
                                 return a.id == b.id && a.name == b.name && a.system == b.system && a.microsoft == b.microsoft;
                             });
        if (changed) {
            BuildStartFolderMap();
            apps_ = std::move(apps);
            Split();
            if (!openFolder_.empty()) {
                const auto* folder = FolderApps(openFolder_);
                if (!folder || folder->empty())
                    openFolder_.clear();
            }
            if (!query_.empty())
                Filter();
            page_ = std::min(page_, Pages() - 1);
            UpdatePageTargets(true);
        }
    }
    surface_.Invalidate();
}

void Launchpad::Filter()
{
    shown_.clear();
    const AppCatalog::PreparedQuery q = AppCatalog::PrepareQuery(query_);
    for (const auto& app : apps_)
        if (!Hidden(app.id) && AppCatalog::MatchesPrepared(app, q))
            shown_.push_back(app);
    page_ = 0;
    pageShown_ = pageSpeed_ = 0;
    sel_ = query_.empty() || shown_.empty() ? -1 : 0; // Enter opens the best match
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    UpdatePageTargets(true);
}

const std::vector<CatalogApp>* Launchpad::FolderApps(std::wstring_view id) const
{
    if (id == kFolderId)
        return &system_;
    if (id == kMicrosoftFolderId)
        return &microsoft_;
    if (auto it = customFolders_.find(std::wstring(id)); it != customFolders_.end())
        return &it->second;
    return nullptr;
}

std::wstring Launchpad::FolderTitle(std::wstring_view id) const
{
    if (id == kMicrosoftFolderId)
        return Tr(L"Microsoft apps");
    if (id == kFolderId)
        return Tr(L"System apps");
    if (auto it = customFolderNames_.find(std::wstring(id)); it != customFolderNames_.end() && !it->second.empty())
        return it->second;
    return Tr(L"New folder");
}

bool Launchpad::Hidden(const std::wstring& id) const
{
    return std::ranges::any_of(layout_.hidden, [&](const std::wstring& hiddenId) { return SameLaunchpadId(hiddenId, id); });
}

void Launchpad::SplitCustomFolders(const std::map<std::wstring, const CatalogApp*>& byId, const std::vector<LaunchpadFolder>& folders,
                                   std::set<std::wstring>& grouped)
{
    for (const LaunchpadFolder& f : folders) {
        if (!IsCustomFolder(f.id))
            continue;
        std::vector<CatalogApp> members;
        for (const std::wstring& appId : f.apps) {
            const std::wstring key = NormalizeLaunchpadId(appId);
            if (auto it = byId.find(key); it != byId.end() && grouped.insert(key).second)
                members.push_back(*it->second);
        }
        if (members.empty())
            continue;
        const std::wstring title = f.name.empty() ? Tr(L"New folder") : f.name;
        customFolderNames_[f.id] = title;
        customFolders_[f.id] = std::move(members);
        tiles_.push_back(CatalogApp{.name = title, .id = f.id});
    }
}

// The built-in folders as arranged first; then each app by its kind, unless it was taken out onto the
// grid (the root order names it).
void Launchpad::SplitBuiltInFolders(const std::map<std::wstring, const CatalogApp*>& byId, std::set<std::wstring>& grouped)
{
    for (const LaunchpadFolder& f : layout_.folders) {
        if (!IsBuiltInFolder(f.id))
            continue;
        auto& members = f.id == kFolderId ? system_ : microsoft_;
        for (const std::wstring& appId : f.apps)
            if (auto it = byId.find(NormalizeLaunchpadId(appId)); it != byId.end() && grouped.insert(it->first).second)
                members.push_back(*it->second);
    }
    std::set<std::wstring> onGrid;
    for (const std::wstring& id : layout_.order)
        onGrid.insert(NormalizeLaunchpadId(id));
    for (const CatalogApp& app : apps_) {
        const std::wstring key = NormalizeLaunchpadId(app.id);
        if (Hidden(app.id) || grouped.contains(key))
            continue;
        const bool kept = !onGrid.contains(key);
        (kept && app.system ? system_ : kept && app.microsoft ? microsoft_ : tiles_).push_back(app);
    }
}

// Built-in utilities go into System apps, built-in Microsoft tools into Microsoft apps, user folders hold grouped apps.
void Launchpad::Split()
{
    tiles_.clear();
    microsoft_.clear();
    system_.clear();
    customFolders_.clear();
    customFolderNames_.clear();
    const LaunchpadCategory* cat = ActiveCategory();
    if (activeCategory_ != kAllCategoryId && !cat)
        activeCategory_ = kAllCategoryId;
    std::map<std::wstring, const CatalogApp*> byId;
    for (const CatalogApp& app : apps_)
        if (!Hidden(app.id) && (!cat || AppInLaunchpadCategory(app, StartFolderFor(app.id), *cat)))
            byId.emplace(NormalizeLaunchpadId(app.id), &app);
    std::set<std::wstring> grouped;
    SplitCustomFolders(byId, cat ? cat->folders : layout_.folders, grouped);
    if (!cat) {
        SplitBuiltInFolders(byId, grouped);
        if (!microsoft_.empty())
            tiles_.push_back(CatalogApp{.name = Tr(L"Microsoft apps"), .id = kMicrosoftFolderId});
        if (!system_.empty())
            tiles_.push_back(CatalogApp{.name = Tr(L"System apps"), .id = kFolderId});
    } else {
        for (const CatalogApp& app : apps_) {
            const std::wstring key = NormalizeLaunchpadId(app.id);
            if (byId.contains(key) && !grouped.contains(key))
                tiles_.push_back(app);
        }
    }
    ApplyOrder();
}

void Launchpad::ShowFolder(const std::wstring& id)
{
    if (inlineEdit_ != InlineEdit::None)
        FinishInlineEdit(false);
    const std::wstring closing = openFolder_;
    openFolder_ = id;
    sel_ = hover_ = pressed_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    states_.Clear();
    revealedMs_ = ClockMs(); // its apps settle in as the pages' did
    if (!id.empty()) {
        page_ = 0;
    } else {
        auto it = std::ranges::find(tiles_, std::wstring_view(closing), &CatalogApp::id);
        const int idx = it != tiles_.end() ? int(it - tiles_.begin()) : int(tiles_.size()) - 1;
        page_ = std::clamp(idx / std::max(1, grid_.perPage), 0, Pages() - 1);
    }
    pageShown_ = float(page_);
    pageSpeed_ = 0;
    UpdatePageTargets(true);
    surface_.Invalidate();
}

int Launchpad::Pages() const
{
    const bool dragHere = lifted_ >= 0 && Arranging() && (dragInFolder_ ? openFolder_ == dragFolderId_ : openFolder_.empty());
    const size_t n = dragHere ? DragOrder().size() : Shown().size() + (ShowsAddTile() ? 1 : 0);
    return std::max(1, PageCount(n, grid_.perPage));
}

float Launchpad::OpenAmount(double now) const
{
    if (closing_)
        return 1 - motion::EaseOut(float((now - closedMs_) / kCloseMs));
    return motion::EaseOut(float((now - openedMs_) / kOpenMs));
}

D2D1_RECT_F Launchpad::Cell(int slot) const
{
    const int row = slot / grid_.cols, col = slot % grid_.cols;
    const float x = grid_.gridLeft + float(col) * grid_.cellW, y = grid_.gridTop + float(row) * grid_.cellH;
    return D2D1::RectF(x, y, x + grid_.cellW, y + grid_.cellH);
}

D2D1_RECT_F Launchpad::SearchRect() const { return D2D1::RectF(w_ / 2 - kSearchW / 2, kSearchTop, w_ / 2 + kSearchW / 2, kSearchTop + kSearchH); }

float Launchpad::Radius() const { return full_ ? 0.f : std::max(radius_, kMinRadius); }

// The window's glass, fading with the opening and the closing.
void Launchpad::PublishGlass(double now)
{
    const float a = OpenAmount(now);
    ShapeDip sheet{D2D1::RectF(0, 0, w_, h_), Radius()};
    sheet.fade = 1 - a;
    surface_.SetShapes({sheet}, a > 0 && a < 1);
}

void Launchpad::Paint(Canvas& c)
{
    if (tint_) { // light ink on the veil, whatever the glass under it
        c.theme = Theme::For(false);
        c.inkDark = 0;
        c.ink = {};
    }
    const Theme& t = c.theme;
    const float dt = float(std::clamp(c.now - lastPaint_, 0.0, 100.0)) / 1000.f;
    lastPaint_ = c.now;
    glideMs_ = dt * 1000;
    if (!dragging_) {
        kPageSpring.Step(pageShown_, pageSpeed_, float(page_), dt);
        if (motion::Spring::AtRest(pageShown_, pageSpeed_, float(page_))) {
            pageShown_ = float(page_);
            pageSpeed_ = 0;
        } else {
            c.Continue();
        }
    }
    const float a = OpenAmount(c.now);
    PublishGlass(c.now);
    if (a > 0 && a < 1)
        c.Continue();
    const D2D1_RECT_F all = D2D1::RectF(0, 0, w_, h_);
    if (c.panel)
        c.Fill(all, Radius(), Alpha(t.panel, a));
    if (tint_) {
        const D2D1_COLOR_F veil = kit::Argb(design::kColorScrimLaunchpad);
        c.Fill(all, Radius(), Alpha(veil, veil.a * a));
    }
    if (loading_ && !closing_) {
        if (pageIconIds_.empty() || catalog_.IconsReady(pageIconIds_, iconPx_) || c.now - openedMs_ > kLoadWaitMs) {
            loading_ = false;
            revealedMs_ = c.now;
        }
        c.Continue();
    }
    // The apps settle from a little larger as the sheet fades in (or once their icons are read), and grow
    // away as it fades out.
    c.BeginGroup(a, 1 + (closing_ ? 0.05f : 0.08f) * (1 - a), w_ / 2, h_ / 2);
    hits_.clear();
    visibleIcons_.clear();
    tipText_.clear();
    tipRect_ = {};
    catBarRect_ = {};
    catDragPills_.clear();
    PaintSearch(c, t, a);
    if (loading_) {
        PaintSpinner(c, t, a);
    } else {
        PaintRevealedSheet(c, t);
    }
    c.EndGroup();
    if (visibleIcons_ != askedIcons_) {
        askedIcons_ = visibleIcons_;
        catalog_.SetVisibleIcons(VisibleIconsOwner::Launchpad, visibleIcons_); // the pages on screen first
    }
}

void Launchpad::PaintRevealedSheet(Canvas& c, const Theme& t)
{
    const float r = closing_ || revealedMs_ <= openedMs_ ? 1.f : motion::EaseOut(float((c.now - revealedMs_) / kOpenMs));
    if (r < 1)
        c.Continue();
    c.BeginGroup(r, 1 + 0.08f * (1 - r), w_ / 2, h_ / 2);
    if (Picking())
        PaintPickHeader(c, t);
    if (!openFolder_.empty() && query_.empty())
        PaintFolderHeader(c, t, r);
    else if (query_.empty() && openFolder_.empty() && !Picking())
        PaintCategoryBar(c, t, r);
    const float e = closing_ || gridRevealMs_ <= 0 ? 1.f : motion::EaseOut(float((c.now - gridRevealMs_) / kCatRevealMs));
    if (e < 1)
        c.Continue();
    c.BeginGroup(e, 1 + 0.04f * (1 - e), w_ / 2, (grid_.gridTop + h_ - kDotsFromBottom) * 0.5f);
    const D2D1_RECT_F gridArea = D2D1::RectF(0, grid_.gridTop, w_, h_ - kDotsFromBottom);
    if (Shown().empty() && !query_.empty())
        kit::EmptyState(c, t, gridArea, {std::nullopt, Tr(L"No matching apps")});
    else if (query_.empty() && openFolder_.empty() && Shown().empty() && activeCategory_ != kAllCategoryId && !ShowsAddTile())
        kit::EmptyState(c, t, gridArea, {std::nullopt, Tr(L"No apps in this category")});
    const int first = int(std::floor(pageShown_));
    for (int page = first; page <= first + 1; ++page)
        if (page >= 0 && page < Pages() && std::abs(float(page) - pageShown_) < 1)
            PaintPage(c, t, page, (float(page) - pageShown_) * w_);
    if (gliding_)
        c.Continue();
    gliding_ = false;
    PaintDots(c, t);
    c.EndGroup();
    PaintHoverTip(c, t);
    PaintDragEdgeArrows(c, t);
    PaintLifted(c, t);
    c.EndGroup();
}

void Launchpad::PaintSearch(Canvas& c, const Theme& t, float shown)
{
    const D2D1_RECT_F r = SearchRect();
    const UINT blink = GetCaretBlinkTime();
    const bool focused = searchFocused_ && inlineEdit_ == InlineEdit::None;
    const bool caretOn = shown >= 1 && focused && (blink == INFINITE || (ULONGLONG(c.now) / std::max(1u, blink)) % 2 == 0);
    const kit::State s = states_.Of(c, std::to_wstring(kSearch), hoverHit_ == kSearch && lifted_ < 0, pressed_ == kSearch);
    const kit::State clear = states_.Of(c, std::to_wstring(kSearchClear), hoverHit_ == kSearchClear && lifted_ < 0, pressed_ == kSearchClear);
    const kit::FieldParts parts = kit::Field(c, t, r, {query_, composition_, Tr(L"Search"), focused, caretOn}, false, s, clear);
    caretX_ = parts.caretX;
    if (parts.clear)
        hits_.push_back({*parts.clear, kSearchClear});
    hits_.push_back({r, kSearch});
}

void Launchpad::PaintFolderHeader(Canvas& c, const Theme& t, float shown)
{
    const float top = kSearchTop + kSearchH + 6, midY = (top + grid_.gridTop) * 0.5f;
    const std::wstring title = FolderTitle(openFolder_);
    const bool editing = inlineEdit_ == InlineEdit::Folder;
    const float boxW =
        std::clamp(std::max(180.f, c.TextWidth(editing ? nameDraft_ + composition_ : title, design::kTypeHeadline, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 32.f), 180.f,
                   w_ * 0.5f);
    folderTitleRect_ = D2D1::RectF((w_ - boxW) * 0.5f, midY - 15, (w_ + boxW) * 0.5f, midY + 15);
    if (IsCustomFolder(openFolder_))
        hits_.push_back({folderTitleRect_, kFolderTitle});
    if (!editing) {
        c.Text(title, D2D1::RectF(0, top, w_, grid_.gridTop), design::kTypeHeadline, t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
        return;
    }
    const UINT blink = GetCaretBlinkTime();
    const bool caretOn = shown >= 1.f && (blink == INFINITE || (ULONGLONG(c.now) / std::max(1u, blink)) % 2 == 0);
    const kit::FieldParts parts = kit::Field(c, t, folderTitleRect_, {nameDraft_, composition_, Tr(L"New folder"), true, caretOn, false, true}, false, {});
    caretX_ = parts.caretX;
}

void Launchpad::PaintPage(Canvas& c, const Theme& t, int page, float dx)
{
    const bool dragHere = lifted_ >= 0 && Arranging() && (dragInFolder_ ? openFolder_ == dragFolderId_ : openFolder_.empty());
    if (dragHere) {
        const std::vector<int> order = DragOrder();
        const LaunchpadSlice slice = PageSlice(order.size(), page, grid_.perPage);
        for (size_t s = slice.begin; s < slice.end; ++s) {
            const int idx = order[s];
            if (idx < 0)
                continue;
            const D2D1_RECT_F cell = Cell(int(s - slice.begin));
            const D2D1_RECT_F at = D2D1::RectF(cell.left + dx, cell.top, cell.right + dx, cell.bottom);
            if (at.right >= 0 && at.left <= w_)
                PaintTile(c, t, Shown()[size_t(idx)], idx, Glide(Shown()[size_t(idx)].id, cell, page, dx));
        }
        return;
    }
    const LaunchpadSlice slice = PageSlice(Shown().size(), page, grid_.perPage);
    for (size_t i = slice.begin; i < slice.end; ++i) {
        const D2D1_RECT_F cell = Cell(int(i - slice.begin));
        const D2D1_RECT_F at = D2D1::RectF(cell.left + dx, cell.top, cell.right + dx, cell.bottom);
        if (at.right < 0 || at.left > w_)
            continue;
        PaintTile(c, t, Shown()[i], int(i), Arranging() ? Glide(Shown()[i].id, cell, page, dx) : at);
        if (std::abs(dx) < 1)
            hits_.push_back({at, int(i)});
    }
    // A category's last slot: Add apps.
    if (const size_t slot = Shown().size(); ShowsAddTile() && slot / size_t(std::max(1, grid_.perPage)) == size_t(page)) {
        const D2D1_RECT_F cell = Cell(int(slot % size_t(std::max(1, grid_.perPage))));
        const D2D1_RECT_F at = D2D1::RectF(cell.left + dx, cell.top, cell.right + dx, cell.bottom);
        PaintAddAppsTile(c, t, at);
        if (std::abs(dx) < 1)
            hits_.push_back({at, kAddApps});
    }
}

void Launchpad::PaintTile(Canvas& c, const Theme& t, const CatalogApp& app, int index, D2D1_RECT_F cell)
{
    const float icon = grid_.iconDip, iconR = icon * 0.24f, block = hideLabels_ ? icon : icon + kLabelGap + kLabelH;
    const float cx = (cell.left + cell.right) / 2, top = cell.top + (cell.bottom - cell.top - block) / 2;
    const D2D1_RECT_F ir = D2D1::RectF(cx - icon / 2, top, cx + icon / 2, top + icon);
    const kit::State s = index >= 0 ? states_.Of(c, std::to_wstring(index), hover_ == index, pressed_ == index && lifted_ < 0) : kit::State{};
    const float sel = index >= 0 ? states_.Hover(c, L"sel:" + std::to_wstring(index), sel_ == index) : 0.f;
    constexpr float kPlatePadTop = 12.f, kRingPad = 5.f;
    const float half = std::min((cell.right - cell.left) / 2 - 4, icon * 0.5f + 22);
    const D2D1_RECT_F plate = D2D1::RectF(cx - half, top - kPlatePadTop, cx + half, top + block + 10);
    const float plateR = std::min(iconR + std::min(half - icon * 0.5f, kPlatePadTop), std::min(plate.right - plate.left, plate.bottom - plate.top) / 2);
    if (s.hover > 0.001f || s.press > 0.001f)
        c.Fill(plate, plateR, kit::Plate(t, s));
    if (sel > 0.001f)
        kit::FocusRing(c, t, plate, plateR, sel);
    const float into = index >= 0 ? states_.Hover(c, std::to_wstring(-10000 - index), lifted_ >= 0 && !dragInFolder_ && mergeTarget_ == index) : 0.f;
    const float scale = s.press > 0.01f ? kit::PressScale(s.press) : 1 + 0.03f * std::max(s.hover, sel) + 0.10f * into;
    c.BeginGroup(1, scale, cx, top + icon / 2);
    if (into > 0.01f)
        kit::DropTarget(c, t, D2D1::RectF(ir.left - kRingPad, ir.top - kRingPad, ir.right + kRingPad, ir.bottom + kRingPad), iconR + kRingPad, into);
    if (const auto* folderApps = FolderApps(app.id))
        PaintFolder(c, t, *folderApps, ir);
    else
        PaintIcon(c, t, app.id, ir);
    PaintPickMark(c, t, app, index, ir);
    c.EndGroup();
    const bool allowTip = lifted_ < 0 && !menuOpen_ && !closing_ && !dragging_ && !loading_ && inlineEdit_ == InlineEdit::None &&
                          std::fabs(pageShown_ - float(page_)) <= 0.01f && OpenAmount(c.now) >= 1.f &&
                          (revealedMs_ <= openedMs_ || (c.now - revealedMs_) >= kOpenMs) && (gridRevealMs_ <= 0 || (c.now - gridRevealMs_) >= kCatRevealMs);
    const bool tileCanTip = allowTip && index >= 0 && hover_ == index && !app.name.empty();
    if (hideLabels_) {
        if (tileCanTip) {
            tipText_ = app.name;
            tipRect_ = D2D1::RectF(cell.left, ir.bottom + 4, cell.right, cell.bottom);
        }
        return;
    }
    const D2D1_RECT_F lr = D2D1::RectF(cell.left + 6, ir.bottom + kLabelGap, cell.right - 6, ir.bottom + kLabelGap + kLabelH);
    const bool showTip = tileCanTip && c.TextWidth(app.name, kLabel) > (lr.right - lr.left);
    if (showTip) {
        tipText_ = app.name;
        tipRect_ = lr;
        return;
    }
    c.Text(app.name, lr, kLabel, t.text, DWRITE_FONT_WEIGHT_NORMAL, 1);
}

void Launchpad::PaintIcon(Canvas& c, const Theme& t, const std::wstring& id, D2D1_RECT_F r)
{
    // Read at the tiles' size (the folder's small ones too, drawn smaller), so each is read once.
    const int px = int(std::lround(grid_.iconDip * c.scale));
    const std::wstring key = L"lp|" + id + L"|" + std::to_wstring(px);
    visibleIcons_.emplace_back(id, px);
    if (c.Cached(key))
        c.Image(key, IconImage{}, r);
    else if (IconImage image = catalog_.Icon(id, px); !image.Empty())
        c.Image(key, image, r);
    else
        kit::IconPlaceholder(c, t, r);
}

// A folder as on macOS: a plate of the glass's wash holding its first nine apps, three by three.
void Launchpad::PaintFolder(Canvas& c, const Theme& t, const std::vector<CatalogApp>& apps, D2D1_RECT_F r)
{
    const float s = r.right - r.left, pad = s * 0.13f, gap = s * 0.05f, mini = (s - 2 * pad - 2 * gap) / 3;
    kit::IconPlaceholder(c, t, r);
    for (size_t i = 0; i < apps.size() && i < 9; ++i) {
        const int col = int(i % 3), row = int(i / 3);
        const float x = r.left + pad + float(col) * (mini + gap), y = r.top + pad + float(row) * (mini + gap);
        PaintIcon(c, t, apps[i].id, D2D1::RectF(x, y, x + mini, y + mini));
    }
}

// While the icons are read: an arc turning once a second in the middle, shown only if it takes a moment.
void Launchpad::PaintSpinner(Canvas& c, const Theme& t, float shown)
{
    c.BeginGroup(shown, 1, w_ / 2, h_ / 2);
    kit::Activity(c, t, D2D1::Point2F(w_ / 2, h_ / 2), design::kControlActivityLarge, openedMs_);
    c.EndGroup();
}

void Launchpad::PaintDots(Canvas& c, const Theme& t)
{
    const int pages = Pages();
    if (pages <= 1)
        return;
    const int hovered = (hoverHit_ <= -2 && hoverHit_ > -2 - pages) ? (-2 - hoverHit_) : -1;
    const std::vector<D2D1_RECT_F> boxes = kit::PageDots(c, t, w_ / 2, h_ - kDotsFromBottom, pages, pageShown_, hovered);
    for (int p = 0; p < pages; ++p)
        hits_.push_back({boxes[size_t(p)], -2 - p});
}

void Launchpad::PaintDragEdgeArrows(Canvas& c, const Theme& t)
{
    const DragEdgeHint hint = ComputeDragEdgeHint(lifted_ >= 0, Arranging(), page_, Pages(), dragEdge_, c.now - dragEdgeMs_, kDragEdgeMs);
    if (dragEdge_ != 0)
        c.Continue();
    const float leftVis = states_.Hover(c, std::to_wstring(kEdgeLeftAnim), hint.showLeft);
    const float rightVis = states_.Hover(c, std::to_wstring(kEdgeRightAnim), hint.showRight);
    if (leftVis <= 0.001f && rightVis <= 0.001f)
        return;

    const float cy = grid_.gridTop + float(grid_.rows) * grid_.cellH * 0.5f;
    const float leftEdge = std::max(kDragEdgeMargin, grid_.gridLeft - 4.f);
    const float rightEdge = std::min(w_ - kDragEdgeMargin, grid_.gridLeft + float(grid_.cols) * grid_.cellW + 4.f);
    const float leftCx = std::max(26.f, leftEdge * 0.5f);
    const float rightCx = w_ - std::max(26.f, (w_ - rightEdge) * 0.5f);

    auto drawSide = [&](int dir, float vis, float cx) {
        if (vis <= 0.001f)
            return;
        constexpr float d = design::kControlIconButtonStandard, r = d / 2;
        const Icon icon = dir < 0 ? Icon::ChevronLeft : Icon::ChevronRight;
        const bool active = hint.activeEdge == dir;
        const float act = states_.Hover(c, dir < 0 ? L"edge-act-l" : L"edge-act-r", active);
        const D2D1_RECT_F disc = D2D1::RectF(cx - r, cy - r, cx + r, cy + r);
        c.BeginGroup(vis, 1.f + 0.06f * act, cx, cy);
        kit::IconButton(c, t, D2D1::Point2F(cx, cy), d, icon, kit::Style::Tinted, kit::State{act});
        if (act > 0.005f)
            kit::DropTarget(c, t, disc, r, act);
        if (active && hint.progress < 1.f)
            c.Continue();
        c.EndGroup();
    };
    drawSide(-1, leftVis, leftCx);
    drawSide(1, rightVis, rightCx);
}

} // namespace atrium
