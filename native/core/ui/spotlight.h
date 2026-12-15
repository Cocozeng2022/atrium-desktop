// Spotlight, as on macOS: a field of the bar's glass a fifth of the way down the display under the pointer
// (Alt+Space, or the menu bar's magnifier). Typing finds the apps, Windows' settings and tools (the start
// menu's catalog) at once and the files and folders whose names match (shell/file_search.h: every local
// drive with the enhanced search service, else the user's own folders); the glass grows down to the
// results, in sections (the top hit, apps, settings, folders, files) with a last row that carries the
// search on in File Explorer. Arithmetic and unit conversions are answered above them (shell/
// quick_answer.h), Enter copying the answer. The buttons at the field's end (Ctrl+1..3, Tab) narrow the
// search to apps, files or settings, as macOS's do. The arrows pick a row, Enter opens it, Ctrl+Enter
// shows a file in its folder, Esc clears the field and then closes; a click opens a row, a press outside
// closes.
#pragma once

#include "icon_image.h"
#include "motion.h"
#include "shell/app_catalog.h"
#include "shell/file_search.h"
#include "shell/quick_answer.h"
#include "ui/kit.h"
#include "ui/surface.h"

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace atrium {

class Spotlight {
public:
    Spotlight(HINSTANCE instance, AppCatalog& catalog);
    ~Spotlight();
    Spotlight(const Spotlight&) = delete;
    Spotlight& operator=(const Spotlight&) = delete;

    // On the display of `work` (its work area, screen px); previous: where the focus goes back when
    // closed without opening anything.
    void Open(RECT work, HWND previous);
    void Toggle(RECT work, HWND previous);
    void Close();
    bool Visible() const { return surface_.Visible(); }
    ULONGLONG LastClosed() const { return lastClosed_; }
    void SetRadius(float dip) { radius_ = dip; }
    void Refresh(); // the catalog changed: the apps, an icon
    std::function<void()> onEnhance; // the hint under the files: the settings' Spotlight page

    enum class Kind { App, Setting, Folder, File, ShowAll, Enhance, Answer };
    enum class Scope { All, Apps, Files, Settings }; // what the field searches (the buttons at its end)
    struct Result {
        Kind kind = Kind::App;
        std::wstring title, detail; // detail: a file's folder
        CatalogApp app;             // App, Setting
        std::wstring path;          // Folder, File
    };
    struct Row {
        bool header = false;
        std::wstring text;
        std::wstring actionText; // right-aligned expand/collapse label on a header
        int result = -1;         // into results_
        uint8_t section = 0;     // non-zero when header toggles section expansion
        D2D1_RECT_F actionRect{};
    };

private:
    static constexpr UINT_PTR kCaretTimer = 0x5350, kQueryTimer = 0x5351, kCloseTimer = 0x5352, kScrollFadeTimer = 0x5353;
    static constexpr UINT kOutsideClickMsg = WM_APP + 0x53; // a button pressed anywhere (KeyboardHook's mouse watcher)
    static constexpr UINT kIconMsg = WM_APP + 0x54;         // wake when iconResults_ is non-empty
    static constexpr UINT kFilesMsg = WM_APP + 0x55;        // wParam: a file search's id (FileSearch)

    struct IconJob {
        std::wstring path;
        int px = 0;
    };
    struct IconRead {
        std::wstring path;
        int px = 0;
        IconImage image;
    };
    struct CachedFileIcon {
        IconImage image;
        int px = 0;
    };

    void Paint(Canvas& c);
    void PaintField(Canvas& c, const Theme& t);
    void PaintRows(Canvas& c, const Theme& t);
    void PaintHeaderRow(Canvas& c, const Theme& t, size_t index, Row& row, float y, float plateR);
    void PaintResultRow(Canvas& c, const Theme& t, size_t index, const Row& row, float y, float plateR);
    void PaintScrollbar(Canvas& c, const Theme& t);
    void PaintFooter(Canvas& c, const Theme& t);
    void PaintIcon(Canvas& c, const Theme& t, const Result& r, D2D1_RECT_F at);
    void PaintRowBody(Canvas& c, const Theme& t, const Result& r, D2D1_RECT_F at, D2D1_COLOR_F ink, D2D1_COLOR_F sub, bool picked);
    bool Message(UINT m, WPARAM w, LPARAM l, LRESULT& result);
    bool OnTimer(WPARAM id);
    void OnMouseMove(POINT pt);
    void OnMouseDown(POINT pt);
    bool ImeMessage(UINT m, WPARAM w, LPARAM l, LRESULT& result);
    bool Key(WPARAM key);
    void Type(wchar_t ch);
    void SetQuery(std::wstring query);
    void Search();          // the catalog's matches now, the files' after a pause in the typing
    void AskFiles();
    void SetScope(Scope scope); // that one, or all again when it already is
    D2D1_RECT_F ScopeButton(int i) const; // i: Apps, Files, Settings less one
    int ScopeAt(POINT pt) const;
    bool OnClear(POINT pt) const;
    void PaintScopes(Canvas& c, const Theme& t);
    void CopyAnswer(const std::wstring& value);
    void OnFiles(uint32_t id);
    void BuildRows();
    void SelectFirst(const std::wstring& wasKey);
    void AddAnswers();
    const Result* TopHit(const std::vector<const Result*>& apps, const std::vector<const Result*>& settings) const;
    void AddSection(const wchar_t* title, uint8_t section, const std::vector<const Result*>& list, size_t max, const Result* top, bool moreBeyondLoaded);
    void ToggleSection(uint8_t section);
    int HeaderActionAt(POINT pt) const;
    std::wstring RowKey(int row) const; // what a row opens (an app's id, a path), empty for a header
    void Select(int row);   // a result's row (headers skipped), kept in view
    void Move(int delta);
    void OpenRow(int row, bool reveal);
    int RowAt(POINT pt) const;
    float ContentHeight() const;
    float ViewHeight() const;
    float MaxScroll() const;
    bool ScrollbarThumbRect(float& trackTop, float& trackBottom, float& thumbTop, float& thumbH) const;
    bool OnScrollbar(POINT pt) const;
    void NoteScrollActivity(double durationMs = 950.0);
    void DragScrollTo(float dipY);
    // Where a result is on disk (a file, a folder, an app's program or shortcut); empty when nowhere (a
    // packaged app, a setting). Such a row has a button at its end that shows it in File Explorer.
    static std::wstring LocationOf(const Result& r);
    D2D1_RECT_F RevealButton(float rowTop) const;
    bool OnReveal(POINT pt, int row) const;
    void OutsideMouseDown(POINT screen);
    void Finish();
    void PlaceIme();
    float TargetHeight() const;
    float ListTop() const;
    float ListBottom() const;
    float FooterHeight() const;
    float PlateRight() const;
    void Publish(); // the glass's shape and the window's region, at the height shown
    void IconWorker();
    void WantIcon(const std::wstring& path);
    void OnIconsReady();
    void QueueReveal(std::wstring path);

    Surface surface_;
    AppCatalog& catalog_;
    HWND previous_ = nullptr;
    float radius_ = 24, w_ = 0, maxH_ = 0, maxListH_ = 600;
    float shownH_ = 0;      // the glass's height, following TargetHeight
    double lastPaint_ = 0;
    std::unique_ptr<filesearch::FileSearch> fileSearch_; // started at the first opening
    uint32_t fileQuery_ = 0;                             // the search whose answer is wanted
    bool closing_ = false, opened_ = false;
    ULONGLONG lastClosed_ = 0;
    std::wstring query_, composition_;
    float caretX_ = 0;
    std::optional<D2D1_RECT_F> clearRect_;
    bool clearHover_ = false;
    std::vector<Result> results_;
    std::vector<Result> apps_, files_; // the catalog's matches, the files' (for query_)
    uint64_t fileTotalMatches_ = 0;    // total hits reported by indexer for query_
    uint8_t expandedSections_ = 0;     // bitmask of sections expanded inline in All scope
    std::vector<quick::Answer> answers_; // the sum or the conversions query_ asks for
    Scope scope_ = Scope::All;
    int scopeHover_ = -1;
    std::vector<Row> rows_;
    int sel_ = -1, hover_ = -1, headerActionHover_ = -1;
    bool revealHover_ = false; // the pointer is on hover_'s reveal button
    float scroll_ = 0, scrollTarget_ = 0;
    double scrollActiveUntil_ = 0;
    bool scrollHover_ = false, scrollDragging_ = false;
    float scrollDragOffset_ = 0;
    motion::Follow scrollBarVis_;
    bool tracking_ = false;
    int mouseWatcherToken_ = 0;
    int iconPx_ = 0;
    std::vector<std::pair<std::wstring, int>> visibleIcons_;
    kit::States states_;
    // File icons and Explorer reveals, run off the UI thread.
    std::map<std::wstring, CachedFileIcon> fileIcons_;
    std::mutex iconMu_;
    std::condition_variable iconCv_;
    std::deque<IconJob> iconJobs_;
    std::deque<IconRead> iconResults_;
    std::deque<std::wstring> revealJobs_;
    bool iconStop_ = false;
    std::thread iconThread_;
};

} // namespace atrium
