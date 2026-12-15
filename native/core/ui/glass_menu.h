// Atrium's context menus (D41): a short list on a piece of the bar's glass,
// in place of the system's menus. One at a time; it pops out of the point it
// was opened at, closes on a pick, Esc or a click elsewhere, and reports the
// pick afterwards. Rows: text, an optional icon or check mark, disabled
// rows, a header (an app's name) and separators.
#pragma once

#include "motion.h"
#include "ui/kit.h"
#include "ui/surface.h"

#include <dwrite.h>
#include <winrt/base.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace atrium {

struct MenuEntry {
    std::wstring text; // empty: a separator
    int id = 0;
    bool checked = false;
    bool disabled = false;
    bool header = false; // a title row (not a choice)
    IconImage icon;
};

struct AppMenuExtra {
    std::wstring label;
    std::function<void()> run;
    bool separatorBefore = false;
    bool keepOpen = false;
};

// Where the menu goes relative to the point it opens at (screen px): below,
// above, right or left of it, or centred along the bar's axis. It stays on the work area.
enum class MenuPlace { Below, BelowCentered, Above, AboveCentered, Right, RightCentered, Left, LeftCentered };

class GlassMenu {
public:
    explicit GlassMenu(HINSTANCE instance);

    // onPick runs after the menu closed, with the chosen entry's id; onClosed
    // runs when it closes either way (after onPick).
    void Open(std::vector<MenuEntry> entries, POINT at, MenuPlace place, std::function<void(int)> onPick, std::function<void()> onClosed = nullptr);
    // Updates an open menu's entries in place without replaying the popup animation.
    // Returns false if closed, replaced, or while a button press is in flight.
    bool UpdateEntries(uint64_t expectedSessionGen, std::vector<MenuEntry> entries);
    void Close();
    bool Visible() const { return surface_.Visible(); }
    HWND Hwnd() const { return surface_.Hwnd(); }
    uint64_t SessionGen() const { return sessionGen_; }
    bool Pressed() const { return pressed_ >= 0; }

private:
    void Paint(Canvas& c);
    bool Message(UINT m, WPARAM w, LPARAM l, LRESULT& result);
    int RowAtDip(float x, float y) const;
    int RowAt(POINT pt) const; // entry index, -1 for none
    void Move(int step);           // keyboard selection
    void Pick(int index);
    void RebuildRows(float widthDip);
    RECT ComputeRect(POINT at, MenuPlace place, D2D1_SIZE_F size, float scale) const;
    D2D1_SIZE_F Size(float scale) const;

    Surface surface_;
    mutable winrt::com_ptr<IDWriteFactory> dwrite_;
    std::vector<MenuEntry> entries_;
    std::vector<D2D1_RECT_F> rows_; // DIP, by entry
    std::function<void(int)> onPick_;
    std::function<void()> onClosed_;
    POINT anchor_{};
    MenuPlace place_ = MenuPlace::Below;
    uint64_t sessionGen_ = 0;
    int hover_ = -1, pressed_ = -1;
    float scroll_ = 0, contentH_ = 0, viewH_ = 0; // DIP: a menu taller than the work area scrolls
    bool tracking_ = false, icons_ = false, checks_ = false;
    kit::States states_;
};

} // namespace atrium
