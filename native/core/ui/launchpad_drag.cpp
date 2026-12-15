// Launchpad's arranging & folder management: cross-page drag, drag-to-merge folders, drag out of
// custom folders, inline folder rename, and remove/restore (shell/launchpad_order.h).
#include "ui/launchpad.h"

#include "clock.h"
#include "localization.h"
#include "log.h"
#include "shell/launchpad_categories.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace atrium {

namespace {

// Rest before neighbours slide aside: long enough that crossing a cell's rim on the way to its icon
// (to make or fill a folder) does not push that icon away first.
constexpr double kRestMs = 260;
constexpr float kGlideRate = 16; // the tiles' approach to their places, per second
constexpr float kLiftScale = 1.12f;
constexpr float kLabelH = design::kTypeFootnoteLine, kLabelGap = design::kSpaceS; // as launchpad.cpp's tiles
// Over an icon (its square, not its cell) a drop goes into it; once lit, the zone widens so the hand's
// tremor does not drop it again.
constexpr float kMergeZone = 0.6f, kMergeHold = 0.8f;

void EraseFolderApp(std::vector<LaunchpadFolder>& folders, std::vector<std::wstring>& order, std::wstring_view folderId, std::wstring_view appId)
{
    for (size_t fi = 0; fi < folders.size(); ++fi) {
        if (!SameLaunchpadId(folders[fi].id, folderId))
            continue;
        std::erase_if(folders[fi].apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); });
        if (folderId.starts_with(L'#')) // a built-in folder stays, whatever is left in it
            return;
        if (folders[fi].apps.size() == 1) {
            const std::wstring survivor = folders[fi].apps.front();
            auto at = std::ranges::find_if(order, [&](const std::wstring& id) { return SameLaunchpadId(id, folderId); });
            if (at != order.end())
                *at = survivor;
            else
                order.push_back(survivor);
            folders.erase(folders.begin() + ptrdiff_t(fi));
        } else if (folders[fi].apps.empty()) {
            std::erase_if(order, [&](const std::wstring& id) { return SameLaunchpadId(id, folderId); });
            folders.erase(folders.begin() + ptrdiff_t(fi));
        }
        return;
    }
}

void RemoveAppFromFolderList(std::vector<LaunchpadFolder>& folders, std::vector<std::wstring>& order, std::wstring_view appId)
{
    for (size_t fi = folders.size(); fi-- > 0;) {
        if (std::ranges::any_of(folders[fi].apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); })) {
            const std::wstring fid = folders[fi].id;
            EraseFolderApp(folders, order, fid, appId);
        }
    }
}

bool AppInFolderList(const std::vector<LaunchpadFolder>& folders, std::wstring_view appId)
{
    return std::ranges::any_of(
        folders, [&](const LaunchpadFolder& f) { return std::ranges::any_of(f.apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); }); });
}

void CommitMerge(std::vector<LaunchpadFolder>& folders, std::vector<std::wstring>& order, const std::wstring& newFolderId, const std::wstring& movedId,
                 const std::wstring& targetId, bool targetIsCustomFolder, std::wstring& openedFolderId)
{
    std::erase(order, movedId);
    for (LaunchpadFolder& f : folders) {
        if (f.id == targetId && targetIsCustomFolder) {
            if (std::ranges::find(f.apps, movedId) == f.apps.end())
                f.apps.push_back(movedId);
            openedFolderId = f.id;
            return;
        }
    }
    LaunchpadFolder created{newFolderId, Tr(L"New folder"), {targetId, movedId}};
    openedFolderId = created.id;
    folders.push_back(std::move(created));
    auto at = std::ranges::find(order, targetId);
    if (at != order.end())
        *at = openedFolderId;
    else
        order.push_back(openedFolderId);
}

} // namespace

void Launchpad::ApplyOrder()
{
    const auto& order = ActiveOrder();
    if (order.empty())
        return;
    std::unordered_map<std::wstring, size_t> rank;
    for (size_t i = 0; i < order.size(); ++i)
        rank.try_emplace(NormalizeLaunchpadId(order[i]), i);
    // Those the user placed, as placed; new ones after them, as they came.
    std::ranges::stable_sort(tiles_, {}, [&](const CatalogApp& a) {
        const auto it = rank.find(NormalizeLaunchpadId(a.id));
        return it == rank.end() ? order.size() : it->second;
    });
}

std::vector<int> Launchpad::DragOrder() const
{
    const auto* folder = dragInFolder_ ? FolderApps(dragFolderId_) : nullptr;
    const std::vector<CatalogApp>& source = folder ? *folder : tiles_;
    const bool sameList = dragInFolder_ == liftedFromFolder_;
    const int n = int(source.size());
    const int itemCount = std::max(0, n - (sameList && lifted_ >= 0 && lifted_ < n ? 1 : 0));
    std::vector<int> out;
    out.reserve(size_t(itemCount) + 1);
    for (int i = 0; i < n; ++i)
        if (!sameList || i != lifted_)
            out.push_back(i);
    const int hole = std::clamp(dragInsert_, 0, int(out.size()));
    out.insert(out.begin() + hole, -1);
    return out;
}

void Launchpad::Lift()
{
    const auto& source = Shown();
    if (!down_ || dragging_ || pressed_ < 0 || !Arranging() || pressed_ >= int(source.size()))
        return;
    lifted_ = pressed_;
    liftedFromFolder_ = dragInFolder_ = IsArrangeableFolder(openFolder_);
    dragFolderId_ = openFolder_;
    liftedApp_ = source[size_t(lifted_)];
    liftedId_ = liftedApp_.id;
    dragInsert_ = lifted_;
    dragPendingSlot_ = mergeTarget_ = -1;
    dragEdge_ = 0;
    catDragHover_ = -1;
    pressed_ = hover_ = -1;
    hoverHit_ = kGlass;
    POINT p{};
    GetCursorPos(&p);
    p = surface_.ScreenToContent(p);
    liftAt_ = D2D1::Point2F(float(p.x) / surface_.Scale(), float(p.y) / surface_.Scale());
    SetTimer(surface_.Hwnd(), kDragTimer, 50, nullptr);
    surface_.Invalidate();
}

void Launchpad::MoveLifted(POINT pt)
{
    const float s = surface_.Scale();
    liftAt_ = D2D1::Point2F(float(pt.x) / s, float(pt.y) / s);
    UpdateDragTarget();
    surface_.Invalidate();
}

bool Launchpad::UpdateCategoryDragHover()
{
    catDragHover_ = -1;
    if (liftedId_.starts_with(L'#') || !query_.empty() || !openFolder_.empty())
        return false;
    const auto it = std::ranges::find_if(catDragPills_, [&](const CatPillHit& pill) {
        const bool inside = liftAt_.x >= pill.rect.left && liftAt_.x < pill.rect.right && liftAt_.y >= pill.rect.top && liftAt_.y < pill.rect.bottom;
        return inside && pill.catIndex >= 0 && pill.catIndex < int(layout_.categories.size()) &&
               layout_.categories[size_t(pill.catIndex)].id != activeCategory_;
    });
    if (it == catDragPills_.end())
        return false;
    catDragHover_ = it->catIndex;
    mergeTarget_ = -1;
    dragPendingSlot_ = -1;
    dragEdge_ = 0;
    return true;
}

void Launchpad::UpdateDragEdge(double now)
{
    const bool inCatBar = query_.empty() && openFolder_.empty() && liftAt_.y >= catBarRect_.top && liftAt_.y < catBarRect_.bottom;
    const float leftEdge = std::max(kDragEdgeMargin, grid_.gridLeft - 4.f);
    const float rightEdge = std::min(w_ - kDragEdgeMargin, grid_.gridLeft + float(grid_.cols) * grid_.cellW + 4.f);
    int edge = inCatBar ? 0 : (liftAt_.x < leftEdge ? -1 : liftAt_.x > rightEdge ? 1 : 0);
    if ((edge < 0 && page_ <= 0) || (edge > 0 && page_ + 1 >= Pages()))
        edge = 0;
    if (edge != dragEdge_) {
        dragEdge_ = edge;
        dragEdgeMs_ = now;
    }
}

void Launchpad::UpdateDragTarget()
{
    const double now = ClockMs();
    if (dragInFolder_) {
        const float gridRight = grid_.gridLeft + float(grid_.cols) * grid_.cellW;
        const float gridBottom = grid_.gridTop + float(grid_.rows) * grid_.cellH;
        const bool out = liftAt_.x < grid_.gridLeft - 24 || liftAt_.x > gridRight + 24 || liftAt_.y < grid_.gridTop - 24 || liftAt_.y > gridBottom + 24;
        if (out) {
            dragInFolder_ = false;
            openFolder_.clear();
            auto it = std::ranges::find(tiles_, dragFolderId_, &CatalogApp::id);
            const int idx = it != tiles_.end() ? int(it - tiles_.begin()) : int(tiles_.size()) - 1;
            page_ = std::clamp(idx / std::max(1, grid_.perPage), 0, std::max(0, Pages() - 1));
            pageShown_ = float(page_);
            pageSpeed_ = 0;
            dragInsert_ = int(tiles_.size());
            dragPendingSlot_ = mergeTarget_ = -1;
            dragEdge_ = 0;
        }
    }
    if (UpdateCategoryDragHover())
        return;
    const std::vector<int> order = DragOrder();
    const int itemCount = std::max(0, int(order.size()) - 1);
    const int col = std::clamp(int(std::floor((liftAt_.x - grid_.gridLeft) / grid_.cellW)), 0, grid_.cols - 1);
    const int row = std::clamp(int(std::floor((liftAt_.y - grid_.gridTop) / grid_.cellH)), 0, grid_.rows - 1);
    const int slot = page_ * grid_.perPage + row * grid_.cols + col;
    const float cx = grid_.gridLeft + float(col) * grid_.cellW + grid_.cellW * 0.5f;
    const float cy = grid_.gridTop + float(row) * grid_.cellH + grid_.cellH * 0.5f;
    const float iconY = cy - (hideLabels_ ? 0.f : (kLabelGap + kLabelH) / 2); // the icon sits above its name
    const int occupant = slot >= 0 && slot < int(order.size()) ? order[size_t(slot)] : -1;
    const float zone = grid_.iconDip * (occupant >= 0 && occupant == mergeTarget_ ? kMergeHold : kMergeZone);
    const bool overIcon = std::fabs(liftAt_.x - cx) < zone && std::fabs(liftAt_.y - iconY) < zone;
    const bool carriesFolder = FolderApps(liftedId_) != nullptr;
    const bool selfFolder = liftedFromFolder_ && !dragInFolder_ && occupant >= 0 && tiles_[size_t(occupant)].id == dragFolderId_;
    const bool canMerge = !dragInFolder_ && !carriesFolder && overIcon && occupant >= 0 && !selfFolder;
    mergeTarget_ = canMerge ? occupant : -1;
    if (canMerge) {
        dragPendingSlot_ = -1;
    } else {
        const int target = std::min(std::max(0, slot), itemCount);
        if (target == dragInsert_) {
            dragPendingSlot_ = -1;
        } else if (target != dragPendingSlot_) {
            dragPendingSlot_ = target;
            dragPendingMs_ = now;
        }
    }
    UpdateDragEdge(now);
}

void Launchpad::DragTick()
{
    if (lifted_ < 0)
        return;
    const double now = ClockMs();
    bool changed = false;
    if (dragPendingSlot_ >= 0 && now - dragPendingMs_ >= kRestMs) {
        dragInsert_ = dragPendingSlot_;
        dragPendingSlot_ = -1;
        changed = true;
    }
    if (dragEdge_ != 0) {
        if (now - dragEdgeMs_ >= kDragEdgeMs) {
            dragEdgeMs_ = now;
            const int next = std::clamp(page_ + dragEdge_, 0, Pages() - 1);
            if (next != page_) {
                SetPage(next);
                UpdateDragTarget();
            }
        }
        changed = true;
    }
    if (changed)
        surface_.Invalidate();
}

void Launchpad::DropIntoCategory(int catTarget, const std::wstring& movedId)
{
    if (catTarget < 0 || catTarget >= int(layout_.categories.size()))
        return;
    std::vector<std::wstring> movedIds;
    if (IsCustomFolder(movedId)) {
        if (const auto* folderApps = FolderApps(movedId))
            for (const CatalogApp& a : *folderApps)
                if (!a.id.empty() && !a.id.starts_with(L'#'))
                    movedIds.push_back(a.id);
    } else {
        movedIds.push_back(movedId);
    }
    const std::wstring targetCatId = layout_.categories[size_t(catTarget)].id;
    auto sameId = [](const std::wstring& target) { return [&](const std::wstring& s) { return SameLaunchpadId(s, target); }; };
    {
        LaunchpadCategory& dst = layout_.categories[size_t(catTarget)];
        for (const std::wstring& id : movedIds) {
            std::erase_if(dst.excluded, sameId(id));
            if (std::ranges::none_of(dst.pinned, sameId(id)))
                dst.pinned.push_back(id);
            if (std::ranges::none_of(dst.order, sameId(id)) && !AppInFolderList(dst.folders, id))
                dst.order.push_back(id);
        }
    }
    if (LaunchpadCategory* src = ActiveCategoryMutable(); src && src->id != targetCatId) {
        if (IsCustomFolder(movedId)) {
            std::erase_if(src->folders, [&](const LaunchpadFolder& f) { return f.id == movedId; });
            std::erase_if(src->order, sameId(movedId));
        }
        for (const std::wstring& id : movedIds) {
            std::erase_if(src->pinned, sameId(id));
            if (!IsCustomFolder(movedId))
                RemoveAppFromFolderList(src->folders, src->order, id);
            std::erase_if(src->order, sameId(id));
            if (!src->preset.empty()) {
                const auto it = std::ranges::find_if(apps_, [&](const CatalogApp& app) { return SameLaunchpadId(app.id, id); });
                if (it != apps_.end() && ClassifyLaunchpadPreset(*it, StartFolderFor(id)) == src->preset && std::ranges::none_of(src->excluded, sameId(id)))
                    src->excluded.push_back(id);
            }
        }
    }
    SaveLayout(true); // Clamp() replaces layout_.categories, so keep only targetCatId across this boundary.
    Split();
    if (!openFolder_.empty() && (!FolderApps(openFolder_) || FolderApps(openFolder_)->empty()))
        openFolder_.clear();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    pageSpeed_ = 0;
    Log(L"launchpad: moved %s into category %s", movedId.c_str(), targetCatId.c_str());
}

void Launchpad::MergeDroppedTile(int mergeIdx, bool fromFolder, const std::wstring& folderId, const std::wstring& movedId)
{
    const std::wstring targetId = tiles_[size_t(mergeIdx)].id;
    if (fromFolder && targetId == folderId)
        return;
    const bool targetIsFolder = IsArrangeableFolder(targetId);
    if (IsBuiltInFolder(targetId))
        BuiltInFolderEntry(targetId);
    if (fromFolder && IsBuiltInFolder(folderId))
        BuiltInFolderEntry(folderId);
    std::vector<std::wstring>& activeOrder = ActiveOrder();
    std::vector<LaunchpadFolder>& activeFolders = ActiveFolders();
    if (activeOrder.empty())
        for (const CatalogApp& a : tiles_)
            activeOrder.push_back(a.id);
    if (fromFolder)
        EraseFolderApp(activeFolders, activeOrder, folderId, movedId);
    std::wstring createdOrTarget;
    CommitMerge(activeFolders, activeOrder, layout_.NewFolderId(), movedId, targetId, targetIsFolder, createdOrTarget);
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    if (!targetIsFolder && !createdOrTarget.empty()) {
        ShowFolder(createdOrTarget);
        StartFolderNaming();
        nameDraft_.clear();
    }
    Log(L"launchpad: merged %s into %s", movedId.c_str(), createdOrTarget.c_str());
}

LaunchpadFolder& Launchpad::BuiltInFolderEntry(const std::wstring& id)
{
    std::vector<LaunchpadFolder>& folders = ActiveFolders();
    for (LaunchpadFolder& f : folders)
        if (f.id == id)
            return f;
    LaunchpadFolder entry{id, L"", {}};
    if (const auto* shown = FolderApps(id))
        for (const CatalogApp& a : *shown)
            entry.apps.push_back(a.id);
    folders.push_back(std::move(entry));
    return folders.back();
}

void Launchpad::DropIntoActiveFolder(const std::vector<int>& order, const std::wstring& folderId, const std::wstring& movedId, D2D1_POINT_2F dropAt)
{
    if (IsBuiltInFolder(folderId))
        BuiltInFolderEntry(folderId);
    for (LaunchpadFolder& f : ActiveFolders()) {
        if (f.id != folderId)
            continue;
        const auto* cur = FolderApps(folderId);
        if (!cur)
            break;
        std::vector<std::wstring> next;
        next.reserve(order.size());
        for (int idx : order)
            next.push_back(idx < 0 ? movedId : (*cur)[size_t(idx)].id);
        f.apps = std::move(next);
        break;
    }
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    tilePos_[movedId] = dropAt;
}

void Launchpad::DropIntoRootOrder(const std::vector<int>& order, bool fromFolder, const std::wstring& folderId, const std::wstring& movedId,
                                  D2D1_POINT_2F dropAt)
{
    std::wstring survivorId;
    if (fromFolder && IsBuiltInFolder(folderId))
        BuiltInFolderEntry(folderId);
    if (fromFolder && IsCustomFolder(folderId)) {
        for (const LaunchpadFolder& f : ActiveFolders())
            if (f.id == folderId && f.apps.size() == 2)
                survivorId = f.apps[0] == movedId ? f.apps[1] : f.apps[0];
    }
    std::vector<std::wstring> nextOrder;
    nextOrder.reserve(order.size());
    for (int idx : order) {
        std::wstring itemId = idx < 0 ? movedId : tiles_[size_t(idx)].id;
        if (fromFolder && !survivorId.empty() && itemId == folderId)
            itemId = survivorId;
        nextOrder.push_back(std::move(itemId));
    }
    if (fromFolder)
        EraseFolderApp(ActiveFolders(), ActiveOrder(), folderId, movedId);
    ActiveOrder() = std::move(nextOrder);
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    tilePos_[movedId] = dropAt;
    Log(L"launchpad: arranged (%zu root tiles)", ActiveOrder().size());
}

void Launchpad::CancelDrag()
{
    KillTimer(surface_.Hwnd(), kDragTimer);
    if (lifted_ >= 0) {
        lifted_ = -1;
        liftedFromFolder_ = dragInFolder_ = false;
        dragFolderId_.clear();
        liftedId_.clear();
        liftedApp_ = {};
        mergeTarget_ = dragPendingSlot_ = -1;
        dragEdge_ = 0;
        catDragHover_ = -1;
    }
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    if (stale_ && !closing_) {
        stale_ = false;
        Refresh();
    } else {
        surface_.Invalidate();
    }
}

void Launchpad::DropLifted()
{
    KillTimer(surface_.Hwnd(), kDragTimer);
    if (lifted_ < 0)
        return;
    const std::vector<int> order = DragOrder();
    const int mergeIdx = mergeTarget_;
    const int catTarget = catDragHover_;
    const bool inFolder = dragInFolder_, fromFolder = liftedFromFolder_;
    const std::wstring movedId = liftedId_, folderId = dragFolderId_;
    const D2D1_POINT_2F dropAt{liftAt_.x - grid_.cellW / 2 + float(page_) * w_, liftAt_.y - grid_.cellH / 2};
    lifted_ = -1;
    liftedFromFolder_ = dragInFolder_ = false;
    mergeTarget_ = dragPendingSlot_ = -1;
    dragEdge_ = 0;
    catDragHover_ = -1;

    if (catTarget >= 0 && catTarget < int(layout_.categories.size()) && !movedId.starts_with(L'#'))
        DropIntoCategory(catTarget, movedId);
    else if (mergeIdx >= 0 && mergeIdx < int(tiles_.size()))
        MergeDroppedTile(mergeIdx, fromFolder, folderId, movedId);
    else if (inFolder)
        DropIntoActiveFolder(order, folderId, movedId, dropAt);
    else
        DropIntoRootOrder(order, fromFolder, folderId, movedId, dropAt);
    if (stale_) {
        stale_ = false;
        Refresh();
    } else {
        UpdatePageTargets(true);
        surface_.Invalidate();
    }
}

void Launchpad::HideApp(const CatalogApp& app)
{
    const std::wstring appId = app.id;
    const std::wstring appName = app.name;
    if (Hidden(appId))
        return;
    const auto customIt = std::ranges::find_if(layout_.customApps, [&](const LaunchpadCustomApp& c) { return SameLaunchpadId(c.path, appId); });
    const bool isCustom = customIt != layout_.customApps.end();
    if (layout_.order.empty() && activeCategory_ == kAllCategoryId && !isCustom)
        for (const CatalogApp& t : tiles_)
            layout_.order.push_back(t.id);
    const auto sameId = [&](const std::wstring& id) { return SameLaunchpadId(id, appId); };
    RemoveAppFromFolderList(layout_.folders, layout_.order, appId);
    std::erase_if(layout_.order, sameId);
    for (LaunchpadCategory& cat : layout_.categories) {
        RemoveAppFromFolderList(cat.folders, cat.order, appId);
        std::erase_if(cat.order, sameId);
        std::erase_if(cat.pinned, sameId);
        std::erase_if(cat.excluded, sameId);
    }
    const bool catalogMatch =
        std::ranges::any_of(catalog_.Apps(), [&](const CatalogApp& a) { return AppCatalog::IsLaunchable(a) && SameLaunchpadId(a.id, appId); });
    if (isCustom)
        layout_.customApps.erase(customIt);
    if (!isCustom || catalogMatch)
        layout_.hidden.push_back(appId);
    if (isCustom)
        apps_ = LaunchableApps();
    SaveLayout(false);
    Split();
    if (!openFolder_.empty() && (!FolderApps(openFolder_) || FolderApps(openFolder_)->empty()))
        openFolder_.clear();
    if (!query_.empty())
        Filter();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    UpdatePageTargets(true);
    surface_.Invalidate();
    Log(L"launchpad: %s removed", appName.c_str());
}

void Launchpad::RestoreApp(std::wstring id)
{
    std::erase_if(layout_.hidden, [&](const std::wstring& hiddenId) { return SameLaunchpadId(hiddenId, id); });
    SaveLayout(false);
    Split();
    if (!query_.empty())
        Filter();
    UpdatePageTargets(true);
    surface_.Invalidate();
    Log(L"launchpad: restored %s", id.c_str());
}

void Launchpad::RestoreAllHidden()
{
    if (layout_.hidden.empty())
        return;
    layout_.hidden.clear();
    SaveLayout(false);
    Split();
    if (!query_.empty())
        Filter();
    UpdatePageTargets(true);
    surface_.Invalidate();
    Log(L"launchpad: restored all removed apps");
}

void Launchpad::RemoveAppFromFolder(const std::wstring& folderId, std::wstring appId)
{
    if (!IsCustomFolder(folderId))
        return;
    std::vector<std::wstring>& activeOrder = ActiveOrder();
    if (activeOrder.empty())
        for (const CatalogApp& t : tiles_)
            activeOrder.push_back(t.id);
    EraseFolderApp(ActiveFolders(), activeOrder, folderId, appId);
    const bool folderEmpty = std::ranges::none_of(ActiveFolders(), [&](const LaunchpadFolder& f) { return f.id == folderId && !f.apps.empty(); });
    auto at = std::ranges::find(activeOrder, folderId);
    if (at != activeOrder.end())
        activeOrder.insert(at + 1, std::move(appId));
    else if (std::ranges::find(activeOrder, appId) == activeOrder.end())
        activeOrder.push_back(std::move(appId));
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    if (folderEmpty)
        openFolder_.clear();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    UpdatePageTargets(true);
    surface_.Invalidate();
}

void Launchpad::UngroupFolder(const std::wstring& folderId)
{
    if (!IsCustomFolder(folderId))
        return;
    std::vector<std::wstring>& activeOrder = ActiveOrder();
    std::vector<LaunchpadFolder>& activeFolders = ActiveFolders();
    if (activeOrder.empty())
        for (const CatalogApp& t : tiles_)
            activeOrder.push_back(t.id);
    std::vector<std::wstring> freed;
    for (size_t i = 0; i < activeFolders.size(); ++i) {
        if (activeFolders[i].id != folderId)
            continue;
        freed = std::move(activeFolders[i].apps);
        activeFolders.erase(activeFolders.begin() + ptrdiff_t(i));
        break;
    }
    auto at = std::ranges::find(activeOrder, folderId);
    if (at != activeOrder.end()) {
        at = activeOrder.erase(at);
        activeOrder.insert(at, freed.begin(), freed.end());
    } else {
        activeOrder.insert(activeOrder.end(), freed.begin(), freed.end());
    }
    Log(L"launchpad: folder %s ungrouped", folderId.c_str());
    if (openFolder_ == folderId) {
        openFolder_.clear();
        if (inlineEdit_ == InlineEdit::Folder)
            inlineEdit_ = InlineEdit::None;
    }
    SaveLayout(activeCategory_ != kAllCategoryId);
    Split();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    UpdatePageTargets(true);
    surface_.Invalidate();
}

void Launchpad::StartFolderNaming()
{
    if (!IsCustomFolder(openFolder_) || !query_.empty())
        return;
    inlineEdit_ = InlineEdit::Folder;
    editCatId_.clear();
    searchFocused_ = false;
    nameDraft_ = FolderTitle(openFolder_);
    composition_.clear();
    if (const UINT blink = GetCaretBlinkTime(); blink != INFINITE)
        SetTimer(surface_.Hwnd(), kCaretTimer, std::max(1u, blink), nullptr);
    PlaceIme();
    surface_.Invalidate();
}

void Launchpad::FinishFolderNaming(bool commit) { FinishInlineEdit(commit); }

// The tile's place on the sheet glides to its cell's; drawn where it is now on this page.
D2D1_RECT_F Launchpad::Glide(const std::wstring& id, D2D1_RECT_F cell, int page, float dx)
{
    const D2D1_POINT_2F goal = D2D1::Point2F(cell.left + float(page) * w_, cell.top);
    auto [it, added] = tilePos_.try_emplace(id, goal);
    D2D1_POINT_2F& p = it->second;
    if (!added && (std::abs(p.x - goal.x) > 0.3f || std::abs(p.y - goal.y) > 0.3f)) {
        p.x = motion::Approach(p.x, goal.x, glideMs_, kGlideRate);
        p.y = motion::Approach(p.y, goal.y, glideMs_, kGlideRate);
        gliding_ = true;
    } else {
        p = goal;
    }
    const float x = p.x - float(page) * w_ + dx;
    return D2D1::RectF(x, p.y, x + (cell.right - cell.left), p.y + (cell.bottom - cell.top));
}

void Launchpad::PaintLifted(Canvas& c, const Theme& t)
{
    if (lifted_ < 0 || !Arranging())
        return;
    const float w = grid_.cellW, h = grid_.cellH;
    const D2D1_RECT_F cell = D2D1::RectF(liftAt_.x - w / 2, liftAt_.y - h / 2, liftAt_.x + w / 2, liftAt_.y + h / 2);
    c.BeginGroup(0.92f, kLiftScale, liftAt_.x, liftAt_.y);
    PaintTile(c, t, liftedApp_, -1, cell);
    c.EndGroup();
    tilePos_.erase(liftedId_);
}

} // namespace atrium
