// Launchpad's input: the pointer (a press launches, an app pressed and moved lifts to be moved, as in the
// start menu (launchpad_drag.cpp), a sideways drag on the glass turns the pages, a press on the empty glass closes), the wheel, the keys and typing.
#include "ui/launchpad.h"

#include "clock.h"
#include "localization.h"
#include "shell/launchpad_categories.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <imm.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>

namespace atrium {

namespace {

constexpr float kDragStart = 8; // DIP sideways before a press turns the pages
constexpr float kRubber = 0.35f; // past the first or last page, the sheet follows this much

} // namespace

bool Launchpad::Message(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
    case kOutsideClickMsg:
        OutsideMouseDown(POINT{GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        result = 0;
        return true;
    case kAddAppMsg:
        AddCustomAppFromExplorer();
        result = 0;
        return true;
    case WM_TIMER:
        if (w == kCloseTimer)
            Finish();
        else if (w == kCaretTimer && (searchFocused_ || inlineEdit_ != InlineEdit::None))
            surface_.Invalidate(); // the caret blinks
        else if (w == kDragTimer)
            DragTick();
        return w == kCloseTimer || w == kCaretTimer || w == kDragTimer;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && !menuOpen_ && !DialogOpen())
            Close(false);
        return false;
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
            tracking_ = TrackMouseEvent(&tme) != FALSE;
        }
        if (down_) {
            Drag(pt);
            return true;
        }
        const int h = closing_ ? kGlass : HitAt(pt);
        const int tile = h >= 0 ? h : -1;
        if (tile != hover_ || h != hoverHit_) {
            hover_ = tile;
            hoverHit_ = h;
            surface_.Invalidate();
        }
        return true;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (hover_ != -1 || hoverHit_ != kGlass) {
            hover_ = -1;
            hoverHit_ = kGlass;
            tipText_.clear();
            tipRect_ = {};
            surface_.Invalidate();
        }
        return true;
    case WM_LBUTTONDOWN:
        Press(pt);
        if (!closing_)
            SetCapture(surface_.Hwnd());
        return true;
    case WM_LBUTTONUP:
        Release(pt);
        if (GetCapture() == surface_.Hwnd())
            ReleaseCapture();
        return true;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(l) != surface_.Hwnd())
            AbortActiveDrag();
        return true;
    case WM_CANCELMODE:
        if (GetCapture() == surface_.Hwnd())
            ReleaseCapture();
        AbortActiveDrag();
        return false;
    case WM_RBUTTONUP: AppMenu(pt); return true;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        const int delta = m == WM_MOUSEWHEEL ? GET_WHEEL_DELTA_WPARAM(w) : -GET_WHEEL_DELTA_WPARAM(w);
        const POINT contentPt = surface_.ScreenToContent(pt);
        const float s = surface_.Scale();
        const float cx = float(contentPt.x) / s, cy = float(contentPt.y) / s;
        if (!closing_ && cx >= catBarRect_.left && cx < catBarRect_.right && cy >= catBarRect_.top && cy < catBarRect_.bottom && ScrollCategories(delta))
            return true;
        Wheel(delta);
        return true;
    }
    case WM_KEYDOWN: return Key(w);
    case WM_CHAR:
        Type(wchar_t(w));
        result = 0;
        return true;
    case WM_IME_SETCONTEXT:
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_COMPOSITION:
    case WM_IME_ENDCOMPOSITION: return ImeMessage(m, w, l, result);
    default: return false;
    }
}

bool Launchpad::ImeMessage(UINT m, WPARAM w, LPARAM l, LRESULT& result)
{
    switch (m) {
    case WM_IME_SETCONTEXT: result = DefWindowProcW(surface_.Hwnd(), m, w, l & ~LPARAM(ISC_SHOWUICOMPOSITIONWINDOW)); return true;
    case WM_IME_STARTCOMPOSITION:
        searchFocused_ = inlineEdit_ == InlineEdit::None;
        surface_.Invalidate();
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
            searchFocused_ = inlineEdit_ == InlineEdit::None && (searchFocused_ || !composition_.empty());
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
        PlaceIme();
        result = 0;
        return true;
    default: return false;
    }
}

bool Launchpad::Key(WPARAM key)
{
    if (closing_)
        return false;
    if (inlineEdit_ != InlineEdit::None) {
        if (key == VK_ESCAPE)
            FinishInlineEdit(false);
        else if (key == VK_RETURN)
            FinishInlineEdit(true);
        else if (key == VK_BACK && !nameDraft_.empty()) {
            nameDraft_.pop_back();
            PlaceIme();
            surface_.Invalidate();
        }
        return true;
    }
    const int n = int(Shown().size());
    auto move = [&](int dx, int dy) {
        int page = page_;
        sel_ = MoveSelection(sel_, dx, dy, n, grid_.cols, grid_.rows, page);
        SetPage(page);
    };
    switch (key) {
    case VK_ESCAPE:
        if (!query_.empty()) {
            query_.clear(); // a search goes first, then the folder, then Launchpad
            composition_.clear();
            searchFocused_ = false;
            Filter();
        } else if (!openFolder_.empty()) {
            ShowFolder({});
        } else if (Picking()) {
            FinishPicking(false); // picking apps goes before Launchpad
        } else {
            Close(false);
        }
        break;
    case VK_F2: StartFolderNaming(); return true;
    case VK_LEFT: move(-1, 0); break;
    case VK_RIGHT: move(1, 0); break;
    case VK_UP: move(0, -1); break;
    case VK_DOWN: move(0, 1); break;
    case VK_PRIOR: SetPage(page_ - 1); break;
    case VK_NEXT: SetPage(page_ + 1); break;
    case VK_HOME: SetPage(0); break;
    case VK_END: SetPage(Pages() - 1); break;
    case VK_RETURN: Launch(sel_); break;
    case VK_BACK:
        if (query_.empty())
            return true;
        query_.pop_back();
        Filter();
        break;
    default: return false;
    }
    surface_.Invalidate();
    return true;
}

// Typing goes to the active inline editor (folder or category name), otherwise to the search.
void Launchpad::Type(wchar_t ch)
{
    if (closing_ || ch < 32 || ch == 127)
        return;
    if (inlineEdit_ != InlineEdit::None) {
        if (nameDraft_.size() < 40) {
            nameDraft_ += ch;
            PlaceIme();
            surface_.Invalidate();
        }
        return;
    }
    if (query_.size() >= 64)
        return;
    searchFocused_ = true;
    query_ += ch;
    Filter();
    surface_.Invalidate();
    PlaceIme();
}

void Launchpad::AbortActiveDrag()
{
    if (!down_ && !dragging_ && pressed_ == -1 && lifted_ < 0)
        return;
    CancelDrag();
    down_ = dragging_ = false;
    touchPress_ = false;
    pressed_ = -1;
    SetPage(int(std::lround(pageShown_)));
}

void Launchpad::Press(POINT pt)
{
    if (closing_)
        return;
    down_ = true;
    dragging_ = false;
    touchPress_ = surface_.TouchDown();
    downPt_ = pt;
    dragFrom_ = pageShown_;
    dragSpeed_ = 0;
    dragMs_ = ClockMs();
    lastDragX_ = float(pt.x) / surface_.Scale();
    pressed_ = HitAt(pt);
    if (inlineEdit_ != InlineEdit::None) {
        const bool insideEdit = (inlineEdit_ == InlineEdit::Folder && pressed_ == kFolderTitle) ||
                                (inlineEdit_ == InlineEdit::NewCategory && pressed_ == kCatEditBox) ||
                                (inlineEdit_ == InlineEdit::RenameCategory && pressed_ == EditCategoryHitId());
        if (!insideEdit)
            FinishInlineEdit(true);
    }
    searchFocused_ = inlineEdit_ == InlineEdit::None && (pressed_ == kSearch || pressed_ == kSearchClear);
    surface_.Invalidate();
}

void Launchpad::Drag(POINT pt)
{
    if (lifted_ >= 0) {
        MoveLifted(pt);
        return;
    }
    // A finger dragging on an icon turns pages; only mouse drag reorders icons.
    if (!touchPress_ && !dragging_ && pressed_ >= 0 && Arranging()) {
        if (std::abs(pt.x - downPt_.x) > GetSystemMetrics(SM_CXDRAG) || std::abs(pt.y - downPt_.y) > GetSystemMetrics(SM_CYDRAG)) {
            Lift();
            tipText_.clear();
            tipRect_ = {};
            if (lifted_ >= 0)
                MoveLifted(pt);
        }
        return;
    }
    const float s = surface_.Scale(), x = float(pt.x) / s, dx = float(pt.x - downPt_.x) / s;
    if (!dragging_ && std::abs(dx) < kDragStart)
        return;
    if (!dragging_) {
        dragging_ = true;
        pressed_ = -1; // a drag launches nothing and closes nothing
        hover_ = -1;
        hoverHit_ = kGlass;
        tipText_.clear();
        tipRect_ = {};
    }
    // The sheet follows the pointer; past the ends it gives only a little, as a rubber band.
    const float raw = dragFrom_ - dx / w_, end = float(Pages() - 1);
    const float held = std::clamp(raw, 0.f, end);
    pageShown_ = held + std::clamp((raw - held) * kRubber, -0.45f, 0.45f);
    const double now = ClockMs();
    if (now > dragMs_) {
        const float speed = (x - lastDragX_) / w_ / float((now - dragMs_) / 1000.0);
        dragSpeed_ = dragSpeed_ * 0.6f + speed * 0.4f; // pointer pages/s, the last moves weighing most
    }
    dragMs_ = now;
    lastDragX_ = x;
    surface_.Invalidate();
}

void Launchpad::Release(POINT pt)
{
    if (!down_)
        return;
    down_ = false;
    touchPress_ = false;
    if (lifted_ >= 0) {
        DropLifted();
        return;
    }
    const int was = pressed_;
    pressed_ = -1;
    if (dragging_) {
        dragging_ = false;
        const float moved = float(pt.x - downPt_.x) / surface_.Scale() / w_;
        const int basePage = std::clamp(int(std::lround(dragFrom_)), 0, Pages() - 1);
        SetPage(SettlePageDrag(basePage, Pages(), moved, ClockMs() - dragMs_ > 120 ? 0.f : dragSpeed_));
        pageSpeed_ = -dragSpeed_; // the glide goes on from the drag's pace
        return;
    }
    const int at = HitAt(pt);
    if (was >= 0 && at == was)
        Launch(was);
    else if (was == kSearchClear && at == kSearchClear) {
        query_.clear();
        composition_.clear();
        Filter();
    } else if (was == kFolderTitle && at == kFolderTitle && IsCustomFolder(openFolder_))
        StartFolderNaming();
    else if (was == kCatAdd && at == kCatAdd)
        StartCategoryEdit(InlineEdit::NewCategory, {});
    else if (was == kAddApps && at == kAddApps) {
        if (activeCategory_ == kAllCategoryId)
            PostAddCustomAppDialog();
        else
            StartPicking();
    } else if ((was == kPickDone || was == kPickCancel) && at == was)
        FinishPicking(was == kPickDone);
    else if (was <= kCatBase && was > kCatEditBox && at == was) {
        const int pillIdx = kCatBase - was;
        if (pillIdx == 0)
            ShowCategory(kAllCategoryId);
        else if (pillIdx - 1 >= 0 && pillIdx - 1 < int(layout_.categories.size()))
            ShowCategory(layout_.categories[size_t(pillIdx - 1)].id);
    } else if (was <= -2 && was > kCatAdd && at == was)
        SetPage(-2 - was);
    else if (was == kGlass && at == kGlass && !openFolder_.empty() && query_.empty())
        ShowFolder({}); // the empty glass around a folder's apps closes the folder
    else if (was == kGlass && at == kGlass && full_)
        Close(false); // all of the screen: its empty glass is the outside
    surface_.Invalidate();
}

void Launchpad::OutsideMouseDown(POINT screen)
{
    // A menu of Launchpad's (an app's, a category's) closes itself; the press is for it.
    if (!surface_.Visible() || closing_ || menuOpen_ || DialogOpen())
        return;
    const POINT p = surface_.ScreenToContent(screen);
    const float s = surface_.Scale(), x = float(p.x) / s, y = float(p.y) / s;
    if (x >= 0 && y >= 0 && x < w_ && y < h_)
        return;
    previous_ = nullptr; // the press puts the focus where it landed: do not take it back on close
    Close(false);
}

void Launchpad::RestoreFocusAfterMenu()
{
    menuOpen_ = false;
    if (!surface_.Visible() || closing_ || DialogOpen())
        return;
    DWORD pid = 0;
    const HWND fg = GetForegroundWindow();
    if (fg)
        GetWindowThreadProcessId(fg, &pid);
    if (!fg || pid == GetCurrentProcessId())
        SetForegroundWindow(surface_.Hwnd());
    else
        Close(false);
}

void Launchpad::OpenFolderMenu(const std::wstring& folderId, POINT screen)
{
    if (!menu || !IsCustomFolder(folderId))
        return;
    menuOpen_ = true;
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    surface_.Invalidate();
    std::vector<MenuEntry> entries = {{Tr(L"Open"), 1}, {Tr(L"Rename"), 2}, {}, {Tr(L"Ungroup folder"), 3}};
    menu->Open(
        std::move(entries), screen, MenuPlace::Below,
        [this, folderId](int cmd) {
            if (cmd == 1)
                ShowFolder(folderId);
            else if (cmd == 2) {
                ShowFolder(folderId);
                StartFolderNaming();
            } else if (cmd == 3)
                UngroupFolder(folderId);
        },
        [this] { RestoreFocusAfterMenu(); });
}

void Launchpad::OpenBackgroundMenu(POINT screen)
{
    if (!menu)
        return;
    menuOpen_ = true;
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    surface_.Invalidate();
    std::vector<MenuEntry> entries = {{Tr(L"Add app…"), 4}, {}, {Tr(L"New category"), 2}, {Tr(L"Reset default categories"), 3}};
    std::vector<std::wstring> hiddenIds;
    if (!layout_.hidden.empty()) {
        entries.push_back({});
        entries.push_back({Tr(L"Removed from Launchpad"), 0, false, false, true});
        const size_t limit = std::min<size_t>(12, layout_.hidden.size());
        for (size_t i = 0; i < limit; ++i) {
            const std::wstring& id = layout_.hidden[i];
            auto it = std::ranges::find(apps_, id, &CatalogApp::id);
            hiddenIds.push_back(id);
            entries.push_back({it != apps_.end() ? it->name : id, 100 + int(i)});
        }
        entries.push_back({});
        entries.push_back({Tr(L"Restore all removed apps"), 1});
    }
    menu->Open(
        std::move(entries), screen, MenuPlace::Below,
        [this, hiddenIds = std::move(hiddenIds)](int cmd) {
            if (cmd == 1)
                RestoreAllHidden();
            else if (cmd == 2)
                StartCategoryEdit(InlineEdit::NewCategory, {});
            else if (cmd == 3)
                ResetDefaultCategories();
            else if (cmd == 4)
                PostAddCustomAppDialog();
            else if (cmd >= 100 && size_t(cmd - 100) < hiddenIds.size())
                RestoreApp(hiddenIds[size_t(cmd - 100)]);
        },
        [this] { RestoreFocusAfterMenu(); });
}

void Launchpad::AppMenu(POINT pt)
{
    if (Picking())
        return; // choosing apps: a press ticks, nothing else
    const int at = closing_ || down_ || lifted_ >= 0 ? kGlass : HitAt(pt);
    const POINT screen = surface_.ContentToScreen(pt);
    if (at <= kCatBase && at > kCatEditBox) {
        if (!closing_ && !down_ && lifted_ < 0 && query_.empty() && openFolder_.empty()) {
            const int pillIdx = kCatBase - at;
            if (pillIdx == 0)
                OpenCategoryMenu(-1, screen);
            else if (pillIdx - 1 >= 0 && pillIdx - 1 < int(layout_.categories.size()))
                OpenCategoryMenu(pillIdx - 1, screen);
        }
        return;
    }
    if (at == kGlass) {
        if (!closing_ && !down_ && lifted_ < 0 && query_.empty() && openFolder_.empty())
            OpenBackgroundMenu(screen);
        return;
    }
    if (at < 0 || size_t(at) >= Shown().size())
        return;
    const CatalogApp app = Shown()[size_t(at)];
    if (IsCustomFolder(app.id)) {
        OpenFolderMenu(app.id, screen);
        return;
    }
    if (FolderApps(app.id) != nullptr || !onAppMenu)
        return;
    std::vector<AppMenuExtra> extras;
    if (IsCustomFolder(openFolder_))
        extras.push_back({Tr(L"Remove from folder"), [this, f = openFolder_, id = app.id] { RemoveAppFromFolder(f, id); }, true, true});
    if (activeCategory_ != kAllCategoryId)
        extras.push_back(
            {Tr(L"Remove from this category"), [this, cid = activeCategory_, id = app.id] { RemoveAppFromCategory(cid, id); }, extras.empty(), true});
    bool addedCatHeaderSep = false;
    for (const LaunchpadCategory& cat : layout_.categories) {
        if (cat.id == activeCategory_ || AppInLaunchpadCategory(app, StartFolderFor(app.id), cat))
            continue;
        const std::wstring catTitle = CategoryTitle(cat);
        const bool sep = !addedCatHeaderSep && (extras.empty() || activeCategory_ != kAllCategoryId || IsCustomFolder(openFolder_));
        addedCatHeaderSep = true;
        extras.push_back({TrFormat(L"Add to %s", catTitle.c_str()), [this, cid = cat.id, id = app.id] { AddAppToCategory(cid, id); }, sep, true});
    }
    extras.push_back({Tr(L"Remove from Launchpad"), [this, app] { HideApp(app); }, true, true});
    menuOpen_ = true;
    hover_ = -1;
    hoverHit_ = kGlass;
    tipText_.clear();
    tipRect_ = {};
    surface_.Invalidate();
    onAppMenu(
        app, screen,
        [this](bool picked) {
            menuOpen_ = false;
            if (!surface_.Visible() || closing_)
                return;
            // Back to Launchpad, unless a row was picked or the click that closed the menu went elsewhere.
            DWORD pid = 0;
            const HWND fg = GetForegroundWindow();
            if (fg)
                GetWindowThreadProcessId(fg, &pid);
            if (!picked && (!fg || pid == GetCurrentProcessId()))
                SetForegroundWindow(surface_.Hwnd());
            else
                Close(false);
        },
        std::move(extras));
}

void Launchpad::Wheel(int delta)
{
    if (closing_)
        return;
    wheel_ += delta;
    // A notch is a page; precision touchpads add up to one.
    while (wheel_ >= WHEEL_DELTA) {
        wheel_ -= WHEEL_DELTA;
        hover_ = -1;
        hoverHit_ = kGlass;
        tipText_.clear();
        tipRect_ = {};
        SetPage(page_ - 1);
        if (lifted_ >= 0)
            UpdateDragTarget();
    }
    while (wheel_ <= -WHEEL_DELTA) {
        wheel_ += WHEEL_DELTA;
        hover_ = -1;
        hoverHit_ = kGlass;
        tipText_.clear();
        tipRect_ = {};
        SetPage(page_ + 1);
        if (lifted_ >= 0)
            UpdateDragTarget();
    }
}

// What is under a content point (px): a tile's index, kSearch, -2 - n for page dot n, or kGlass.
int Launchpad::HitAt(POINT pt) const
{
    const float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s;
    for (const auto& hit : hits_)
        if (x >= hit.rect.left && x < hit.rect.right && y >= hit.rect.top && y < hit.rect.bottom)
            return hit.index;
    return kGlass;
}

void Launchpad::SetPage(int page)
{
    const int next = std::clamp(page, 0, Pages() - 1);
    if (next != page_) {
        page_ = next;
        sel_ = SelectionOnPage(sel_, Shown().size(), page_, grid_.perPage);
        hover_ = -1;
        hoverHit_ = kGlass;
        tipText_.clear();
        tipRect_ = {};
        UpdatePageTargets(true);
    }
    surface_.Invalidate();
}

void Launchpad::Launch(int index)
{
    if (index < 0 || size_t(index) >= Shown().size())
        return;
    const CatalogApp app = Shown()[size_t(index)];
    if (FolderApps(app.id) != nullptr) {
        ShowFolder(app.id);
        return;
    }
    if (Picking()) {
        TogglePicked(app.id);
        return;
    }
    Close(true);
    AppCatalog::Launch(app);
}

// The IME's composition window under the search field's text.
void Launchpad::PlaceIme()
{
    const HWND hwnd = surface_.Hwnd();
    if (HIMC imc = ImmGetContext(hwnd)) {
        RECT win{};
        GetWindowRect(hwnd, &win);
        const RECT content = surface_.Rect();
        const bool editing = inlineEdit_ != InlineEdit::None;
        const D2D1_RECT_F field = inlineEdit_ == InlineEdit::Folder ? folderTitleRect_ : editing ? catEditRect_ : SearchRect();
        const float s = surface_.Scale();
        const float x = editing ? (field.left + field.right) * 0.5f : caretX_ > 0 ? caretX_ : field.left + 36;
        const float y = field.bottom + 4;
        const POINT pos{content.left - win.left + LONG(x * s), content.top - win.top + LONG(y * s)};
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos = pos;
        ImmSetCompositionWindow(imc, &cf);
        CANDIDATEFORM cand{0, CFS_CANDIDATEPOS, pos, {}};
        ImmSetCandidateWindow(imc, &cand);
        ImmReleaseContext(hwnd, imc);
    }
}

void Launchpad::PostAddCustomAppDialog()
{
    if (surface_.Hwnd())
        PostMessageW(surface_.Hwnd(), kAddAppMsg, 0, 0);
}

std::vector<std::wstring> Launchpad::BrowseCustomAppPaths(bool& foreignForeground)
{
    foreignForeground = false;
    struct DialogScope {
        std::shared_ptr<bool> open;
        std::shared_ptr<bool> alive;
        HWND hwnd;
        bool& foreign;
        explicit DialogScope(std::shared_ptr<bool> o, std::shared_ptr<bool> a, HWND h, bool& f) : open(std::move(o)), alive(std::move(a)), hwnd(h), foreign(f)
        {
            if (open)
                *open = true;
            if (hwnd && IsWindow(hwnd))
                SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        ~DialogScope()
        {
            if (open)
                *open = false;
            if (!alive || !*alive || !hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd))
                return;
            DWORD fgPid = 0;
            const HWND fg = GetForegroundWindow();
            if (fg)
                GetWindowThreadProcessId(fg, &fgPid);
            if (fg && fgPid != GetCurrentProcessId()) {
                foreign = true;
                return;
            }
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (!SetForegroundWindow(hwnd) || GetForegroundWindow() != hwnd)
                SwitchToThisWindow(hwnd, TRUE);
        }
        DialogScope(const DialogScope&) = delete;
        DialogScope& operator=(const DialogScope&) = delete;
    };

    std::vector<std::wstring> selectedPaths;
    const DialogScope guard{dialogState_, alive_, surface_.Hwnd(), foreignForeground};
    winrt::com_ptr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.put()))))
        return selectedPaths;
    FILEOPENDIALOGOPTIONS opts = 0;
    dialog->GetOptions(&opts);
    dialog->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_NODEREFERENCELINKS | FOS_NOCHANGEDIR | FOS_ALLOWMULTISELECT);
    dialog->SetTitle(Tr(L"Add apps"));
    const COMDLG_FILTERSPEC filters[] = {{Tr(L"Apps"), L"*.exe;*.lnk;*.bat;*.cmd;*.msc;*.appref-ms"}};
    dialog->SetFileTypes(1, filters);
    if (FAILED(dialog->Show(surface_.Hwnd())))
        return selectedPaths;
    winrt::com_ptr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(dialog->GetResults(items.put())) || !items || FAILED(items->GetCount(&count)))
        return selectedPaths;
    for (DWORD i = 0; i < count; ++i) {
        winrt::com_ptr<IShellItem> item;
        PWSTR path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, item.put())) && item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path && *path)
            selectedPaths.emplace_back(path);
        if (path)
            CoTaskMemFree(path);
    }
    return selectedPaths;
}

void Launchpad::CommitCustomApps(const std::vector<std::wstring>& selectedPaths)
{
    std::vector<CatalogApp> launchableCatalog = catalog_.Apps();
    std::erase_if(launchableCatalog, [](const CatalogApp& a) { return !AppCatalog::IsLaunchable(a); });
    std::wstring lastAddedId;
    bool changed = false;
    bool categoryChanged = false;
    for (const std::wstring& path : selectedPaths) {
        const DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
            continue;
        changed |= std::erase_if(layout_.hidden, [&](const std::wstring& hiddenId) { return SameLaunchpadId(hiddenId, path); }) > 0;
        std::wstring appId = path;
        const auto existingCatalog = std::ranges::find_if(launchableCatalog, [&](const CatalogApp& a) { return SameLaunchpadId(a.id, path); });
        const auto existingCustom = std::ranges::find_if(layout_.customApps, [&](const LaunchpadCustomApp& c) { return SameLaunchpadId(c.path, path); });
        if (existingCatalog != launchableCatalog.end()) {
            appId = existingCatalog->id;
        } else if (existingCustom != layout_.customApps.end()) {
            appId = existingCustom->path;
        } else {
            if (layout_.customApps.size() >= 256)
                break;
            const CatalogApp custom = BuildCustomCatalogApp(path);
            const std::wstring savedTarget = (!custom.target.empty() && !SameLaunchpadId(custom.target, custom.id)) ? custom.target : std::wstring{};
            layout_.customApps.push_back({custom.id, custom.name, savedTarget, custom.args, custom.aumid, custom.workDir});
            appId = custom.id;
            changed = true;
        }
        if (activeCategory_ != kAllCategoryId && ActiveCategory()) {
            AddAppToCategory(activeCategory_, appId, false);
            categoryChanged = changed = true;
        }
        const bool inFolders = std::ranges::any_of(layout_.folders, [&](const LaunchpadFolder& f) {
            return std::ranges::any_of(f.apps, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); });
        });
        if (!layout_.order.empty() && !inFolders && std::ranges::none_of(layout_.order, [&](const std::wstring& id) { return SameLaunchpadId(id, appId); })) {
            layout_.order.push_back(appId);
            changed = true;
        }
        lastAddedId = std::move(appId);
    }
    if (!changed && lastAddedId.empty())
        return;
    if (changed) {
        SaveLayout(categoryChanged);
        apps_ = LaunchableApps();
        Split();
        if (!openFolder_.empty() && (!FolderApps(openFolder_) || FolderApps(openFolder_)->empty()))
            openFolder_.clear();
        if (!query_.empty())
            Filter();
    }
    if (!lastAddedId.empty() && query_.empty() && openFolder_.empty()) {
        const auto it = std::ranges::find_if(tiles_, [&](const CatalogApp& a) { return SameLaunchpadId(a.id, lastAddedId); });
        if (it != tiles_.end())
            page_ = std::clamp(int(it - tiles_.begin()) / std::max(1, grid_.perPage), 0, Pages() - 1);
    } else {
        page_ = std::clamp(page_, 0, Pages() - 1);
    }
    pageShown_ = float(page_);
    pageSpeed_ = 0;
    UpdatePageTargets(true);
    surface_.Invalidate();
}

void Launchpad::AddCustomAppFromExplorer()
{
    if (closing_ || DialogOpen() || !surface_.Visible())
        return;
    const std::shared_ptr<bool> alive = alive_;
    bool foreignForeground = false;
    const std::vector<std::wstring> selectedPaths = BrowseCustomAppPaths(foreignForeground);
    if (!*alive)
        return;
    if (!selectedPaths.empty() && surface_.Visible() && !closing_)
        CommitCustomApps(selectedPaths);
    if (foreignForeground && surface_.Visible() && !closing_)
        Close(false);
}

} // namespace atrium
