#include "ui/spotlight.h"
#include "design_tokens.h"
#include "ui/kit.h"

#include "clock.h"
#include "localization.h"
#include "log.h"
#include "shell/keyboard_hook.h"
#include "shell/shell_icon.h"
#include "shell/shell_launch.h"
#include "shell/shell_taskbar.h"
#include "shell/system_search.h"

#include <imm.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace atrium {

namespace {

// The field and the rows (DIP), after macOS's Spotlight.
constexpr float kW = 768, kFieldH = design::kControlFieldHeightLarge,
                kTextX = design::kControlFieldIconInsetLarge + design::kIconMdBox + design::kControlFieldTextGapLarge;
constexpr float kRowH = design::kRowS, kHeaderH = 24, kListPad = design::kSpaceS, kMaxList = 600, kFooterH = 28, kIcon = design::kIconLgBox,
                kRowInset = design::kSpaceS;
constexpr float kFromTop = 0.14f; // of the work area, where the field sits
constexpr UINT kQueryDelayMs = 40; // the files are asked once the typing pauses this long
constexpr size_t kFilesMax = 200;
constexpr size_t kMaxApps = 7, kMaxSettings = 4, kMaxFolders = 8, kMaxFiles = 10;
constexpr size_t kScopedApps = 80, kScopedSettings = 60, kScopedFolders = 200, kScopedFiles = 200; // one kind asked for
constexpr uint8_t kSecApps = 1, kSecSettings = 2, kSecFolders = 3, kSecFiles = 4;
constexpr float kScopeR = design::kControlChipHeight / 2, kScopeStep = design::kControlChipHeight + design::kSpaceXs, kAnswerText = design::kTypeTitle;
constexpr float kScrollHitW = design::kControlScrollbarHit;
constexpr float kScrollTrackPad = 4.f;
constexpr float kScrollMinThumb = 28.f;
constexpr float kScrollWheelRows = 2.5f;
// The buttons at the field's end, after macOS's: apps, files, settings.
constexpr std::array<Icon, 3> kScopeIcons{Icon::LayoutGrid, Icon::Folder, Icon::Settings};
constexpr std::array<const wchar_t*, 3> kScopeHints{L"Search Apps", L"Search Files", L"Search Settings"};
constexpr size_t kMaxQuery = 200;

using kit::Alpha;

std::wstring FormatCount(uint64_t n)
{
    std::wstring s = std::to_wstring(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3)
        s.insert(size_t(i), 1, L',');
    return s;
}

bool StartsWith(const std::wstring& name, const std::wstring& query)
{
    return !query.empty() && CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, name.c_str(), int(std::min(name.size(), query.size())), query.c_str(),
                                             int(query.size()), nullptr, nullptr, 0) == CSTR_EQUAL;
}

// File Explorer's search for the same words: search-ms:query=<words>, its reserved characters escaped.
std::wstring ExplorerSearch(const std::wstring& query)
{
    std::wstring out = L"search-ms:query=";
    for (const wchar_t ch : query) {
        if (ch < 0x80 && !iswalnum(ch) && ch != L'-' && ch != L'_' && ch != L'.' && ch != L'~') {
            wchar_t esc[4];
            swprintf_s(esc, L"%%%02X", unsigned(ch));
            out += esc;
        } else {
            out += ch;
        }
    }
    return out;
}

// A folder as a person reads it: the shell's own name for the folders it knows (文档, 下载) and the
// profile left out, the middle of a deep path folded away: "文档 › Codex › … › refs".
std::wstring FriendlyFolder(const std::wstring& folder)
{
    static constexpr size_t kMaxFriendlyFolders = 256;
    static std::map<std::wstring, std::wstring> shown; // the shell's name for each folder asked (UI thread)
    auto name = [](const std::wstring& path) {
        if (const auto it = shown.find(path); it != shown.end())
            return it->second;
        if (shown.size() >= kMaxFriendlyFolders)
            shown.clear();
        SHFILEINFOW info{};
        std::wstring label = SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_DISPLAYNAME) && *info.szDisplayName ?
                                 info.szDisplayName :
                                 path.substr(path.find_last_of(L'\\') + 1);
        return shown.emplace(path, std::move(label)).first->second;
    };
    wchar_t profile[MAX_PATH] = {};
    DWORD n = MAX_PATH;
    std::wstring base;
    if (GetEnvironmentVariableW(L"USERPROFILE", profile, n) && folder.size() > wcslen(profile) && _wcsnicmp(folder.c_str(), profile, wcslen(profile)) == 0 &&
        folder[wcslen(profile)] == L'\\')
        base = profile;
    std::vector<std::wstring> parts;
    size_t at = base.empty() ? 0 : base.size() + 1;
    std::wstring sofar = base;
    while (at < folder.size()) {
        const size_t next = std::min(folder.find(L'\\', at), folder.size());
        sofar = sofar.empty() ? folder.substr(0, next) : sofar + L"\\" + folder.substr(at, next - at);
        parts.push_back(parts.empty() && !base.empty() ? name(sofar) : folder.substr(at, next - at));
        at = next + 1;
    }
    if (parts.size() > 4)
        parts.erase(parts.begin() + 2, parts.end() - 1), parts.insert(parts.end() - 1, L"…");
    std::wstring out;
    for (const std::wstring& p : parts)
        out += (out.empty() ? L"" : L" › ") + p;
    return out;
}

// A path's name and the folder it is in.
std::pair<std::wstring, std::wstring> SplitPath(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos)
        return {path, {}};
    return {path.substr(slash + 1), path.substr(0, slash == 2 ? 3 : slash)}; // "C:\\" keeps its slash
}

void Reveal(const std::wstring& path)
{
    PIDLIST_ABSOLUTE item = nullptr;
    if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &item, 0, nullptr)) && item) {
        SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        CoTaskMemFree(item);
    }
}

} // namespace

Spotlight::Spotlight(HINSTANCE instance, AppCatalog& catalog) : surface_(instance, L"Atrium Spotlight", true), catalog_(catalog)
{
    surface_.SetMaterial(MaterialSurface::Spotlight);
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };
    surface_.onDismiss = [this] { Close(); };
    iconThread_ = std::thread([this] { IconWorker(); });
}

Spotlight::~Spotlight()
{
    if (mouseWatcherToken_ > 0)
        KeyboardHook::Instance().RemoveMouseDownWatcher(std::exchange(mouseWatcherToken_, 0));
    {
        std::lock_guard g(iconMu_);
        iconStop_ = true;
        iconJobs_.clear();
        iconResults_.clear();
        revealJobs_.clear();
    }
    iconCv_.notify_all();
    if (iconThread_.joinable())
        iconThread_.join();
}

void Spotlight::Toggle(RECT work, HWND previous)
{
    if (Visible() && !closing_)
        Close();
    else
        Open(work, previous);
}

void Spotlight::Open(RECT work, HWND previous)
{
    KillTimer(surface_.Hwnd(), kCloseTimer);
    closing_ = false;
    previous_ = previous;
    query_.clear();
    composition_.clear();
    scope_ = Scope::All;
    answers_.clear();
    apps_.clear();
    files_.clear();
    fileTotalMatches_ = 0;
    expandedSections_ = 0;
    results_.clear();
    rows_.clear();
    sel_ = hover_ = headerActionHover_ = -1;
    clearRect_.reset();
    clearHover_ = false;
    scroll_ = scrollTarget_ = 0;
    scrollActiveUntil_ = 0;
    scrollHover_ = scrollDragging_ = false;
    scrollBarVis_ = {};
    states_.Clear();
    fileQuery_ = 0;
    const float s = PopupScale(work);
    const float workWDip = float(work.right - work.left) / s;
    const float workHDip = float(work.bottom - work.top) / s;
    w_ = std::min(kW, std::max(480.f, workWDip - 80.f));
    maxListH_ = std::min(kMaxList, std::max(280.f, workHDip * 0.72f - kFieldH - 2 * kListPad - kFooterH));
    maxH_ = kFieldH + 2 * kListPad + maxListH_ + kFooterH;
    shownH_ = kFieldH;
    iconPx_ = int(std::lround(kIcon * s));
    const LONG cx = (work.left + work.right) / 2, halfW = std::lround(w_ * s / 2);
    const LONG top = work.top + LONG(float(work.bottom - work.top) * kFromTop);
    const RECT rect{cx - halfW, top, cx + halfW, top + std::lround(maxH_ * s)};
    surface_.SetRadius(std::max(radius_, design::kRadiusXl));
    Publish();
    surface_.Show(rect, true, POINT{cx, top + std::lround(kFieldH * s / 2)});
    // From the shortcut the keys belong to the app in front: borrow its input to take them.
    if (const HWND fg = GetForegroundWindow(); fg != surface_.Hwnd()) {
        ForegroundAttach attach(fg);
        SetForegroundWindow(surface_.Hwnd());
        SetFocus(surface_.Hwnd());
    }
    opened_ = true;
    if (mouseWatcherToken_ <= 0)
        mouseWatcherToken_ = KeyboardHook::Instance().AddMouseDownWatcher(surface_.Hwnd(), kOutsideClickMsg);
    if (const UINT blink = GetCaretBlinkTime(); blink != INFINITE)
        SetTimer(surface_.Hwnd(), kCaretTimer, std::max(1u, blink), nullptr);
    lastPaint_ = ClockMs();
    PlaceIme();
    catalog_.Refresh();
    if (!fileSearch_) {
        fileSearch_ = std::make_unique<filesearch::FileSearch>(surface_.Hwnd(), kFilesMsg);
        fileSearch_->Start();
    }
}

void Spotlight::Close()
{
    if (!surface_.Visible() || closing_)
        return;
    closing_ = true;
    lastClosed_ = GetTickCount64();
    if (mouseWatcherToken_ > 0)
        KeyboardHook::Instance().RemoveMouseDownWatcher(std::exchange(mouseWatcherToken_, 0));
    if (scrollDragging_) {
        scrollDragging_ = false;
        if (GetCapture() == surface_.Hwnd())
            ReleaseCapture();
    }
    KillTimer(surface_.Hwnd(), kCaretTimer);
    KillTimer(surface_.Hwnd(), kQueryTimer);
    KillTimer(surface_.Hwnd(), kScrollFadeTimer);
    composition_.clear();
    fileQuery_ = 0; // a late answer is dropped
    surface_.Hide(true);
    SetTimer(surface_.Hwnd(), kCloseTimer, 260, nullptr);
}

void Spotlight::Finish()
{
    KillTimer(surface_.Hwnd(), kCloseTimer);
    closing_ = false;
    catalog_.SetVisibleIcons(VisibleIconsOwner::Spotlight, {});
    if (previous_ && IsWindow(previous_)) {
        const HWND fg = GetForegroundWindow();
        if (!fg || fg == surface_.Hwnd())
            SetForegroundWindow(previous_);
    }
    previous_ = nullptr;
}

void Spotlight::Refresh()
{
    if (!Visible() || closing_)
        return;
    if (!query_.empty())
        Search(); // the catalog's matches again (a list that came late)
    surface_.Invalidate();
}

// ---- Searching ----

void Spotlight::SetQuery(std::wstring query)
{
    if (query.size() > kMaxQuery)
        query.resize(kMaxQuery);
    if (query == query_)
        return;
    query_ = std::move(query);
    scroll_ = scrollTarget_ = 0;
    sel_ = hover_ = headerActionHover_ = -1;
    files_.clear();
    fileTotalMatches_ = 0;
    expandedSections_ = 0;
    fileQuery_ = 0;
    Search();
    KillTimer(surface_.Hwnd(), kQueryTimer);
    if (fileSearch_ && !query_.empty())
        SetTimer(surface_.Hwnd(), kQueryTimer, kQueryDelayMs, nullptr);
    surface_.Invalidate();
    PlaceIme();
}

void Spotlight::Search()
{
    apps_.clear();
    answers_ = scope_ == Scope::All ? quick::Answers(query_) : std::vector<quick::Answer>{};
    // With nothing typed, the apps or the settings asked for are all listed, by name.
    const bool listAll = query_.empty() && (scope_ == Scope::Apps || scope_ == Scope::Settings);
    if (!query_.empty() || listAll) {
        const AppCatalog::PreparedQuery q = AppCatalog::PrepareQuery(query_);
        std::vector<CatalogApp> found;
        for (const CatalogApp& a : catalog_.StartApps())
            if (listAll ? a.searchOnly == (scope_ == Scope::Settings) : AppCatalog::MatchesPrepared(a, q))
                found.push_back(a);
        if (listAll)
            std::ranges::sort(found, [](const CatalogApp& a, const CatalogApp& b) {
                return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0) ==
                       CSTR_LESS_THAN;
            });
        std::ranges::stable_partition(found, [&](const CatalogApp& a) { return StartsWith(a.name, query_); });
        DeduplicateSystemSearchResults(found);
        for (CatalogApp& a : found)
            apps_.push_back({a.searchOnly ? Kind::Setting : Kind::App, a.name, {}, std::move(a), {}});
    }
    BuildRows();
}

void Spotlight::AskFiles()
{
    if (fileSearch_ && !query_.empty() && Visible() && ((scope_ == Scope::All && answers_.empty()) || scope_ == Scope::Files))
        fileQuery_ = fileSearch_->Query(query_, kFilesMax);
}

void Spotlight::OnFiles(uint32_t id)
{
    std::vector<filesearch::Result> found;
    uint64_t totalMatches = 0;
    if (!fileSearch_ || id != fileQuery_ || !fileSearch_->Take(id, found, &totalMatches))
        return;
    // In the index's order: the names as typed first, the places people keep things before the rest.
    files_.clear();
    fileTotalMatches_ = totalMatches;
    for (filesearch::Result& f : found) {
        auto [name, folder] = SplitPath(f.path);
        files_.push_back({f.folder ? Kind::Folder : Kind::File, std::move(name), FriendlyFolder(folder), {}, std::move(f.path)});
    }
    BuildRows();
    if (MaxScroll() > 1.f)
        NoteScrollActivity(1100.0);
    surface_.Invalidate();
}

std::wstring Spotlight::RowKey(int row) const
{
    if (row < 0 || row >= int(rows_.size()) || rows_[size_t(row)].header)
        return {};
    const Result& r = results_[size_t(rows_[size_t(row)].result)];
    return r.path.empty() ? r.app.id : r.path;
}

void Spotlight::AddSection(const wchar_t* title, uint8_t section, const std::vector<const Result*>& list, size_t max, const Result* top, bool moreBeyondLoaded)
{
    size_t avail = 0;
    for (const Result* r : list)
        if (r != top)
            ++avail;
    if (avail == 0)
        return;
    const bool expandable = scope_ == Scope::All && section != 0 && avail > max;
    const bool expanded = expandable && ((expandedSections_ & (1u << section)) != 0);
    const size_t limit = expanded ? avail : max;
    Row header{true, Tr(title), {}, -1, expandable ? section : uint8_t(0), {}};
    if (expandable) {
        const std::wstring countStr = FormatCount(avail);
        header.actionText = expanded         ? Tr(L"Show less") :
                            moreBeyondLoaded ? TrFormat(L"Show more (%s)", countStr.c_str()) :
                                               TrFormat(L"Show all (%s)", countStr.c_str());
    }
    rows_.push_back(std::move(header));
    size_t n = 0;
    for (const Result* r : list) {
        if (r == top)
            continue;
        if (n++ >= limit)
            break;
        results_.push_back(*r);
        rows_.push_back({false, {}, {}, int(results_.size()) - 1, 0, {}});
    }
}

void Spotlight::ToggleSection(uint8_t section)
{
    if (section == 0)
        return;
    expandedSections_ ^= uint8_t(1u << section);
    BuildRows();
    if (MaxScroll() > 1.f)
        NoteScrollActivity(1100.0);
    surface_.Invalidate();
}

void Spotlight::BuildRows()
{
    const std::wstring wasKey = RowKey(sel_);
    results_.clear();
    rows_.clear();
    sel_ = -1;
    headerActionHover_ = -1;
    if (query_.empty() && apps_.empty()) {
        scroll_ = scrollTarget_ = 0;
        return;
    }
    std::vector<const Result*> apps, settings, folders, files;
    for (const Result& r : apps_)
        if ((r.kind == Kind::Setting ? Scope::Settings : Scope::Apps) == scope_ || scope_ == Scope::All)
            (r.kind == Kind::Setting ? settings : apps).push_back(&r);
    if ((scope_ == Scope::All && answers_.empty()) || scope_ == Scope::Files) // a sum or a conversion is not a name
        for (const Result& r : files_)
            (r.kind == Kind::Folder ? folders : files).push_back(&r);
    AddAnswers();
    const bool all = scope_ == Scope::All;
    const bool moreFilesBeyondLoaded = fileTotalMatches_ > files_.size();
    const Result* top = all ? TopHit(apps, settings) : nullptr;
    if (top) {
        rows_.push_back({true, Tr(L"Top Hit"), {}, -1, 0, {}});
        results_.push_back(*top);
        rows_.push_back({false, {}, {}, int(results_.size()) - 1, 0, {}});
    }
    AddSection(L"Applications", kSecApps, apps, all ? kMaxApps : kScopedApps, top, false);
    AddSection(L"System Settings", kSecSettings, settings, all ? kMaxSettings : kScopedSettings, top, false);
    AddSection(L"Folders", kSecFolders, folders, all ? kMaxFolders : kScopedFolders, top, moreFilesBeyondLoaded);
    AddSection(L"Documents", kSecFiles, files, all ? kMaxFiles : kScopedFiles, top, moreFilesBeyondLoaded);
    // The rows that carry the file search on: only under files asked for by name.
    const bool filesAsked = (all && answers_.empty()) || scope_ == Scope::Files;
    if (!query_.empty() && filesAsked) {
        std::wstring showAllLabel = Tr(L"Search in File Explorer");
        if (moreFilesBeyondLoaded) {
            const std::wstring countStr = FormatCount(fileTotalMatches_);
            showAllLabel = TrFormat(L"Search in File Explorer (%s total)", countStr.c_str());
        }
        results_.push_back({Kind::ShowAll, std::move(showAllLabel), {}, {}, {}});
        rows_.push_back({false, {}, {}, int(results_.size()) - 1, 0, {}});
        // Only the user's folders were searched: where every drive's files are turned on.
        if (fileSearch_ && fileSearch_->GetStatus().source == filesearch::Source::UserFolders) {
            results_.push_back({Kind::Enhance, Tr(L"Turn on enhanced search in Settings to search every drive"), {}, {}, {}});
            rows_.push_back({false, {}, {}, int(results_.size()) - 1, 0, {}});
        }
    }
    const float maxS = MaxScroll();
    scrollTarget_ = std::clamp(scrollTarget_, 0.f, maxS);
    scroll_ = std::clamp(scroll_, 0.f, maxS);
    SelectFirst(wasKey);
}

// The answer first, as the calculator's on macOS: what was typed worked out.
void Spotlight::AddAnswers()
{
    for (const quick::Answer& a : answers_) {
        if (rows_.empty())
            rows_.push_back({true, Tr(quick::Calculate(query_) ? L"Calculator" : L"Conversion"), {}, -1, 0, {}});
        results_.push_back({Kind::Answer, a.value, a.formula, {}, {}});
        rows_.push_back({false, {}, {}, int(results_.size()) - 1, 0, {}});
    }
}

// The top hit: the best app, else a setting or a file or folder named as typed (the index's best).
const Spotlight::Result* Spotlight::TopHit(const std::vector<const Result*>& apps, const std::vector<const Result*>& settings) const
{
    if (!apps.empty())
        return apps.front();
    if (!settings.empty() && StartsWith(settings.front()->title, query_))
        return settings.front();
    if (!answers_.empty())
        return nullptr; // no file was asked for
    const auto named = std::ranges::find_if(files_, [&](const Result& r) { return StartsWith(r.title, query_); });
    return named == files_.end() ? nullptr : &*named;
}

void Spotlight::SelectFirst(const std::wstring& wasKey)
{
    // The row that was picked stays picked; else the first result.
    for (int i = 0; i < int(rows_.size()) && !wasKey.empty() && sel_ < 0; ++i)
        if (RowKey(i) == wasKey)
            sel_ = i;
    for (int i = 0; i < int(rows_.size()) && sel_ < 0; ++i)
        if (!rows_[size_t(i)].header)
            sel_ = i;
}

// ---- Opening ----

void Spotlight::OpenRow(int row, bool reveal)
{
    if (row < 0 || row >= int(rows_.size()) || rows_[size_t(row)].header)
        return;
    const Result r = results_[size_t(rows_[size_t(row)].result)];
    previous_ = nullptr; // what opens takes the focus
    AllowSetForegroundWindow(ASFW_ANY);
    switch (r.kind) {
    case Kind::App:
    case Kind::Setting:
        if (const std::wstring where = LocationOf(r); reveal && !where.empty())
            QueueReveal(where);
        else if (!AppCatalog::Launch(r.app))
            Log(L"spotlight: could not open %s", r.app.name.c_str());
        break;
    case Kind::Folder:
    case Kind::File:
        if (fileSearch_)
            fileSearch_->NoteOpened(r.path); // what is opened often comes first next time
        if (reveal) {
            QueueReveal(r.path);
        } else {
            LaunchRequest req;
            req.target = r.path;
            req.verb = L"open";
            req.kind = r.kind == Kind::Folder ? LaunchTargetKind::Folder : LaunchTargetKind::Document;
            ShellLaunchAsync(std::move(req));
        }
        break;
    case Kind::Enhance:
        if (onEnhance)
            onEnhance();
        break;
    case Kind::Answer: CopyAnswer(r.title); break;
    case Kind::ShowAll: {
        // File Explorer's search, for the same words.
        LaunchRequest req;
        req.target = ExplorerSearch(query_);
        req.verb = L"open";
        req.kind = LaunchTargetKind::Uri;
        req.privilege = LaunchPrivilege::ShellDefault;
        ShellLaunchAsync(std::move(req));
        break;
    }
    }
    Close();
}

void Spotlight::CopyAnswer(const std::wstring& value)
{
    if (!OpenClipboard(surface_.Hwnd()))
        return;
    EmptyClipboard();
    const size_t bytes = (value.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(mem)) {
            memcpy(p, value.c_str(), bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem))
                GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

// ---- Scopes ----

void Spotlight::SetScope(Scope scope)
{
    scope_ = scope_ == scope ? Scope::All : scope;
    scroll_ = scrollTarget_ = 0;
    sel_ = hover_ = headerActionHover_ = -1;
    files_.clear();
    fileTotalMatches_ = 0;
    expandedSections_ = 0;
    fileQuery_ = 0;
    Search();
    KillTimer(surface_.Hwnd(), kQueryTimer);
    if (fileSearch_ && !query_.empty())
        SetTimer(surface_.Hwnd(), kQueryTimer, kQueryDelayMs, nullptr);
    surface_.Invalidate();
}

D2D1_RECT_F Spotlight::ScopeButton(int i) const
{
    const float cx = w_ - 20 - kScopeR - float(2 - i) * kScopeStep, cy = kFieldH / 2;
    return D2D1::RectF(cx - kScopeR, cy - kScopeR, cx + kScopeR, cy + kScopeR);
}

int Spotlight::ScopeAt(POINT pt) const
{
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    for (int i = 0; i < 3; ++i) {
        const D2D1_RECT_F b = ScopeButton(i);
        if (x >= b.left - 3 && x < b.right + 3 && y >= b.top - 3 && y < b.bottom + 3)
            return i;
    }
    return -1;
}

bool Spotlight::OnClear(POINT pt) const
{
    if (!clearRect_)
        return false;
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    return x >= clearRect_->left - 4 && x < clearRect_->right + 4 && y >= clearRect_->top - 4 && y < clearRect_->bottom + 4;
}

// The three round buttons, macOS's: a plate under the pointer, the one chosen filled with the accent.
void Spotlight::PaintScopes(Canvas& c, const Theme& t)
{
    for (int i = 0; i < 3; ++i) {
        kit::State s = states_.Of(c, L"scope:" + std::to_wstring(i), i == scopeHover_);
        s.selected = int(scope_) == i + 1;
        kit::Chip(c, t, ScopeButton(i), L"", kScopeIcons[size_t(i)], s);
    }
}

// ---- Layout ----

float Spotlight::ListTop() const { return kFieldH + kListPad; }

float Spotlight::FooterHeight() const { return rows_.empty() ? 0.f : kFooterH; }

float Spotlight::ListBottom() const { return std::max(ListTop(), shownH_ - FooterHeight() - kListPad); }

float Spotlight::PlateRight() const { return MaxScroll() > 1.f ? (w_ - 16.f) : (w_ - kRowInset); }

float Spotlight::ContentHeight() const
{
    float h = 0;
    for (const Row& r : rows_)
        h += r.header ? kHeaderH : kRowH;
    return h;
}

float Spotlight::ViewHeight() const
{
    if (rows_.empty())
        return 0.f;
    return std::min(maxListH_, std::max(0.f, TargetHeight() - kFieldH - 2 * kListPad - FooterHeight()));
}

float Spotlight::MaxScroll() const { return std::max(0.f, ContentHeight() - ViewHeight()); }

float Spotlight::TargetHeight() const
{
    if (rows_.empty())
        return kFieldH;
    return kFieldH + 2 * kListPad + std::min(ContentHeight(), maxListH_) + kFooterH;
}

bool Spotlight::ScrollbarThumbRect(float& trackTop, float& trackBottom, float& thumbTop, float& thumbH) const
{
    const float maxS = MaxScroll();
    if (maxS <= 1.f)
        return false;
    trackTop = ListTop() + kScrollTrackPad;
    trackBottom = ListBottom() - kScrollTrackPad;
    const float trackH = trackBottom - trackTop;
    if (trackH < kScrollMinThumb)
        return false;
    const float contentH = ContentHeight();
    const float viewH = std::max(1.f, ListBottom() - ListTop());
    thumbH = std::clamp(trackH * (viewH / std::max(contentH, viewH)), kScrollMinThumb, trackH);
    const float frac = std::clamp(scroll_ / maxS, 0.f, 1.f);
    thumbTop = trackTop + (trackH - thumbH) * frac;
    return true;
}

bool Spotlight::OnScrollbar(POINT pt) const
{
    if (MaxScroll() <= 1.f)
        return false;
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    return x >= w_ - kScrollHitW && x <= w_ && y >= ListTop() && y <= ListBottom();
}

void Spotlight::NoteScrollActivity(double durationMs)
{
    const double now = ClockMs();
    scrollActiveUntil_ = std::max(scrollActiveUntil_, now + durationMs);
    const UINT delay = UINT(std::max(100.0, scrollActiveUntil_ - now)) + 20u;
    SetTimer(surface_.Hwnd(), kScrollFadeTimer, delay, nullptr);
}

void Spotlight::DragScrollTo(float dipY)
{
    float trackTop = 0, trackBottom = 0, thumbTop = 0, thumbH = 0;
    if (!ScrollbarThumbRect(trackTop, trackBottom, thumbTop, thumbH))
        return;
    const float travel = (trackBottom - trackTop) - thumbH;
    if (travel <= 0.5f)
        return;
    const float nextTop = std::clamp(dipY - scrollDragOffset_, trackTop, trackBottom - thumbH);
    scroll_ = scrollTarget_ = (nextTop - trackTop) / travel * MaxScroll();
    surface_.Invalidate();
}

int Spotlight::HeaderActionAt(POINT pt) const
{
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    if (y < ListTop() || y > ListBottom())
        return -1;
    for (size_t i = 0; i < rows_.size(); ++i) {
        const Row& row = rows_[i];
        if (!row.header || row.section == 0 || row.actionRect.right <= row.actionRect.left)
            continue;
        if (x >= row.actionRect.left && x < row.actionRect.right && y >= row.actionRect.top && y < row.actionRect.bottom)
            return int(i);
    }
    return -1;
}

void Spotlight::Publish()
{
    const D2D1_RECT_F glass = D2D1::RectF(0, 0, w_, shownH_);
    ShapeDip shape{glass, std::max(radius_, design::kRadiusXl)};
    surface_.SetShapes({shape}, std::abs(shownH_ - TargetHeight()) > 0.5f);
    surface_.SetRegion(glass);
}

std::wstring Spotlight::LocationOf(const Result& r)
{
    if (r.kind == Kind::File || r.kind == Kind::Folder)
        return r.path;
    if (r.kind != Kind::App)
        return {};
    // An app: its program, else its shortcut (a packaged app's id is no path). Asked while painting: no disk.
    for (const std::wstring& p : {r.app.target, r.app.id})
        if (p.size() > 2 && p[1] == L':' && p[2] == L'\\')
            return p;
    return {};
}

D2D1_RECT_F Spotlight::RevealButton(float rowTop) const
{
    const float mid = rowTop + kRowH / 2, right = PlateRight() - 6.f;
    return D2D1::RectF(right - 28, mid - 14, right, mid + 14);
}

bool Spotlight::OnReveal(POINT pt, int row) const
{
    if (row < 0 || row >= int(rows_.size()) || rows_[size_t(row)].header || LocationOf(results_[size_t(rows_[size_t(row)].result)]).empty())
        return false;
    float top = ListTop() - scroll_;
    for (int i = 0; i < row; ++i)
        top += rows_[size_t(i)].header ? kHeaderH : kRowH;
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    const D2D1_RECT_F b = RevealButton(top);
    return x >= b.left && x < b.right && y >= b.top && y < b.bottom;
}

int Spotlight::RowAt(POINT pt) const
{
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    if (x < 0 || x > PlateRight() || y < ListTop() || y > ListBottom())
        return -1;
    float top = ListTop() - scroll_;
    for (size_t i = 0; i < rows_.size(); ++i) {
        const float h = rows_[i].header ? kHeaderH : kRowH;
        if (y >= top && y < top + h)
            return rows_[i].header ? -1 : int(i);
        top += h;
    }
    return -1;
}

void Spotlight::Select(int row)
{
    if (row < 0 || row >= int(rows_.size()) || rows_[size_t(row)].header)
        return;
    sel_ = row;
    // Into view: the row (and its section's header above it, when that is the row before).
    float top = 0;
    for (int i = 0; i < row; ++i)
        top += rows_[size_t(i)].header ? kHeaderH : kRowH;
    const float view = ViewHeight();
    const float headerAbove = row > 0 && rows_[size_t(row - 1)].header ? kHeaderH : 0;
    const float prev = scrollTarget_;
    if (top - headerAbove < scrollTarget_)
        scrollTarget_ = top - headerAbove;
    else if (top + kRowH > scrollTarget_ + view)
        scrollTarget_ = top + kRowH - view;
    scrollTarget_ = std::clamp(scrollTarget_, 0.f, MaxScroll());
    if (std::abs(scrollTarget_ - prev) > 0.5f && MaxScroll() > 1.f)
        NoteScrollActivity();
    surface_.Invalidate();
}

void Spotlight::Move(int delta)
{
    if (delta == 0 || rows_.empty())
        return;
    const int step = delta > 0 ? 1 : -1;
    int remaining = std::abs(delta);
    int target = -1;
    for (int i = sel_ + step; i >= 0 && i < int(rows_.size()); i += step) {
        if (!rows_[size_t(i)].header) {
            target = i;
            if (--remaining == 0)
                break;
        }
    }
    if (target >= 0)
        Select(target);
}

// ---- Painting ----

void Spotlight::Paint(Canvas& c)
{
    const Theme& t = c.theme;
    const float dt = float(std::clamp(c.now - lastPaint_, 0.0, 100.0));
    lastPaint_ = c.now;
    // The glass follows the results down and back up, quickly.
    const float target = TargetHeight();
    shownH_ = motion::Approach(shownH_, target, dt, 70);
    if (std::abs(shownH_ - target) < 0.5f)
        shownH_ = target;
    else
        c.Continue();
    const float maxS = MaxScroll();
    scrollTarget_ = std::clamp(scrollTarget_, 0.f, maxS);
    if (!scrollDragging_ && std::abs(scroll_ - scrollTarget_) > 0.25f) {
        scroll_ = motion::Approach(scroll_, scrollTarget_, dt, 45.f);
        if (std::abs(scroll_ - scrollTarget_) <= 0.25f)
            scroll_ = scrollTarget_;
        else
            c.Continue();
    } else {
        scroll_ = std::clamp(scrollDragging_ ? scroll_ : scrollTarget_, 0.f, maxS);
    }
    Publish();
    if (c.panel)
        c.Fill(D2D1::RectF(0, 0, w_, shownH_), std::max(radius_, design::kRadiusXl), t.panel);
    visibleIcons_.clear();
    PaintField(c, t);
    if (!rows_.empty() && shownH_ > kFieldH + 1) {
        const float footerTop = std::max(kFieldH, shownH_ - FooterHeight());
        c.Clip(D2D1::RectF(0, kFieldH, w_, footerTop));
        c.Line(16, kFieldH, w_ - 16, kFieldH, t.divider, 1);
        PaintRows(c, t);
        PaintScrollbar(c, t);
        c.Unclip();
        if (shownH_ > kFieldH + FooterHeight() + 1)
            PaintFooter(c, t);
    }
    catalog_.SetVisibleIcons(VisibleIconsOwner::Spotlight, visibleIcons_);
}

void Spotlight::PaintField(Canvas& c, const Theme& t)
{
    PaintScopes(c, t);
    const UINT blink = GetCaretBlinkTime();
    const bool caretOn = blink == INFINITE || (ULONGLONG(c.now) / std::max(1u, blink)) % 2 == 0;
    const std::wstring placeholder = Tr(scope_ == Scope::All ? L"Spotlight Search" : kScopeHints[size_t(scope_) - 1]);
    const kit::State clear = states_.Of(c, L"clear", clearHover_);
    const kit::FieldParts parts =
        kit::Field(c, t, D2D1::RectF(0, 0, ScopeButton(0).left, kFieldH), {query_, composition_, placeholder, true, caretOn}, true, {}, clear);
    caretX_ = parts.caretX;
    clearRect_ = parts.clear;
}

void Spotlight::PaintHeaderRow(Canvas& c, const Theme& t, size_t index, Row& row, float y, float plateR)
{
    float titleRight = plateR - 8.f;
    if (!row.actionText.empty() && row.section != 0) {
        const float tw = c.TextWidth(row.actionText, design::kTypeFootnote);
        const float pillRight = plateR - 2.f;
        const float pillLeft = std::max(kRowInset + 110.f, pillRight - tw - 14.f);
        row.actionRect = D2D1::RectF(pillLeft, y + 4, pillRight, y + kHeaderH - 1);
        titleRight = pillLeft - 8.f;
        const kit::State s = states_.Of(c, L"hdr:" + std::to_wstring(index), int(index) == headerActionHover_);
        if (s.hover > 0.001f)
            c.Fill(row.actionRect, (row.actionRect.bottom - row.actionRect.top) / 2, kit::Plate(t, s));
        c.Text(row.actionText, row.actionRect, design::kTypeFootnote, kit::Mix(t.subtext, t.text, s.hover), DWRITE_FONT_WEIGHT_NORMAL, 1);
    }
    kit::SectionHeader(c, t, D2D1::RectF(kRowInset + 12, y + 6, titleRight, y + kHeaderH), row.text);
}

void Spotlight::PaintResultRow(Canvas& c, const Theme& t, size_t index, const Row& row, float y, float plateR)
{
    const Result& r = results_[size_t(row.result)];
    const D2D1_RECT_F plate = D2D1::RectF(kRowInset, y + 1, plateR, y + kRowH - 1);
    const bool picked = int(index) == sel_;
    kit::State s = states_.Of(c, L"row:" + std::to_wstring(index), int(index) == hover_);
    s.selected = picked;
    const float rowR = std::max(std::max(radius_, design::kRadiusXl) - kRowInset, design::kRadiusConcentricMin);
    kit::Row(c, t, plate, rowR, {}, s);
    const D2D1_COLOR_F ink = picked ? t.accentText : t.text;
    const D2D1_COLOR_F sub = picked ? kit::AccentSubtext(t) : t.subtext;
    const float iconL = kRowInset + 12;
    // A result somewhere on disk, under the pointer or picked: a button at its end that shows where it is.
    const bool reveal = (picked || int(index) == hover_) && !LocationOf(r).empty();
    PaintRowBody(c, t, r, D2D1::RectF(iconL, y, plateR - (reveal ? 40.f : 12.f), y + kRowH), ink, sub, picked);
    if (reveal) {
        const D2D1_RECT_F b = RevealButton(y);
        const D2D1_POINT_2F centre{(b.left + b.right) / 2, (b.top + b.bottom) / 2};
        const bool on = revealHover_ && int(index) == hover_;
        const kit::State rs = states_.Of(c, L"rev:" + std::to_wstring(index), on);
        kit::IconButton(c, t, centre, design::kControlIconButtonSmall, Icon::FolderOpen, picked ? kit::Style::OnAccent : kit::Style::Tinted, rs);
    }
}

void Spotlight::PaintRows(Canvas& c, const Theme& t)
{
    const float bottom = ListBottom();
    const float plateR = PlateRight();
    float y = ListTop() - scroll_;
    for (size_t i = 0; i < rows_.size(); ++i) {
        Row& row = rows_[i];
        const float h = row.header ? kHeaderH : kRowH;
        row.actionRect = {};
        if (y + h >= kFieldH && y <= bottom) {
            if (row.header)
                PaintHeaderRow(c, t, i, row, y, plateR);
            else
                PaintResultRow(c, t, i, row, y, plateR);
        }
        y += h;
    }
}

void Spotlight::PaintScrollbar(Canvas& c, const Theme& t)
{
    float trackTop = 0, trackBottom = 0, thumbTop = 0, thumbH = 0;
    const bool hasBar = ScrollbarThumbRect(trackTop, trackBottom, thumbTop, thumbH);
    const bool wantVis = hasBar && (scrollDragging_ || scrollHover_ || c.now < scrollActiveUntil_);
    const float vis = scrollBarVis_.Step(wantVis, c.now);
    if (scrollBarVis_.moving)
        c.Continue();
    if (!hasBar || vis <= 0.005f)
        return;
    const kit::State s = states_.Of(c, L"scrollbar", scrollHover_ || scrollDragging_, scrollDragging_);
    kit::Scrollbar(c, t, w_, thumbTop, thumbH, vis, scrollDragging_, s);
}

void Spotlight::PaintFooter(Canvas& c, const Theme& t)
{
    const float top = shownH_ - kFooterH;
    c.Clip(D2D1::RectF(0, top, w_, shownH_));
    c.Line(16, top, w_ - 16, top, t.divider, 1);

    std::wstring leftText;
    const bool filesAsked = (scope_ == Scope::All && answers_.empty()) || scope_ == Scope::Files;
    if (filesAsked && !query_.empty() && fileTotalMatches_ > 0) {
        const std::wstring countStr = FormatCount(fileTotalMatches_);
        leftText = TrFormat(L"%s matches", countStr.c_str());
    } else if (!results_.empty()) {
        size_t shown = 0;
        for (const Result& r : results_)
            if (r.kind != Kind::ShowAll && r.kind != Kind::Enhance)
                ++shown;
        if (shown > 0) {
            const std::wstring countStr = FormatCount(shown);
            leftText = TrFormat(L"%s results", countStr.c_str());
        }
    }

    std::vector<kit::KeyHint> hints;
    if (sel_ >= 0 && sel_ < int(rows_.size()) && !rows_[size_t(sel_)].header) {
        const Result& r = results_[size_t(rows_[size_t(sel_)].result)];
        if (r.kind == Kind::Answer) {
            hints = {kit::KeyHint{{L"Enter"}, Tr(L"Copy")}, kit::KeyHint{{L"Tab"}, Tr(L"Scope")}};
        } else if (!LocationOf(r).empty()) {
            hints = {kit::KeyHint{{L"Enter"}, Tr(L"Open")}, kit::KeyHint{{L"Ctrl", L"Enter"}, Tr(L"Reveal")}, kit::KeyHint{{L"Tab"}, Tr(L"Scope")}};
        }
    }
    if (hints.empty())
        hints = {kit::KeyHint{{L"Enter"}, Tr(L"Open")}, kit::KeyHint{{L"Tab"}, Tr(L"Scope")}};
    const float rightW = kit::KeyHintsWidth(c, hints);
    const float rightL = std::max(w_ * 0.38f, w_ - 18.f - rightW);
    if (!leftText.empty())
        c.Text(leftText, D2D1::RectF(18.f, top, rightL - 12.f, shownH_), design::kTypeFootnote, t.subtext);
    kit::KeyHints(c, t, D2D1::Point2F(rightL, top), kFooterH, hints);
    c.Unclip();
}

// A row's icon and its words in `at` (from the icon's left to the text's right).
void Spotlight::PaintRowBody(Canvas& c, const Theme& t, const Result& r, D2D1_RECT_F at, D2D1_COLOR_F ink, D2D1_COLOR_F sub, bool picked)
{
    const float mid = (at.top + at.bottom) / 2, iconL = at.left;
    const D2D1_RECT_F icon = D2D1::RectF(iconL, mid - kIcon / 2, iconL + kIcon, mid + kIcon / 2);
    if (r.kind == Kind::ShowAll || r.kind == Kind::Enhance || r.kind == Kind::Answer)
        c.Icon(r.kind == Kind::ShowAll ? Icon::Search :
               r.kind == Kind::Enhance ? Icon::Sparkles :
                                         Icon::Calculator,
               icon, r.kind == Kind::Answer ? kIconMd : kIconSm, r.kind == Kind::Answer ? ink : sub);
    else
        PaintIcon(c, t, r, icon);
    const float textL = iconL + kIcon + 12, right = at.right;
    if (r.kind == Kind::Answer) {
        // The answer large, what it answers after it, and (picked) that Enter copies it.
        const float valueW = std::min(c.TextWidth(r.title, kAnswerText, DWRITE_FONT_WEIGHT_SEMI_BOLD), (right - textL) * 0.6f);
        c.Text(r.title, D2D1::RectF(textL, at.top, textL + valueW + 1, at.bottom), kAnswerText, ink, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        c.Text(L"= " + r.detail, D2D1::RectF(textL + valueW + 10, at.top, right - 80, at.bottom), design::kTypeBody, sub);
        if (picked) {
            const std::array<kit::KeyHint, 1> hints{kit::KeyHint{{L"Enter"}, Tr(L"Copy")}};
            const float hw = kit::KeyHintsWidth(c, hints);
            Theme kt = t;
            kt.card = kit::Alpha(t.accentText, 0.18f);
            kt.subtext = kit::AccentSubtext(t);
            kit::KeyHints(c, kt, D2D1::Point2F(right - hw, at.top), at.bottom - at.top, hints);
        }
        return;
    }
    const float titleW = std::min(c.TextWidth(r.title, design::kTypeBody), (right - textL) * (r.detail.empty() ? 1.f : 0.55f));
    c.Text(r.title, D2D1::RectF(textL, at.top, textL + titleW + 1, at.bottom), r.kind == Kind::Enhance ? design::kTypeFootnote : design::kTypeBody,
           r.kind == Kind::Enhance ? sub : ink);
    if (!r.detail.empty()) // the folder it is in, after a dash, as macOS writes it
        c.Text(L"— " + r.detail, D2D1::RectF(textL + titleW + 8, at.top, right, at.bottom), design::kTypeBody, sub);
    else if (r.kind == Kind::Setting)
        c.Text(Tr(L"System Settings"), D2D1::RectF(textL + titleW + 8, at.top, right, at.bottom), design::kTypeBody, sub, DWRITE_FONT_WEIGHT_NORMAL, 2);
}

void Spotlight::PaintIcon(Canvas& c, const Theme& t, const Result& r, D2D1_RECT_F at)
{
    if (r.kind == Kind::App || r.kind == Kind::Setting) {
        const std::wstring key = L"sp|" + r.app.id + L"|" + std::to_wstring(iconPx_);
        visibleIcons_.emplace_back(r.app.id, iconPx_);
        if (c.Cached(key))
            c.Image(key, IconImage{}, at);
        else if (IconImage image = catalog_.Icon(r.app.id, iconPx_); !image.Empty())
            c.Image(key, image, at);
        else
            kit::IconPlaceholder(c, t, at);
        return;
    }
    const int px = std::max(16, iconPx_);
    const std::wstring key = L"spf|" + r.path + L"|" + std::to_wstring(px);
    if (c.Cached(key)) {
        c.Image(key, IconImage{}, at);
        return;
    }
    if (auto it = fileIcons_.find(r.path); it != fileIcons_.end()) {
        if (it->second.px == px) {
            if (!it->second.image.Empty()) {
                c.Image(key, it->second.image, at);
                return;
            }
            c.Icon(r.kind == Kind::Folder ? Icon::Folder : Icon::File, at, kIconMd, t.subtext);
            return;
        }
        surface_.ForgetImage(L"spf|" + r.path + L"|" + std::to_wstring(it->second.px));
        fileIcons_.erase(it);
    }
    WantIcon(r.path);
    c.Icon(r.kind == Kind::Folder ? Icon::Folder : Icon::File, at, kIconMd, t.subtext);
}

// ---- File icons ----

void Spotlight::WantIcon(const std::wstring& path)
{
    const int px = std::max(16, iconPx_);
    if (const auto it = fileIcons_.find(path); it != fileIcons_.end() && it->second.px == px)
        return;
    if (fileIcons_.size() >= 400) { // a long session's: start again (evict before sentinel insert)
        for (const auto& [oldPath, entry] : fileIcons_)
            surface_.ForgetImage(L"spf|" + oldPath + L"|" + std::to_wstring(entry.px));
        fileIcons_.clear();
    }
    fileIcons_[path] = {{}, px}; // asked once
    {
        std::lock_guard g(iconMu_);
        iconJobs_.push_back({path, px});
    }
    iconCv_.notify_one();
}

void Spotlight::QueueReveal(std::wstring path)
{
    if (path.empty())
        return;
    {
        std::lock_guard g(iconMu_);
        if (iconStop_)
            return;
        revealJobs_.push_back(std::move(path));
    }
    iconCv_.notify_one();
}

void Spotlight::OnIconsReady()
{
    std::deque<IconRead> ready;
    {
        std::lock_guard g(iconMu_);
        ready.swap(iconResults_);
    }
    bool updated = false;
    for (IconRead& read : ready) {
        if (read.image.Empty())
            continue;
        if (const auto it = fileIcons_.find(read.path); it != fileIcons_.end() && it->second.px == read.px) {
            it->second.image = std::move(read.image);
            updated = true;
        }
    }
    if (updated)
        surface_.Invalidate();
}

void Spotlight::IconWorker()
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        std::wstring revealPath;
        IconJob job;
        bool hasReveal = false;
        {
            std::unique_lock lock(iconMu_);
            iconCv_.wait(lock, [this] { return iconStop_ || !revealJobs_.empty() || !iconJobs_.empty(); });
            if (iconStop_)
                break;
            if (!revealJobs_.empty()) {
                revealPath = std::move(revealJobs_.front());
                revealJobs_.pop_front();
                hasReveal = true;
            } else {
                job = std::move(iconJobs_.front());
                iconJobs_.pop_front();
            }
        }
        if (hasReveal) {
            Reveal(revealPath);
            continue;
        }
        IconRead read{std::move(job.path), job.px, {}};
        LoadShellImage(read.path, std::max(16, read.px), read.image);
        bool postWake = false;
        {
            std::lock_guard lock(iconMu_);
            if (iconStop_)
                break;
            postWake = iconResults_.empty();
            iconResults_.push_back(std::move(read));
        }
        if (postWake)
            PostMessageW(surface_.Hwnd(), kIconMsg, 0, 0);
    }
    if (SUCCEEDED(com))
        CoUninitialize();
}

// ---- Input ----

bool Spotlight::OnTimer(WPARAM id)
{
    if (id == kCaretTimer) {
        surface_.Invalidate();
        return true;
    }
    if (id == kQueryTimer) {
        KillTimer(surface_.Hwnd(), kQueryTimer);
        AskFiles();
        return true;
    }
    if (id == kCloseTimer) {
        Finish();
        return true;
    }
    if (id == kScrollFadeTimer) {
        KillTimer(surface_.Hwnd(), kScrollFadeTimer);
        surface_.Invalidate();
        return true;
    }
    return false;
}

void Spotlight::OnMouseMove(POINT pt)
{
    if (scrollDragging_) {
        DragScrollTo(float(pt.y) / surface_.Scale());
        return;
    }
    if (!tracking_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
        tracking_ = TrackMouseEvent(&tme) != FALSE;
    }
    const bool onBar = OnScrollbar(pt);
    if (onBar != scrollHover_) {
        scrollHover_ = onBar;
        if (onBar)
            NoteScrollActivity();
        surface_.Invalidate();
    }
    const int hdr = onBar ? -1 : HeaderActionAt(pt);
    if (hdr != headerActionHover_) {
        headerActionHover_ = hdr;
        surface_.Invalidate();
    }
    const int row = (onBar || hdr >= 0) ? -1 : RowAt(pt);
    const bool rev = row >= 0 && OnReveal(pt, row);
    if (row != hover_ || rev != revealHover_) {
        hover_ = row;
        revealHover_ = rev;
        surface_.Invalidate();
    }
    if (const int scope = ScopeAt(pt); scope != scopeHover_) {
        scopeHover_ = scope;
        surface_.Invalidate();
    }
    if (const bool clr = OnClear(pt); clr != clearHover_) {
        clearHover_ = clr;
        surface_.Invalidate();
    }
}

void Spotlight::OnMouseDown(POINT pt)
{
    if (OnClear(pt)) {
        SetQuery({});
        return;
    }
    if (const int scope = ScopeAt(pt); scope >= 0) {
        SetScope(Scope(scope + 1));
        return;
    }
    if (OnScrollbar(pt)) {
        float trackTop = 0, trackBottom = 0, thumbTop = 0, thumbH = 0;
        if (ScrollbarThumbRect(trackTop, trackBottom, thumbTop, thumbH)) {
            const float y = float(pt.y) / surface_.Scale();
            scrollDragging_ = true;
            scrollHover_ = true;
            scrollDragOffset_ = (y >= thumbTop && y <= thumbTop + thumbH) ? (y - thumbTop) : (thumbH * 0.5f);
            SetCapture(surface_.Hwnd());
            DragScrollTo(y);
        }
        return;
    }
    if (const int hdr = HeaderActionAt(pt); hdr >= 0) {
        ToggleSection(rows_[size_t(hdr)].section);
        return;
    }
    if (const int row = RowAt(pt); row >= 0) {
        sel_ = row;
        OpenRow(row, (GetKeyState(VK_CONTROL) & 0x8000) != 0 || OnReveal(pt, row)); // the button at its end: where it is
    }
}

bool Spotlight::Message(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
    case kOutsideClickMsg:
        OutsideMouseDown(pt);
        result = 0;
        return true;
    case kIconMsg:
        OnIconsReady();
        result = 0;
        return true;
    case kFilesMsg:
        if (Visible() && !closing_)
            OnFiles(uint32_t(w));
        result = 0;
        return true;
    case WM_TIMER: return OnTimer(w);
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE)
            Close();
        return false;
    case WM_MOUSEMOVE: OnMouseMove(pt); return true;
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (scrollDragging_)
            return true;
        scopeHover_ = -1;
        revealHover_ = false;
        if (hover_ != -1 || headerActionHover_ != -1 || scrollHover_ || clearHover_) {
            hover_ = -1;
            headerActionHover_ = -1;
            scrollHover_ = false;
            clearHover_ = false;
            surface_.Invalidate();
        }
        return true;
    case WM_LBUTTONDOWN:
        OnMouseDown(pt);
        result = 0;
        return true;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (scrollDragging_) {
            scrollDragging_ = false;
            if (m == WM_LBUTTONUP && GetCapture() == surface_.Hwnd())
                ReleaseCapture();
            NoteScrollActivity();
            surface_.Invalidate();
        }
        result = 0;
        return true;
    case WM_MOUSEWHEEL: {
        const float maxS = MaxScroll();
        if (maxS > 0.5f) {
            scrollTarget_ = std::clamp(scrollTarget_ - float(GET_WHEEL_DELTA_WPARAM(w)) / 120.f * kRowH * kScrollWheelRows, 0.f, maxS);
            NoteScrollActivity();
            surface_.Invalidate();
        }
        result = 0;
        return true;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (Key(w)) {
            result = 0;
            return true;
        }
        return false;
    case WM_CHAR:
        Type(wchar_t(w));
        result = 0;
        return true;
    default: return ImeMessage(m, w, l, result);
    }
}

bool Spotlight::Key(WPARAM key)
{
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    switch (key) {
    case VK_ESCAPE:
        if (!query_.empty())
            SetQuery({});
        else
            Close();
        return true;
    case VK_DOWN: Move(1); return true;
    case VK_UP: Move(-1); return true;
    case VK_NEXT: Move(8); return true;
    case VK_PRIOR: Move(-8); return true;
    case VK_RETURN: OpenRow(sel_, ctrl); return true;
    case VK_TAB: // the next scope, round to all again (Shift: back)
        SetScope((GetKeyState(VK_SHIFT) & 0x8000) ? Scope((int(scope_) + 3) % 4) : Scope((int(scope_) + 1) % 4));
        return true;
    case '1':
    case '2':
    case '3':
        if (!ctrl)
            return false;
        SetScope(Scope(int(key - '0')));
        return true;
    case VK_BACK:
        if (ctrl)
            SetQuery({});
        return ctrl;
    case 'V':
        if (ctrl && OpenClipboard(surface_.Hwnd())) {
            std::wstring text;
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
                if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                    text = p;
                    GlobalUnlock(h);
                }
            CloseClipboard();
            text = text.substr(0, text.find_first_of(L"\r\n"));
            SetQuery(query_ + text);
            return true;
        }
        return false;
    default: return false;
    }
}

void Spotlight::Type(wchar_t ch)
{
    if (ch == 8) {
        if (!query_.empty()) {
            std::wstring q = query_;
            q.pop_back();
            if (!q.empty() && IS_HIGH_SURROGATE(q.back()))
                q.pop_back();
            SetQuery(std::move(q));
        }
    } else if (ch >= 32 && ch != 127) {
        SetQuery(query_ + ch);
    }
}

void Spotlight::OutsideMouseDown(POINT screen)
{
    if (!Visible() || closing_ || scrollDragging_)
        return;
    const POINT p = surface_.ScreenToContent(screen);
    const float s = surface_.Scale(), x = float(p.x) / s, y = float(p.y) / s;
    if (x >= 0 && y >= 0 && x < w_ && y < shownH_)
        return;
    previous_ = nullptr; // the press puts the focus where it landed
    Close();
}

void Spotlight::PlaceIme()
{
    const HWND hwnd = surface_.Hwnd();
    if (HIMC imc = ImmGetContext(hwnd)) {
        RECT win{};
        GetWindowRect(hwnd, &win);
        const RECT content = surface_.Rect();
        const float s = surface_.Scale();
        const float x = caretX_ > 0 ? caretX_ : kTextX;
        const POINT pos{content.left - win.left + LONG(x * s), content.top - win.top + LONG((kFieldH - 8) * s)};
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos = pos;
        ImmSetCompositionWindow(imc, &cf);
        CANDIDATEFORM cand{0, CFS_CANDIDATEPOS, pos, {}};
        ImmSetCandidateWindow(imc, &cand);
        ImmReleaseContext(hwnd, imc);
    }
}

bool Spotlight::ImeMessage(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    switch (m) {
    case WM_IME_SETCONTEXT: result = DefWindowProcW(surface_.Hwnd(), m, w, l & ~LPARAM(ISC_SHOWUICOMPOSITIONWINDOW)); return true;
    case WM_IME_STARTCOMPOSITION:
        PlaceIme();
        result = 0;
        return true;
    case WM_IME_COMPOSITION:
        if (l & GCS_COMPSTR) {
            if (HIMC imc = ImmGetContext(surface_.Hwnd())) {
                const LONG bytes = ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
                composition_.assign(bytes > 0 ? size_t(bytes) / sizeof(wchar_t) : 0, L'\0');
                if (bytes > 0) {
                    const LONG got = ImmGetCompositionStringW(imc, GCS_COMPSTR, composition_.data(), DWORD(bytes));
                    composition_.resize(got > 0 ? size_t(got) / sizeof(wchar_t) : 0);
                }
                ImmReleaseContext(surface_.Hwnd(), imc);
            }
        } else if (l == 0 || (l & GCS_RESULTSTR)) {
            composition_.clear();
        }
        surface_.Invalidate();
        PlaceIme();
        if (l & GCS_RESULTSTR)
            return false; // DefWindowProcW posts WM_CHAR for the committed text
        result = 0;
        return true;
    case WM_IME_ENDCOMPOSITION:
        composition_.clear();
        surface_.Invalidate();
        result = 0;
        return true;
    default: return false;
    }
}

} // namespace atrium
