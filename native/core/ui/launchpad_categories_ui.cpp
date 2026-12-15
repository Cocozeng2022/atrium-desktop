// Launchpad's category pill bar, inline category creation/renaming, and category membership actions.
#include "ui/launchpad.h"
#include "design_tokens.h"

#include "clock.h"
#include "localization.h"
#include "log.h"
#include "shell/launchpad_categories.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace atrium {

namespace {

constexpr float kBarSidePad = design::kSpaceXl;
constexpr float kSearchTop = design::kSpaceXxl;
constexpr float kSearchH = design::kControlFieldHeight;
constexpr float kPillH = design::kControlChipHeight;
constexpr float kPillGap = design::kSpaceS;
constexpr float kAddSize = design::kControlIconButtonStandard;
constexpr double kOpenMs = 300.0;
constexpr double kCatRevealMs = 200.0;
constexpr float kLabel = design::kTypeFootnote, kLabelH = design::kTypeFootnoteLine, kLabelGap = design::kSpaceS; // as launchpad.cpp's tiles

void EraseAppFromCategoryFolders(LaunchpadCategory& cat, std::wstring_view appId)
{
    for (size_t fi = cat.folders.size(); fi-- > 0;) {
        auto& apps = cat.folders[fi].apps;
        if (std::ranges::none_of(apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); }))
            continue;
        std::erase_if(apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); });
        const std::wstring fid = cat.folders[fi].id;
        if (apps.size() == 1) {
            const std::wstring survivor = apps.front();
            auto at = std::ranges::find_if(cat.order, [&](const std::wstring& id) { return SameLaunchpadId(id, fid); });
            if (at != cat.order.end())
                *at = survivor;
            else
                cat.order.push_back(survivor);
            cat.folders.erase(cat.folders.begin() + ptrdiff_t(fi));
        } else if (apps.empty()) {
            std::erase_if(cat.order, [&](const std::wstring& id) { return SameLaunchpadId(id, fid); });
            cat.folders.erase(cat.folders.begin() + ptrdiff_t(fi));
        }
    }
}

} // namespace

void Launchpad::BuildStartFolderMap()
{
    appStartFolder_.clear();
    for (const CatalogFolder& folder : catalog_.StartFolders())
        for (const CatalogApp& app : folder.apps)
            appStartFolder_.try_emplace(NormalizeLaunchpadId(app.id), folder.name);
}

std::wstring_view Launchpad::StartFolderFor(const std::wstring& id) const
{
    const auto it = appStartFolder_.find(NormalizeLaunchpadId(id));
    return it != appStartFolder_.end() ? std::wstring_view(it->second) : std::wstring_view{};
}

const LaunchpadCategory* Launchpad::ActiveCategory() const
{
    if (activeCategory_ == kAllCategoryId)
        return nullptr;
    for (const LaunchpadCategory& c : layout_.categories)
        if (c.id == activeCategory_)
            return &c;
    return nullptr;
}

LaunchpadCategory* Launchpad::ActiveCategoryMutable()
{
    if (activeCategory_ == kAllCategoryId)
        return nullptr;
    for (LaunchpadCategory& c : layout_.categories)
        if (c.id == activeCategory_)
            return &c;
    return nullptr;
}

std::vector<std::wstring>& Launchpad::ActiveOrder()
{
    if (LaunchpadCategory* cat = ActiveCategoryMutable())
        return cat->order;
    return layout_.order;
}

std::vector<LaunchpadFolder>& Launchpad::ActiveFolders()
{
    if (LaunchpadCategory* cat = ActiveCategoryMutable())
        return cat->folders;
    return layout_.folders;
}

void Launchpad::SaveLayout(bool categoryMutation)
{
    if (categoryMutation)
        layout_.categoriesInitialized = true;
    layout_.Clamp();
    if (layout_.categoriesInitialized) {
        SaveLaunchpadLayout(layout_);
        return;
    }
    LaunchpadLayout rootOnly = layout_;
    rootOnly.categories.clear();
    SaveLaunchpadLayout(rootOnly);
}

std::wstring Launchpad::CategoryTitle(const LaunchpadCategory& cat) const
{
    return !cat.name.empty() ? cat.name : Tr(PresetCategoryTitleKey(cat.preset), L"launchpad");
}

int Launchpad::EditCategoryHitId() const
{
    if (inlineEdit_ != InlineEdit::RenameCategory)
        return kGlass;
    for (size_t i = 0; i < layout_.categories.size(); ++i)
        if (layout_.categories[i].id == editCatId_)
            return kCatBase - (1 + int(i));
    return kGlass;
}

void Launchpad::ShowCategory(const std::wstring& id)
{
    if (id == activeCategory_ && openFolder_.empty())
        return;
    if (inlineEdit_ != InlineEdit::None)
        FinishInlineEdit(false);
    openFolder_.clear();
    activeCategory_ = id;
    tilePos_.clear();
    Split();
    page_ = 0;
    pageShown_ = 0.f;
    pageSpeed_ = 0.f;
    sel_ = hover_ = pressed_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    states_.Clear();
    ensureCatVisible_ = true;
    gridRevealMs_ = ClockMs();
    UpdatePageTargets(true);
    surface_.Invalidate();
}

bool Launchpad::ScrollCategories(int delta)
{
    if (!query_.empty() || !openFolder_.empty() || catMaxScroll_ <= 0.f)
        return false;
    catScrollX_ = std::clamp(catScrollX_ - float(delta) * 0.4f, 0.f, catMaxScroll_);
    surface_.Invalidate();
    return true;
}

void Launchpad::PaintOneCategoryPill(Canvas& c, const Theme& t, D2D1_RECT_F pill, D2D1_RECT_F barClip, const std::wstring& label, int hitId, int catIndex,
                                     bool active, bool editing, float shown)
{
    const D2D1_RECT_F vis = D2D1::RectF(std::max(pill.left, barClip.left), pill.top, std::min(pill.right, barClip.right), pill.bottom);
    if (vis.right > vis.left) {
        hits_.push_back({vis, hitId});
        if (catIndex >= 0)
            catDragPills_.push_back({vis, catIndex});
    }
    if (editing) {
        catEditRect_ = pill;
        const UINT blink = GetCaretBlinkTime();
        const bool caretOn = shown >= 1.f && (blink == INFINITE || (ULONGLONG(c.now) / std::max(1u, blink)) % 2 == 0);
        const kit::FieldParts parts = kit::Field(c, t, pill, {nameDraft_, composition_, Tr(L"Category name"), true, caretOn, false, true}, false, {});
        caretX_ = parts.caretX;
        return;
    }
    const bool dragTarget = catIndex >= 0 && lifted_ >= 0 && Arranging() && catDragHover_ == catIndex;
    kit::State s = states_.Of(c, std::to_wstring(hitId), hoverHit_ == hitId && lifted_ < 0, pressed_ == hitId);
    s.selected = active;
    const float dt = catIndex >= 0 ? states_.Hover(c, std::to_wstring(hitId - 1000), dragTarget) : 0.f;
    if (dt > 0.001f)
        c.BeginGroup(1.f, 1.f + 0.05f * dt, (pill.left + pill.right) * 0.5f, (pill.top + pill.bottom) * 0.5f);
    kit::Chip(c, t, pill, label, std::nullopt, s);
    if (dt > 0.001f) {
        kit::DropTarget(c, t, pill, kPillH / 2, dt);
        c.EndGroup();
    }
}

void Launchpad::PaintNewCategoryPill(Canvas& c, const Theme& t, D2D1_RECT_F editRect, D2D1_RECT_F barClip, float shown)
{
    catEditRect_ = editRect;
    const D2D1_RECT_F vis = D2D1::RectF(std::max(editRect.left, barClip.left), editRect.top, std::min(editRect.right, barClip.right), editRect.bottom);
    if (vis.right > vis.left)
        hits_.push_back({vis, kCatEditBox});
    const UINT blink = GetCaretBlinkTime();
    const bool caretOn = shown >= 1.f && (blink == INFINITE || (ULONGLONG(c.now) / std::max(1u, blink)) % 2 == 0);
    const kit::FieldParts parts = kit::Field(c, t, editRect, {nameDraft_, composition_, Tr(L"New category"), true, caretOn, false, true}, false, {});
    caretX_ = parts.caretX;
}

void Launchpad::PaintAddCategoryButton(Canvas& c, const Theme& t, D2D1_RECT_F addRect, D2D1_RECT_F barClip)
{
    const D2D1_RECT_F visAdd = D2D1::RectF(std::max(addRect.left, barClip.left), addRect.top, std::min(addRect.right, barClip.right), addRect.bottom);
    if (visAdd.right > visAdd.left)
        hits_.push_back({visAdd, kCatAdd});
    const kit::State s = states_.Of(c, std::to_wstring(kCatAdd), hoverHit_ == kCatAdd && lifted_ < 0, pressed_ == kCatAdd);
    kit::IconButton(c, t, D2D1::Point2F((addRect.left + addRect.right) / 2, (addRect.top + addRect.bottom) / 2), design::kControlIconButtonStandard, Icon::Plus,
                    kit::Style::Plain, s);
}

void Launchpad::PaintCategoryBar(Canvas& c, const Theme& t, float shown)
{
    const float yTop = kSearchTop + kSearchH + 12.f;
    const float barLeft = kBarSidePad;
    const float barRight = w_ - kBarSidePad;
    const float availW = std::max(1.f, barRight - barLeft);
    catBarRect_ = D2D1::RectF(barLeft, yTop, barRight, yTop + kPillH);

    struct PillSpec {
        std::wstring label;
        float width = design::kControlChipHeight;
        int hitId = kGlass;
        int catIndex = -1;
        bool active = false;
        bool editing = false;
    };
    std::vector<PillSpec> pills;
    pills.reserve(1 + layout_.categories.size());

    auto measureEditW = [&](const wchar_t* placeholder) {
        const std::wstring text = nameDraft_.empty() && composition_.empty() ? std::wstring(placeholder) : nameDraft_ + composition_;
        return std::clamp(std::max(96.f, c.TextWidth(text, design::kTypeBody, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 28.f), 96.f, 200.f);
    };

    const bool allActive = activeCategory_ == kAllCategoryId;
    const std::wstring allLabel = Tr(L"All", L"launchpad");
    const float allW = std::max(design::kControlChipHeight, kit::ChipWidth(c, allLabel, std::nullopt));
    pills.push_back({allLabel, allW, kCatBase, -1, allActive, false});

    for (size_t i = 0; i < layout_.categories.size(); ++i) {
        const LaunchpadCategory& cat = layout_.categories[i];
        const bool active = activeCategory_ == cat.id;
        const bool editing = inlineEdit_ == InlineEdit::RenameCategory && editCatId_ == cat.id;
        const std::wstring label = CategoryTitle(cat);
        const float width = editing ? measureEditW(Tr(L"Category name")) : std::max(design::kControlChipHeight, kit::ChipWidth(c, label, std::nullopt));
        pills.push_back({label, width, kCatBase - (1 + int(i)), int(i), active, editing});
    }

    const bool addingNew = inlineEdit_ == InlineEdit::NewCategory;
    const float newPillW = addingNew ? measureEditW(Tr(L"New category")) : 0.f;

    float totalW = 0.f;
    float focusX0 = 0.f, focusX1 = 0.f;
    bool hasFocus = false;
    for (const PillSpec& p : pills) {
        if (p.editing || (!hasFocus && p.active)) {
            focusX0 = totalW;
            focusX1 = totalW + p.width;
            hasFocus = p.editing || p.active;
        }
        totalW += p.width + kPillGap;
    }
    if (addingNew) {
        focusX0 = totalW;
        focusX1 = totalW + newPillW;
        hasFocus = true;
        totalW += newPillW + kPillGap;
    }
    totalW += kAddSize;

    catMaxScroll_ = std::max(0.f, totalW - availW);
    catScrollX_ = std::clamp(catScrollX_, 0.f, catMaxScroll_);
    if (ensureCatVisible_) {
        if (hasFocus)
            catScrollX_ = std::clamp(catScrollX_ > focusX0 ? focusX0 : focusX1 > catScrollX_ + availW ? focusX1 - availW : catScrollX_, 0.f, catMaxScroll_);
        ensureCatVisible_ = false;
    }

    float x = totalW <= availW ? barLeft + (availW - totalW) * 0.5f : barLeft - catScrollX_;
    c.Clip(catBarRect_);
    for (const PillSpec& p : pills) {
        const D2D1_RECT_F pill = D2D1::RectF(x, yTop, x + p.width, yTop + kPillH);
        PaintOneCategoryPill(c, t, pill, catBarRect_, p.label, p.hitId, p.catIndex, p.active, p.editing, shown);
        x += p.width + kPillGap;
    }
    if (addingNew) {
        PaintNewCategoryPill(c, t, D2D1::RectF(x, yTop, x + newPillW, yTop + kPillH), catBarRect_, shown);
        x += newPillW + kPillGap;
    }
    PaintAddCategoryButton(c, t, D2D1::RectF(x, yTop, x + kAddSize, yTop + kPillH), catBarRect_);
    c.Unclip();
}

void Launchpad::OpenCategoryMenu(int catIndex, POINT screen)
{
    if (!menu)
        return;
    menuOpen_ = true;
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    surface_.Invalidate();

    if (catIndex < 0) {
        std::vector<MenuEntry> entries = {{Tr(L"Add app…"), 3}, {}, {Tr(L"New category"), 1}, {Tr(L"Reset default categories"), 2}};
        menu->Open(
            std::move(entries), screen, MenuPlace::Below,
            [this](int cmd) {
                if (cmd == 1)
                    StartCategoryEdit(InlineEdit::NewCategory, {});
                else if (cmd == 2)
                    ResetDefaultCategories();
                else if (cmd == 3) {
                    ShowCategory(kAllCategoryId);
                    PostAddCustomAppDialog();
                }
            },
            [this] { RestoreFocusAfterMenu(); });
        return;
    }
    if (catIndex >= int(layout_.categories.size())) {
        menuOpen_ = false;
        return;
    }
    const std::wstring catId = layout_.categories[size_t(catIndex)].id;
    std::vector<MenuEntry> entries = {
        {Tr(L"Rename"), 1},
        {Tr(L"Move left"), 2, false, catIndex <= 0},
        {Tr(L"Move right"), 3, false, catIndex + 1 >= int(layout_.categories.size())},
        {},
        {Tr(L"Delete category"), 4},
        {},
        {Tr(L"Reset default categories"), 5},
    };
    menu->Open(
        std::move(entries), screen, MenuPlace::Below,
        [this, catIndex, catId](int cmd) {
            if (cmd == 1)
                StartCategoryEdit(InlineEdit::RenameCategory, catId);
            else if (cmd == 2)
                MoveCategory(catIndex, -1);
            else if (cmd == 3)
                MoveCategory(catIndex, 1);
            else if (cmd == 4)
                DeleteCategory(catIndex);
            else if (cmd == 5)
                ResetDefaultCategories();
        },
        [this] { RestoreFocusAfterMenu(); });
}

void Launchpad::StartCategoryEdit(InlineEdit mode, const std::wstring& catId)
{
    if (!query_.empty() || !openFolder_.empty())
        return;
    if (inlineEdit_ != InlineEdit::None)
        FinishInlineEdit(false);
    inlineEdit_ = mode;
    editCatId_ = catId;
    searchFocused_ = false;
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    composition_.clear();
    if (mode == InlineEdit::NewCategory) {
        nameDraft_.clear();
    } else {
        const auto it = std::ranges::find(layout_.categories, catId, &LaunchpadCategory::id);
        nameDraft_ = it != layout_.categories.end() ? CategoryTitle(*it) : std::wstring{};
    }
    ensureCatVisible_ = true;
    if (const UINT blink = GetCaretBlinkTime(); blink != INFINITE)
        SetTimer(surface_.Hwnd(), kCaretTimer, std::max(1u, blink), nullptr);
    PlaceIme();
    surface_.Invalidate();
}

void Launchpad::FinishInlineEdit(bool commit)
{
    if (inlineEdit_ == InlineEdit::None)
        return;
    const InlineEdit mode = inlineEdit_;
    const std::wstring targetId = editCatId_;
    inlineEdit_ = InlineEdit::None;
    editCatId_.clear();
    composition_.clear();

    const size_t a = nameDraft_.find_first_not_of(L" \t\r\n");
    const size_t b = nameDraft_.find_last_not_of(L" \t\r\n");
    const std::wstring clean = a == std::wstring::npos ? std::wstring{} : nameDraft_.substr(a, b - a + 1);
    nameDraft_.clear();

    if (commit) {
        if (mode == InlineEdit::Folder && IsCustomFolder(openFolder_)) {
            for (LaunchpadFolder& f : ActiveFolders()) {
                if (f.id == openFolder_) {
                    f.name = clean;
                    break;
                }
            }
            SaveLayout(activeCategory_ != kAllCategoryId);
            Split();
        } else if (mode == InlineEdit::NewCategory && !clean.empty()) {
            LaunchpadCategory created;
            created.id = layout_.NewCategoryId();
            created.name = clean;
            layout_.categories.push_back(std::move(created));
            const std::wstring newId = layout_.categories.back().id;
            SaveLayout(true);
            ShowCategory(newId);
            return;
        } else if (mode == InlineEdit::RenameCategory) {
            for (LaunchpadCategory& c : layout_.categories) {
                if (c.id == targetId) {
                    if (!clean.empty() || !c.preset.empty()) {
                        c.name = clean;
                        SaveLayout(true);
                    }
                    break;
                }
            }
        }
    }
    surface_.Invalidate();
}

void Launchpad::MoveCategory(int index, int delta)
{
    const int target = index + delta;
    if (index < 0 || target < 0 || index >= int(layout_.categories.size()) || target >= int(layout_.categories.size()))
        return;
    std::swap(layout_.categories[size_t(index)], layout_.categories[size_t(target)]);
    SaveLayout(true);
    ensureCatVisible_ = true;
    surface_.Invalidate();
}

void Launchpad::DeleteCategory(int index)
{
    if (index < 0 || index >= int(layout_.categories.size()))
        return;
    const std::wstring deletedId = layout_.categories[size_t(index)].id;
    if (inlineEdit_ != InlineEdit::None && editCatId_ == deletedId)
        FinishInlineEdit(false);
    layout_.categories.erase(layout_.categories.begin() + ptrdiff_t(index));
    SaveLayout(true);
    if (activeCategory_ == deletedId) {
        ShowCategory(kAllCategoryId);
        return;
    }
    surface_.Invalidate();
}

void Launchpad::ResetDefaultCategories()
{
    if (inlineEdit_ != InlineEdit::None)
        FinishInlineEdit(false);
    layout_.categories = DefaultLaunchpadCategories();
    SaveLayout(true);
    if (activeCategory_ != kAllCategoryId && !ActiveCategory()) {
        ShowCategory(kAllCategoryId);
        return;
    }
    tilePos_.clear();
    Split();
    page_ = std::clamp(page_, 0, Pages() - 1);
    pageShown_ = float(page_);
    pageSpeed_ = 0.f;
    ensureCatVisible_ = true;
    UpdatePageTargets(true);
    surface_.Invalidate();
}

void Launchpad::AddAppToCategory(const std::wstring& catId, const std::wstring& appId, bool apply)
{
    if (appId.empty() || appId.starts_with(L'#'))
        return;
    const auto sameId = [&](const std::wstring& id) { return SameLaunchpadId(id, appId); };
    for (LaunchpadCategory& cat : layout_.categories) {
        if (cat.id != catId)
            continue;
        std::erase_if(cat.excluded, sameId);
        if (std::ranges::none_of(cat.pinned, sameId))
            cat.pinned.push_back(appId);
        const bool inFolder = std::ranges::any_of(cat.folders, [&](const LaunchpadFolder& f) { return std::ranges::any_of(f.apps, sameId); });
        if (!inFolder && std::ranges::none_of(cat.order, sameId))
            cat.order.push_back(appId);
        if (!apply)
            return;
        SaveLayout(true);
        if (activeCategory_ == catId)
            Split();
        surface_.Invalidate();
        return;
    }
}

void Launchpad::RemoveAppFromCategory(const std::wstring& catId, const std::wstring& appId, bool apply)
{
    const auto sameId = [&](const std::wstring& id) { return SameLaunchpadId(id, appId); };
    for (LaunchpadCategory& cat : layout_.categories) {
        if (cat.id != catId)
            continue;
        std::erase_if(cat.pinned, sameId);
        EraseAppFromCategoryFolders(cat, appId);
        std::erase_if(cat.order, sameId);
        if (!cat.preset.empty()) {
            const auto it = std::ranges::find_if(apps_, [&](const CatalogApp& a) { return SameLaunchpadId(a.id, appId); });
            if (it != apps_.end() && ClassifyLaunchpadPreset(*it, StartFolderFor(it->id)) == cat.preset && std::ranges::none_of(cat.excluded, sameId))
                cat.excluded.push_back(it->id);
        }
        if (!apply)
            return;
        SaveLayout(true);
        if (activeCategory_ == catId) {
            Split();
            if (!openFolder_.empty() && (!FolderApps(openFolder_) || FolderApps(openFolder_)->empty()))
                openFolder_.clear();
            page_ = std::clamp(page_, 0, Pages() - 1);
            pageShown_ = float(page_);
            pageSpeed_ = 0.f;
            UpdatePageTargets(true);
        }
        surface_.Invalidate();
        return;
    }
}

bool Launchpad::ShowsAddTile() const
{
    return !Picking() && (activeCategory_ == kAllCategoryId || ActiveCategory()) && query_.empty() && openFolder_.empty() && lifted_ < 0;
}

void Launchpad::StartPicking()
{
    const LaunchpadCategory* cat = ActiveCategory();
    if (!cat || closing_)
        return;
    if (inlineEdit_ != InlineEdit::None)
        FinishInlineEdit(false);
    picked_.clear();
    pickOrder_.clear();
    for (const CatalogApp& app : apps_)
        if (!Hidden(app.id) && AppInLaunchpadCategory(app, StartFolderFor(app.id), *cat))
            picked_.insert(app.id);
    pickedBefore_ = picked_;
    const std::wstring catId = cat->id;
    query_.clear();
    composition_.clear();
    searchFocused_ = false;
    ShowCategory(kAllCategoryId);
    pickCategory_ = catId;
    surface_.Invalidate();
}

void Launchpad::Pick(RECT work, std::wstring title, const std::vector<std::wstring>& chosen, PickDone done)
{
    if (DialogOpen()) {
        done(std::nullopt);
        return;
    }
    Open(work, GetForegroundWindow());
    if (!surface_.Visible()) {
        done(std::nullopt);
        return;
    }
    pickTitle_ = std::move(title);
    pickDone_ = std::move(done);
    pickChosen_.clear();
    for (const std::wstring& id : chosen)
        if (std::ranges::any_of(apps_, [&](const CatalogApp& a) { return a.id == id; }) && picked_.insert(id).second)
            pickChosen_.push_back(id);
    pickedBefore_ = picked_;
    pickCategory_ = kExternalPick;
    surface_.Invalidate();
    Log(L"launchpad: choosing apps (%s)", pickTitle_.c_str());
}

void Launchpad::FinishExternalPick(bool commit)
{
    std::optional<std::vector<CatalogApp>> picked;
    if (commit) {
        picked.emplace();
        std::vector<std::wstring> order = pickChosen_;
        order.insert(order.end(), pickOrder_.begin(), pickOrder_.end());
        std::set<std::wstring> done;
        for (const std::wstring& id : order)
            if (picked_.contains(id) && done.insert(id).second)
                if (const auto app = std::ranges::find(apps_, id, &CatalogApp::id); app != apps_.end())
                    picked->push_back(*app);
    }
    pickCategory_.clear();
    picked_.clear();
    pickedBefore_.clear();
    pickOrder_.clear();
    pickChosen_.clear();
    auto report = std::exchange(pickDone_, {});
    Close(false);
    Log(L"launchpad: %s", picked ? L"apps chosen" : L"choosing apps cancelled");
    if (report)
        report(std::move(picked));
}

void Launchpad::FinishPicking(bool commit)
{
    if (!Picking())
        return;
    if (pickCategory_ == kExternalPick) {
        FinishExternalPick(commit);
        return;
    }
    const std::wstring catId = std::exchange(pickCategory_, std::wstring{});
    if (commit) {
        size_t added = 0, removed = 0;
        std::set<std::wstring> done;
        for (const std::wstring& id : pickOrder_) {
            if (picked_.contains(id) && !pickedBefore_.contains(id) && done.insert(id).second) {
                AddAppToCategory(catId, id, false);
                ++added;
            }
        }
        for (const std::wstring& id : pickedBefore_) {
            if (!picked_.contains(id)) {
                RemoveAppFromCategory(catId, id, false);
                ++removed;
            }
        }
        if (added || removed) {
            SaveLayout(true);
            Log(L"launchpad: %zu app(s) added to %s, %zu removed", added, catId.c_str(), removed);
        }
    }
    picked_.clear();
    pickedBefore_.clear();
    pickOrder_.clear();
    query_.clear();
    composition_.clear();
    searchFocused_ = false;
    const bool exists = std::ranges::find(layout_.categories, catId, &LaunchpadCategory::id) != layout_.categories.end();
    ShowCategory(exists ? catId : std::wstring(kAllCategoryId));
}

void Launchpad::TogglePicked(const std::wstring& appId)
{
    if (appId.empty() || appId.starts_with(L'#'))
        return;
    if (picked_.erase(appId) == 0) {
        picked_.insert(appId);
        pickOrder_.push_back(appId);
    }
    surface_.Invalidate();
}

// After a category's apps: a plate with a plus, "Add apps" under it.
void Launchpad::PaintAddAppsTile(Canvas& c, const Theme& t, D2D1_RECT_F cell)
{
    const float icon = grid_.iconDip, iconR = icon * 0.24f, block = hideLabels_ ? icon : icon + kLabelGap + kLabelH;
    const float cx = (cell.left + cell.right) / 2, top = cell.top + (cell.bottom - cell.top - block) / 2;
    const D2D1_RECT_F ir = D2D1::RectF(cx - icon / 2, top, cx + icon / 2, top + icon);
    const kit::State s = states_.Of(c, std::to_wstring(kAddApps), hoverHit_ == kAddApps, pressed_ == kAddApps);
    kit::AddTile(c, t, ir, iconR, s);
    if (!hideLabels_)
        c.Text(Tr(L"Add apps"), D2D1::RectF(cell.left + 6, ir.bottom + kLabelGap, cell.right - 6, ir.bottom + kLabelGap + kLabelH), kLabel, t.subtext,
               DWRITE_FONT_WEIGHT_NORMAL, 1);
}

// While picking, in the category bar's row: Cancel, what is being chosen, Done.
void Launchpad::PaintPickHeader(Canvas& c, const Theme& t)
{
    const float y = kSearchTop + kSearchH + 12.f;
    auto button = [&](const wchar_t* label, float x, bool fromRight, int id, bool primary) {
        const kit::Style style = primary ? kit::Style::Accent : kit::Style::Tinted;
        const float bw = std::max(64.f, kit::ButtonWidth(c, label, std::nullopt, false, style)), left = fromRight ? x - bw : x;
        const D2D1_RECT_F r = D2D1::RectF(left, y, left + bw, y + design::kControlButtonHeight);
        hits_.push_back({r, id});
        const kit::State s = states_.Of(c, std::to_wstring(id), hoverHit_ == id, pressed_ == id);
        kit::Button(c, t, r, label, std::nullopt, style, s);
        return bw;
    };
    const float cancelW = button(Tr(L"Cancel"), kBarSidePad, false, kPickCancel, false);
    const float doneW = button(Tr(L"Done"), w_ - kBarSidePad, true, kPickDone, true);
    const auto cat = std::ranges::find(layout_.categories, pickCategory_, &LaunchpadCategory::id);
    if (pickCategory_ == kExternalPick && openFolder_.empty() && query_.empty())
        c.Text(pickTitle_, D2D1::RectF(kBarSidePad + cancelW + 12.f, y, w_ - kBarSidePad - doneW - 12.f, y + kPillH), design::kTypeBody, t.text,
               DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    else if (openFolder_.empty() && query_.empty() && cat != layout_.categories.end())
        c.Text(TrFormat(L"Choose apps for %s", CategoryTitle(*cat).c_str()),
               D2D1::RectF(kBarSidePad + cancelW + 12.f, y, w_ - kBarSidePad - doneW - 12.f, y + kPillH), design::kTypeBody, t.text,
               DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
}

// While picking: a checkbox at an app's top right, ticked when picked; a folder shows how many of its apps are.
void Launchpad::PaintPickMark(Canvas& c, const Theme& t, const CatalogApp& app, int index, D2D1_RECT_F icon)
{
    if (!Picking() || index < 0)
        return;
    if (const auto* folder = FolderApps(app.id)) {
        const auto n = std::ranges::count_if(*folder, [&](const CatalogApp& a) { return picked_.contains(a.id); });
        if (n > 0)
            kit::BadgeCount(c, t, icon, int(n), kit::BadgeTone::Accent);
        return;
    }
    const D2D1_RECT_F box = kit::BadgeRect(icon, design::kControlCheckboxSize, design::kControlCheckboxSize);
    kit::Checkbox(c, t, D2D1::Point2F(box.left, box.top), picked_.contains(app.id), {});
}

void Launchpad::PaintHoverTip(Canvas& c, const Theme& /*t*/)
{
    if (tipText_.empty() || lifted_ >= 0 || menuOpen_ || closing_ || dragging_ || loading_ || inlineEdit_ != InlineEdit::None ||
        std::fabs(pageShown_ - float(page_)) > 0.01f || OpenAmount(c.now) < 1.f || (revealedMs_ > openedMs_ && (c.now - revealedMs_) < kOpenMs) ||
        (gridRevealMs_ > 0 && (c.now - gridRevealMs_) < kCatRevealMs))
        return;
    const float maxW = std::min(320.f, std::max(40.f, w_ - 24.f));
    const D2D1_SIZE_F sz = kit::TooltipSize(c, tipText_, maxW);
    const float capW = std::max(40.f, sz.width), capH = sz.height;
    const float left = std::clamp((tipRect_.left + tipRect_.right - capW) * 0.5f, 12.f, std::max(12.f, w_ - 12.f - capW));
    const float top = std::clamp(tipRect_.top, grid_.gridTop, std::max(grid_.gridTop, h_ - 12.f - capH));
    const D2D1_RECT_F cap = D2D1::RectF(left, top, left + capW, top + capH);
    kit::Tooltip(c, Theme::For(c.DarkAt(cap) >= 0.5f), cap, tipText_);
}

} // namespace atrium
