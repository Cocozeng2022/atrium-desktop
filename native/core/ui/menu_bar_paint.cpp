#include "ui/menu_bar.h"

#include "localization.h"
#include "log.h"
#include "render/ime_glyph_data.h"
#include "render/ui_font.h"
#include "render/wifi_glyph.h"
#include "shell/tray_model.h"
#include "ui/popup_theme.h"
#include "ui/widget_faces.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace atrium {

namespace {

constexpr UINT_PTR kTipTimer = 0x4D33;
constexpr UINT kTipDelayMs = UINT(design::kControlTooltipDelay);

constexpr DWORD ArgbToAbgr(unsigned c) { return (c & 0xFF00FF00u) | ((c & 0x00FF0000u) >> 16) | ((c & 0x000000FFu) << 16); }

D2D1_COLOR_F Rgba(uint32_t rgb, float a) { return D2D1::ColorF(rgb, a); }

bool SameTraySlotBinding(const TrayIcon* a, const TrayIcon* b)
{
    if (!a || !b)
        return a == b;
    return a->hostKey == b->hostKey && a->recordId == b->recordId && a->pid == b->pid;
}

std::wstring Degrees(float t) { return std::to_wstring(int(std::lround(t))) + L"°"; }

std::wstring Percent(const SystemStatus& s) { return s.batteryPercent < 0 ? std::wstring() : std::to_wstring(s.batteryPercent) + L"%"; }

std::wstring FormatNetRate(double bps)
{
    wchar_t b[24] = {};
    const double v = std::max(0.0, bps);
    if (v < 1024.0) {
        swprintf_s(b, L"%d B/s", int(std::lround(v)));
    } else if (v < 1024.0 * 1024.0) {
        const double kb = v / 1024.0;
        swprintf_s(b, kb >= 100.0 ? L"%.0f KB/s" : L"%.1f KB/s", kb);
    } else if (v < 1024.0 * 1024.0 * 1024.0) {
        const double mb = v / (1024.0 * 1024.0);
        swprintf_s(b, mb >= 100.0 ? L"%.0f MB/s" : L"%.1f MB/s", mb);
    } else {
        const double gb = v / (1024.0 * 1024.0 * 1024.0);
        swprintf_s(b, gb >= 100.0 ? L"%.0f GB/s" : L"%.1f GB/s", gb);
    }
    return b;
}

// The network speed's arrows (Canvas::Arrow) beside the Body text.
constexpr float kArrowW = Canvas::ArrowWidth(design::kTypeBody);

// `icon` at the small size with its ink centred on (cx, the datum): the entries are spaced by ink, not by the grid.
void PaintIcon(Canvas& c, Icon icon, float cx, D2D1_COLOR_F ink)
{
    constexpr float kHalf = design::kIconSmBox / 2;
    const D2D1_RECT_F r = IconInk(icon, kIconSm);
    const float x = cx - (r.left + r.right) / 2, y = design::kMenuBarDatum - (r.top + r.bottom) / 2;
    c.Icon(icon, D2D1::RectF(x - kHalf, y - kHalf, x + kHalf, y + kHalf), kIconSm, ink);
}

// 中 spans 0.92 em (ime_glyph_data.h): every input method's letter at the em that fills the square.
constexpr float kImeEm = design::kIconSmSquare / 0.92f;

// The marks' ink widths, by which the entries are spaced (DESIGN.md §11: the visible gap is 16 everywhere).
// The icons' come from their paths (IconInk); the Wi-Fi fan is 1.33 radii; the bars and the control centre's
// hollow switches take the live area's width and the square's height.
constexpr float InkWidth(Icon icon)
{
    const D2D1_RECT_F r = IconInk(icon, kIconSm);
    return r.right - r.left;
}
constexpr float kFanInk = 1.33f * design::kIconSmShort;
constexpr float kBarsInk = design::kIconSmLive, kControlInk = design::kIconSmLive, kControlInkH = design::kIconSmSquare, kWeatherInk = design::kIconSmCircle;

// The widest input method letter: the entry keeps its width whichever is shown.
float ImeInk()
{
    float widest = 0;
    for (const wchar_t* letter : {L"\u4E2D", L"\u3042", L"\uAC00", L"A", L"a"})
        if (const auto* g = ime_glyph::Find(letter)) {
            float lo = 0, hi = 0;
            for (const auto& p : g->cmds)
                for (const float x : {p.x1, p.x2, p.x3})
                    lo = std::min(lo, x), hi = std::max(hi, x);
            widest = std::max(widest, hi - lo);
        }
    return widest * kImeEm;
}

std::wstring SlotKey(size_t slot) { return L"menubar-mask|" + std::to_wstring(slot); }

// FillOpacityMask samples linearly. Average larger sources first, or one-pixel strokes
// and gaps in small tray logos can disappear entirely at 100% scaling.
IconImage ReduceMask(const IconImage& mask, float sizePx)
{
    const int step = std::max(1, int(std::lround(std::max(mask.width, mask.height) / sizePx)));
    if (step == 1)
        return mask;
    const int w = (mask.width + step - 1) / step, h = (mask.height + step - 1) / step;
    std::vector<uint8_t> data(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int sum = 0;
            const int endY = std::min((y + 1) * step, mask.height), endX = std::min((x + 1) * step, mask.width);
            for (int j = y * step; j < endY; ++j)
                for (int i = x * step; i < endX; ++i)
                    sum += mask.Bytes()[(size_t(j) * mask.width + i) * 4 + 3];
            data[(size_t(y) * w + x) * 4 + 3] = uint8_t(sum / (step * step));
        }
    return IconImage(w, h, std::move(data));
}

// Measure the visible pixels and use the same bounds for painting, without losing RGB.
IconImage TrimColor(const IconImage& source)
{
    int l = source.width, t = source.height, r = 0, b = 0;
    for (int y = 0; y < source.height; ++y)
        for (int x = 0; x < source.width; ++x) {
            if (source.Bytes()[(size_t(y) * source.width + x) * 4 + 3] < 64)
                continue;
            l = std::min(l, x);
            t = std::min(t, y);
            r = std::max(r, x + 1);
            b = std::max(b, y + 1);
        }
    if (l >= r || t >= b || (r - l == source.width && b - t == source.height))
        return source;
    const size_t stride = size_t(r - l) * 4;
    std::vector<uint8_t> pixels(stride * (b - t));
    for (int y = t; y < b; ++y)
        std::copy_n(source.Data() + (size_t(y) * source.width + l) * 4, stride, pixels.data() + (y - t) * stride);
    return IconImage(r - l, b - t, std::move(pixels));
}
// Only adapt single-tone artwork in colour mode. Even a small coloured status mark matters.
bool IsPlainGlyph(const IconImage& icon)
{
    bool light = true, dark = true;
    const auto& pixels = icon.Bytes();
    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const int a = pixels[i + 3];
        if (a < 64)
            continue;
        const int lo = std::min({pixels[i], pixels[i + 1], pixels[i + 2]});
        const int hi = std::max({pixels[i], pixels[i + 1], pixels[i + 2]});
        light &= lo * 5 >= a * 4;
        dark &= hi * 5 <= a;
        if ((!light && !dark) || (hi - lo) * 8 > a)
            return false;
    }
    return true;
}

std::wstring TrimTipText(std::wstring_view s)
{
    const size_t first = s.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos)
        return {};
    const size_t last = s.find_last_not_of(L" \t\r\n");
    return std::wstring(s.substr(first, last - first + 1));
}

// SetWindowCompositionAttribute's accent (user32, no header): the acrylic blur behind the window.
struct AccentPolicy {
    int state;
    int flags;
    DWORD color; // AABBGGRR
    int animation;
};
struct CompositionData {
    DWORD attribute;
    PVOID data;
    SIZE_T size;
};
constexpr DWORD kAccentPolicy = 19;
constexpr int kAccentDisabled = 0, kAccentAcrylic = 4;

void SetAccent(HWND hwnd, int state, DWORD color)
{
    using Fn = BOOL(WINAPI*)(HWND, CompositionData*);
    static auto fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    if (!fn)
        return;
    AccentPolicy accent{state, 2, color, 0};
    CompositionData data{kAccentPolicy, &accent, sizeof(accent)};
    fn(hwnd, &data);
}

} // namespace

// Light and dark: the system's acrylic, tinted as macOS's bar; transparent: nothing behind the ink, but
// an invisible piece of the bar's glass, through which its render thread measures what is behind it
// region by region (WM_GLASS_INK), as for the popups: the ink follows it.
void MenuBar::ApplyBackdrop()
{
    const MenuBarStyle look = Look();
    const bool transparent = look == MenuBarStyle::Transparent;
    surface_.SetGlassless(!transparent);
    if (transparent) {
        ShapeDip measure{D2D1::RectF(0, 0, float(rect_.right - rect_.left) / scale_, kHeight), 0};
        measure.fade = 1;
        surface_.SetShapes({measure});
    }
    switch (look) {
    case MenuBarStyle::Light:
    case MenuBarStyle::System: SetAccent(surface_.Hwnd(), kAccentAcrylic, ArgbToAbgr(design::kColorAcrylic.light)); break;
    case MenuBarStyle::Dark: SetAccent(surface_.Hwnd(), kAccentAcrylic, ArgbToAbgr(design::kColorAcrylic.dark)); break;
    case MenuBarStyle::Transparent: SetAccent(surface_.Hwnd(), kAccentDisabled, 0); break;
    }
}

// The advance, as the entries are spaced by: tabular digits keep a changing number's width.
float MenuBar::TextWidth(const std::wstring& s, bool bold) const
{
    if (!dwrite_ || s.empty())
        return 0;
    return MeasureUiText(dwrite_.get(), s, kTextPx * scale_, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM) / scale_;
}

std::wstring MenuBar::Clock() const
{
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t date[64]{}, time[32]{};
    if (LanguageIsEnglish()) {
        GetDateFormatEx(L"en-US", 0, &st, L"ddd MMM d", date, int(std::size(date)), nullptr);
        // English words, but the user's own clock: 24-hour when their short time format is.
        wchar_t pattern[80]{};
        const bool hours24 =
            GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SSHORTTIME, pattern, int(std::size(pattern))) > 0 && wcschr(pattern, L'H') != nullptr;
        GetTimeFormatEx(L"en-US", TIME_NOSECONDS, &st, hours24 ? L"HH:mm" : nullptr, time, int(std::size(time)));
    } else {
        GetDateFormatEx(L"zh-CN", 0, &st, L"M月d日 ddd", date, int(std::size(date)), nullptr);
        GetTimeFormatEx(L"zh-CN", 0, &st, L"HH:mm", time, int(std::size(time)));
    }
    return std::wstring(date) + L"  " + time;
}

RECT MenuBar::EntryRect(const std::wstring& key) const
{
    for (const Item& it : items_)
        if (it.key == key)
            return RECT{rect_.left + LONG(std::lround(it.left * scale_)), rect_.top, rect_.left + LONG(std::lround(it.right * scale_)), rect_.bottom};
    return RECT{};
}

int MenuBar::ItemAt(POINT px) const
{
    // The outermost entries reach the screen's edges (Fitts): kEdge counts as theirs.
    const float w = float(rect_.right - rect_.left) / scale_;
    const float x = std::clamp(float(px.x) / scale_, kEdge, w - kEdge - 0.01f), y = float(px.y) / scale_;
    if (y < 0 || y > kHeight)
        return -1;
    for (size_t i = 0; i < items_.size(); ++i)
        if (x >= items_[i].left && x < items_[i].right) {
            const auto& k = items_[i].key;
            return (k == L"#battery" || k == L"#sysmon") ? -1 : int(i); // display-only status entries
        }
    return -1;
}

bool MenuBar::SyncAppSlots()
{
    std::vector<AppSlot> next;
    next.reserve(apps_.size());
    for (size_t i = 0; i < apps_.size(); ++i) {
        std::vector<std::shared_ptr<const TrayIcon>> icons;
        if (i < appIds_.size() && trayIconsFor)
            icons = trayIconsFor(appIds_[i].first, appIds_[i].second);
        else if (i < appIds_.size() && trayIconFor) {
            if (auto one = trayIconFor(appIds_[i].first, appIds_[i].second))
                icons.push_back(std::move(one));
        }
        if (icons.empty()) {
            next.push_back({i, nullptr});
        } else {
            for (auto& icon : icons)
                next.push_back({i, std::move(icon)});
        }
    }
    const bool changed = next.size() != appSlots_.size() || !std::equal(next.begin(), next.end(), appSlots_.begin(), [](const AppSlot& a, const AppSlot& b) {
                             return a.appIndex == b.appIndex && SameTraySlotBinding(a.tray.get(), b.tray.get());
                         });
    appSlots_ = std::move(next);
    for (size_t i = appSlots_.size(); i < slotBitmapCache_.size(); ++i)
        surface_.ForgetImage(SlotKey(i));
    slotBitmapCache_.resize(appSlots_.size());
    return changed;
}

std::shared_ptr<const TrayIcon> MenuBar::TrayForSlot(size_t slot) const { return slot < appSlots_.size() ? appSlots_[slot].tray : nullptr; }

void MenuBar::TrayChanged()
{
    if (apps_.empty())
        return;
    const bool slotsChanged = SyncAppSlots();
    if (!on_)
        return;
    bool resized = false;
    for (size_t i = 0; i < appSlots_.size() && !slotsChanged && !resized; ++i) {
        const float old = slotBitmapCache_[i].width;
        resized = PrepareSlot(i) != old;
    }
    if (slotsChanged || resized) {
        hover_ = pressed_ = -1;
        HideHoverTip();
        Layout();
        if (onTrayHover)
            onTrayHover(nullptr, {});
    }
    UpdateHoverTip();
    surface_.Invalidate();
}

int MenuBar::FindItemIndex(const std::wstring& key) const
{
    if (key.empty())
        return -1;
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].key == key)
            return int(i);
    return -1;
}

void MenuBar::PlaceEntry(float& r, std::wstring key, float content, float text)
{
    const float left = r - content - 2 * kPad;
    items_.push_back({std::move(key), left, r, text});
    r = left;
}

// The monitors' numbers change every second: each value holds the width of its widest form.
void MenuBar::LayoutMonitors(float& r)
{
    if (Shows(L"netspeed")) {
        float value = 0;
        for (const wchar_t* widest : {L"1023 KB/s", L"99.9 MB/s", L"999 MB/s", L"1023 B/s"})
            value = std::max(value, std::ceil(TextWidth(widest, false)));
        PlaceEntry(r, L"#netspeed", 2 * (kArrowW + kPairGap + value) + kGroupGap, value);
    }
    if (Shows(L"sysmon")) {
        const float value = std::ceil(TextWidth(L"100%", false));
        float content = 0;
        for (const wchar_t* name : {L"CPU", L"GPU", L"RAM"})
            if (name[0] != L'G' || sysMon_.gpu >= 0)
                content += (content > 0 ? kGroupGap : 0) + std::ceil(TextWidth(name, false)) + kPairGap + value;
        PlaceEntry(r, L"#sysmon", content, value);
    }
}

// The titles from the left, the entries from the right (DIP).
void MenuBar::Layout()
{
    const std::wstring hoverKey = (hover_ >= 0 && size_t(hover_) < items_.size()) ? items_[size_t(hover_)].key : std::wstring{};
    const std::wstring pressedKey = (pressed_ >= 0 && size_t(pressed_) < items_.size()) ? items_[size_t(pressed_)].key : std::wstring{};
    const std::wstring tipKey = (hoverTipItem_ >= 0 && size_t(hoverTipItem_) < items_.size()) ? items_[size_t(hoverTipItem_)].key : std::wstring{};

    items_.clear();
    const float w = float(rect_.right - rect_.left) / scale_;
    float x = kEdge;
    auto title = [&](const wchar_t* id, const std::wstring& text, bool bold) {
        if (!Shows(id))
            return;
        const float tw = TextWidth(text, bold);
        items_.push_back({std::wstring(L"#") + id, x, x + tw + 2 * kPad, tw});
        x += tw + 2 * kPad;
    };
    title(L"atrium", L"Atrium", true);
    title(L"settings", Tr(L"Settings"), false);
    title(L"files", Tr(L"Files"), false);
    titleCount_ = items_.size();
    // The entries from the right end leftwards: the reverse of kMenuBarItems' order, then the kept apps.
    float r = w - kEdge;
    if (Shows(L"clock")) { // measured with zeros: the minutes' digits never move the row
        std::wstring sample = clock_;
        std::ranges::replace_if(sample, [](wchar_t ch) { return ch >= L'1' && ch <= L'9'; }, L'0');
        const float tw = TextWidth(sample, false);
        PlaceEntry(r, L"#clock", tw, tw);
    }
    if (musicShown_ && Shows(L"nowplaying"))
        PlaceEntry(r, L"#nowplaying", kBarsInk);
    if (Shows(L"control"))
        PlaceEntry(r, L"#control", kControlInk);
    if (Shows(L"spotlight"))
        PlaceEntry(r, L"#spotlight", InkWidth(Icon::Search));
    if (Shows(L"network"))
        PlaceEntry(r, L"#network", status_.airplane ? InkWidth(Icon::Plane) : status_.connected && !status_.wifi ? InkWidth(Icon::Ethernet) : kFanInk);
    if (status_.battery && Shows(L"battery")) { // the charge, then the symbol
        const float level = TextWidth(Percent(status_), false);
        PlaceEntry(r, L"#battery", (level > 0 ? level + kPairGap : 0) + design::kIconWideWidth, level);
    }
    if (btPresent_ && Shows(L"bluetooth"))
        PlaceEntry(r, L"#bluetooth", InkWidth(Icon::Bluetooth));
    if (weather_.ok && Shows(L"weather")) {
        const float temp = TextWidth(Degrees(weather_.temp), false);
        PlaceEntry(r, L"#weather", kWeatherInk + kPairGap + temp, temp);
    }
    // Every input method's letter takes the widest one's width, so switching never moves the row.
    if (!ime_.empty() && Shows(L"ime"))
        PlaceEntry(r, L"#ime", ImeInk());
    if (Shows(L"tray"))
        PlaceEntry(r, L"#tray", InkWidth(Icon::ChevronDown));
    LayoutMonitors(r);
    for (size_t i = appSlots_.size(); i-- > 0;)
        PlaceEntry(r, L"#app:" + std::to_wstring(i), PrepareSlot(i));

    hover_ = FindItemIndex(hoverKey);
    pressed_ = FindItemIndex(pressedKey);
    hoverTipItem_ = FindItemIndex(tipKey);
    if (hoverTipItem_ < 0 && tooltip_ && tooltip_->Visible())
        HideHoverTip();
}

void MenuBar::PruneSlotBitmaps()
{
    for (size_t i = appSlots_.size(); i < slotBitmapCache_.size(); ++i)
        surface_.ForgetImage(SlotKey(i));
    slotBitmapCache_.resize(appSlots_.size());
}

namespace {
// Compare premultiplied colours to the tile at the pixel's own opacity, avoiding a rim.
int TileDistance(const uint8_t* p, const uint8_t* bg)
{
    int d = 0;
    for (int k = 0; k < 3; ++k)
        d = std::max(d, std::abs(p[k] - (bg[k] * p[3] + 127) / 255));
    return d;
}

IconImage MakeMenuBarMask(const IconImage& image, bool separate, const uint8_t* tile, bool cutWhite)
{
    const int w = image.width, h = image.height;
    const auto pixel = [&](int x, int y) { return image.Data() + 4 * (size_t(y) * w + x); };
    int l = w, t = h, r = -1, b = -1;
    std::vector<uint8_t> alpha(size_t(w) * h);
    size_t visible = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto* p = pixel(x, y);
            int a = p[3];
            if (separate && tile)
                a = std::clamp((TileDistance(p, tile) - 32) * 5 / 4, 0, a);
            else if (separate && cutWhite)
                a -= std::min({p[0], p[1], p[2]}) * 4 / 5;
            alpha[size_t(y) * w + x] = uint8_t(a);
            if (a < 64)
                continue;
            ++visible;
            l = std::min(l, x);
            r = std::max(r, x);
            t = std::min(t, y);
            b = std::max(b, y);
        }
        // Never discard a flat glyph or turn a faint interior highlight into the entire icon.
    if (!visible || (separate && visible * 16 < alpha.size()))
        return {};
    const int width = r - l + 1, height = b - t + 1;
    std::vector<uint8_t> out(size_t(width) * height * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            out[(size_t(y) * width + x) * 4 + 3] = alpha[size_t(y + t) * w + x + l];
    return IconImage(width, height, std::move(out));
}
} // namespace

IconImage MenuBarMask(const IconImage& image)
{
    if (image.Empty())
        return {};
    const int w = image.width, h = image.height;
    const auto pixel = [&](int x, int y) { return image.Data() + 4 * (size_t(y) * w + x); };
    // Sample inside the straight edges, away from rounded corners and the mark in the middle.
    std::array<const uint8_t*, 12> edge{};
    size_t count = 0;
    const int dx = w / 16, dy = h / 16;
    for (int i = 1; i <= 3; ++i) {
        edge[count++] = pixel(w * i / 4, dy);
        edge[count++] = pixel(w * i / 4, h - 1 - dy);
        edge[count++] = pixel(dx, h * i / 4);
        edge[count++] = pixel(w - 1 - dx, h * i / 4);
    }
    const uint8_t* tile = nullptr;
    for (const auto* sample : edge) {
        if (sample[3] >= 250 && std::ranges::count_if(edge, [&](const auto* p) { return p[3] >= 232 && TileDistance(p, sample) < 40; }) >= 9) {
            tile = sample;
            break;
        }
    }

    // Keep coloured detail in transparent silhouettes too (e.g. a white belly on a dark bird).
    int light = 0, other = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto* p = pixel(x, y);
            if (p[3] >= 192)
                (std::min({p[0], p[1], p[2]}) * 10 > 9 * p[3] ? light : other)++;
        }
    const bool cutWhite = !tile && light && other > light / 3;
    if (tile || cutWhite)
        if (auto mark = MakeMenuBarMask(image, true, tile, cutWhite); !mark.Empty())
            return mark;
    return MakeMenuBarMask(image, false, tile, cutWhite);
}

void MenuBar::Paint(Canvas& c)
{
    const MenuBarStyle look = Look();
    c.halo = look == MenuBarStyle::Transparent;
    if (musicShown_ && musicFeed_ && Shows(L"nowplaying")) { // the bars move while the music plays
        const double dt = musicMs_ > 0 ? c.now - musicMs_ : 0;
        musicMs_ = c.now;
        if (musicBars_.Step(musicFeed_->EffectivePeak(), musicFeed_->playing.load(std::memory_order_relaxed),
                            musicFeed_->intensity.load(std::memory_order_relaxed), dt))
            c.Continue();
        else
            musicMs_ = 0; // settled: the next frame starts afresh (WakeMusic)
    }
    const float w = float(rect_.right - rect_.left) / scale_;
    if (look != MenuBarStyle::Transparent) // a hairline under the bar, as macOS draws it
        c.Fill(D2D1::RectF(0, kHeight - 0.5f, w, kHeight), 0,
               Rgba(0x000000, look == MenuBarStyle::Light ? design::kInkDivider.dark : design::kInkBorder.light));
    // Use the grid for voting and background correction only. Primitives and one-colour tray
    // bitmaps must both see the same group colour, including during a transition.
    InkField field;
    std::swap(field, c.ink);
    if (look != MenuBarStyle::Transparent || c.panel) {
        c.inkDark = look == MenuBarStyle::Light ? 1.f : 0.f;
        field.dark.clear();
        titleInk_.set = statusInk_.set = false;
    }
    const float fallback = c.inkDark;
    PaintGroup(c, field, 0, titleCount_, titleInk_);
    c.inkDark = fallback;
    PaintGroup(c, field, titleCount_, items_.size(), statusInk_);
}

namespace {

// Feather the opposite colour into conflicting parts of the backdrop. No brush on an even field.
void BalanceStrip(Canvas& c, const InkField& field, float left, float right, float height)
{
    if (field.dark.empty() || field.w <= 0 || field.h <= 0 || right <= left || field.cellX <= 0)
        return;
    const float step = field.cellX / c.scale;
    const float tone = c.inkDark;
    const auto color = [tone](float alpha) { return D2D1::ColorF(tone, tone, tone, alpha); };
    std::vector<D2D1_GRADIENT_STOP> stops;
    const float pad = step * 1.5f;
    const float width = right - left + 2 * pad;
    stops.push_back({0, color(0)});
    float maxAlpha = 0, minAlpha = 1;
    for (int x = std::max(0, int(left / step)); x < field.w && float(x) * step < right; ++x) {
        const float pos = std::clamp((float(x) + 0.5f) * step, left, right);
        const float mismatch = std::abs(tone - field.Column(x));
        const float alpha = 0.4f * mismatch * std::abs(2 * tone - 1);
        maxAlpha = std::max(maxAlpha, alpha);
        minAlpha = std::min(minAlpha, alpha);
        stops.push_back({(pos - left + pad) / width, color(alpha)});
    }
    stops.push_back({1, color(0)});
    if (maxAlpha - minAlpha <= 0.01f)
        return;
    // Smooth one-cell changes so the sampling grid does not show up as vertical bands.
    float previous = 0;
    for (size_t i = 1; i + 1 < stops.size(); ++i) {
        const float current = stops[i].color.a;
        stops[i].color.a = (previous + 2 * current + stops[i + 1].color.a) * 0.25f;
        previous = current;
    }
    c.Gradient(D2D1::RectF(left - pad, 0, right + pad, height), 0, stops, false);
}

} // namespace

void MenuBar::PaintGroup(Canvas& c, const InkField& field, size_t begin, size_t end, InkFade& fade)
{
    if (begin == end)
        return;
    const bool adaptive = Look() == MenuBarStyle::Transparent && !c.panel;
    if (adaptive) {
        const float left = std::min(items_[begin].left, items_[end - 1].left);
        const float right = std::max(items_[begin].right, items_[end - 1].right);
        const float share = field.DarkFraction(left * c.scale, right * c.scale, c.inkDark);
        // Keep the previous choice until a clear majority wants the other one.
        const bool dark = !fade.set ? share >= 0.5f : fade.to > 0 ? share >= 0.4f : share > 0.6f;
        fade.Target(dark ? 1.f : 0.f, c.now);
        c.inkDark = fade.Value(c.now);
        if (fade.Moving(c.now))
            c.Continue();
        BalanceStrip(c, field, left, right, kHeight);
    }
    c.theme = Theme::Mix(c.inkDark);
    // The plate's inset in whole pixels, the same above and below at every scale.
    const float inset = std::floor(kPlateInset * c.scale) / c.scale;
    for (size_t i = begin; i < end; ++i) {
        const Item& it = items_[i];
        const kit::State st = states_.Of(c, it.key, int(i) == hover_, int(i) == pressed_);
        if (const D2D1_COLOR_F plate = kit::Plate(c.theme, st); plate.a > 0)
            c.Fill(D2D1::RectF(it.left, inset, it.right, kHeight - inset), design::kRadiusXs, plate);
        PaintEntry(c, it, c.theme.text);
    }
}

// Cache the trimmed image until the source, appearance or pixel density changes.
float MenuBar::PrepareSlot(size_t slot)
{
    const auto& [app, tray] = appSlots_[slot];
    const bool live = tray && tray->image && !tray->image->Empty();
    const IconImage* source = app < appIcons_.size() ? &appIcons_[app] : nullptr;
    if (live)
        source = tray->image.get();
    auto& cache = slotBitmapCache_[slot];
    const uint64_t version = live ? tray->imageVersion : 0;
    if (cache.source.pixels == (source ? source->pixels : nullptr) && cache.version == version)
        return cache.width;
    surface_.ForgetImage(SlotKey(slot));
    cache = {};
    if (!source || source->Empty())
        return cache.width;
    cache.source = *source;
    cache.version = version;
    const bool useMask = monochrome_ || IsPlainGlyph(*source);
    IconImage trimmed = useMask ? MenuBarMask(*source) : TrimColor(*source);
    if (!trimmed.Empty()) {
        const float fit = std::min(kAppH / float(trimmed.height), kAppMaxW / float(trimmed.width));
        cache.width = trimmed.width * fit;
        cache.height = trimmed.height * fit;
        if (useMask)
            cache.mask = ReduceMask(trimmed, std::max(cache.width, cache.height) * scale_);
        else
            cache.color = std::move(trimmed);
    }
    return cache.width;
} // NOLINT(clang-analyzer-cplusplus.NewDeleteLeaks): MSVC std::make_shared _Rep false positive

void MenuBar::PaintApp(Canvas& c, size_t slot, float cx, float mid, D2D1_COLOR_F ink)
{
    if (slot >= appSlots_.size())
        return;
    PrepareSlot(slot);
    const auto& tray = appSlots_[slot].tray;
    const auto& cache = slotBitmapCache_[slot];
    const float x = cache.width / 2, y = cache.height / 2;
    const auto rect = D2D1::RectF(cx - x, mid - y, cx + x, mid + y);
    if (!cache.mask.Empty())
        c.ImageMask(SlotKey(slot), cache.mask, rect, ink);
    else if (!cache.color.Empty())
        c.Image(SlotKey(slot), cache.color, rect);
    if (tray && trayAttention && trayAttention(*tray)) {
        const float pulse = 0.72f + 0.28f * float(std::sin(c.now * 0.006));
        kit::BadgeDot(c, c.theme, rect, kit::BadgeTone::Red, pulse);
        c.Continue();
    }
}

// One line box for all text: its baseline is the bar's, whatever the string.
void MenuBar::EntryText(Canvas& c, const std::wstring& s, float x, float width, D2D1_COLOR_F color, int align, DWRITE_FONT_WEIGHT weight)
{
    const float top = kMid - kHeight / 2 + kTextShift;
    c.Text(s, D2D1::RectF(align == 2 ? x - kPad : x, top, align == 2 ? x + width : x + width + kPad, top + kHeight), kTextPx, color, weight, align);
}

// The bar's five bars (BarExtrasPainter::DrawMusic): sparse, so they fill the live area.
void MenuBar::PaintMusicMark(Canvas& c, const MusicBars& bars, float cx, D2D1_COLOR_F ink)
{
    constexpr float kSide = kBarsInk, kBar = 1.75f, kGap = (kSide - float(MusicBars::kCount) * kBar) / float(MusicBars::kCount - 1);
    float x = cx - kSide / 2;
    for (size_t i = 0; i < MusicBars::kCount; ++i, x += kBar + kGap) {
        const float h = std::max(kBar, kSide * bars.Height(i));
        c.Fill(D2D1::RectF(x, kMid - h / 2, x + kBar, kMid + h / 2), kBar / 2, ink);
    }
}

// The control centre's two switches: hollow, so they use the live area.
void MenuBar::PaintControlMark(Canvas& c, float cx, D2D1_COLOR_F ink)
{
    // Two outlined capsules 5.5 tall a 1 DIP gap apart, each with a filled knob inside one end (the upper one
    // left, the lower right), on the stroke's centre line so it never stands out of the outline: 14 x 12 of ink.
    constexpr float kW = kControlInk, kH = kControlInkH, kStroke = design::kIconSmStroke, kPill = (kH - 1) / 2;
    const float l = cx - kW / 2, top = kMid - kH / 2, bottom = kMid + kH / 2;
    for (const bool upper : {true, false}) {
        const float y0 = upper ? top : bottom - kPill;
        c.Stroke(D2D1::RectF(l + kStroke / 2, y0 + kStroke / 2, l + kW - kStroke / 2, y0 + kPill - kStroke / 2), (kPill - kStroke) / 2, ink, kStroke);
        c.Circle(upper ? l + kPill / 2 : l + kW - kPill / 2, y0 + kPill / 2, (kPill - kStroke) / 2, ink);
    }
}

// Down, then up: each value beside its arrow, in the room of its widest form.
void MenuBar::PaintNetSpeed(Canvas& c, const Item& it, D2D1_COLOR_F ink)
{
    const D2D1_COLOR_F color = netSpeed_.linked ? ink : c.theme.faint;
    float x = it.left + kPad;
    for (const bool down : {true, false}) {
        c.Arrow(x + kArrowW / 2, kMid, design::kTypeBody, down, color);
        x += kArrowW + kPairGap;
        EntryText(c, FormatNetRate(netSpeed_.linked ? (down ? netSpeed_.downBps : netSpeed_.upBps) : 0.0), x, it.text, color);
        x += it.text + kGroupGap;
    }
}

// Each name in the secondary ink, its value right-aligned in "100%".
void MenuBar::PaintSysMon(Canvas& c, const Item& it, D2D1_COLOR_F ink)
{
    float x = it.left + kPad;
    auto metric = [&](const wchar_t* name, int pct) {
        const float nameW = std::ceil(TextWidth(name, false));
        EntryText(c, name, x, nameW, c.theme.subtext);
        x += nameW + kPairGap;
        EntryText(c, std::to_wstring(std::clamp(pct, 0, 100)) + L"%", x, it.text, ink, 2);
        x += it.text + kGroupGap;
    };
    metric(L"CPU", sysMon_.cpu);
    if (sysMon_.gpu >= 0)
        metric(L"GPU", sysMon_.gpu);
    metric(L"RAM", sysMon_.ram);
}

void MenuBar::PaintEntry(Canvas& c, const Item& it, D2D1_COLOR_F ink)
{
    const float cx = (it.left + it.right) / 2, left = it.left + kPad, right = it.right - kPad;
    const D2D1_RECT_F box = D2D1::RectF(cx - kBox / 2, kMid - kBox / 2, cx + kBox / 2, kMid + kBox / 2);
    auto text = [&](const std::wstring& s, float x, float width, D2D1_COLOR_F color, int align = 0, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_MEDIUM) {
        EntryText(c, s, x, width, color, align, weight);
    };
    if (it.key.starts_with(L"#app:"))
        PaintApp(c, std::stoul(it.key.substr(5)), cx, kMid, ink);
    else if (it.key == L"#atrium") // where macOS has its apple: the name, in bold
        text(L"Atrium", left, it.text, ink, 0, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    else if (it.key == L"#settings")
        text(Tr(L"Settings"), left, it.text, ink);
    else if (it.key == L"#files")
        text(Tr(L"Files"), left, it.text, ink);
    else if (it.key == L"#clock")
        text(clock_, left, it.text, ink);
    else if (it.key == L"#ime")
        c.ImeGlyph(ime_, box, kImeEm, ink, DWRITE_FONT_WEIGHT_MEDIUM);
    else if (it.key == L"#bluetooth")
        PaintIcon(c, Icon::Bluetooth, cx, btOn_ ? ink : c.theme.faint);
    else if (it.key == L"#weather") {
        PaintWeatherSymbol(c, weather_.code, weather_.day, left + kWeatherInk / 2, kMid, kWeatherInk, ink);
        text(Degrees(weather_.temp), left + kWeatherInk + kPairGap, it.text, ink);
    } else if (it.key == L"#network") {
        if (status_.airplane)
            PaintIcon(c, Icon::Plane, cx, ink);
        else if (status_.connected && !status_.wifi)
            PaintIcon(c, Icon::Ethernet, cx, ink);
        else // the fan is as tall as its radius: the landscape keyline's height
            c.WifiFan(cx, kMid - 0.01425f * design::kIconSmShort, design::kIconSmShort, status_.connected ? WifiSteps(status_.signal) : 0, ink);
    } else if (it.key == L"#battery") {
        // As macOS with its percentage shown: "68%", then the symbol filling the wide keyline.
        const float h = design::kIconWideHeight;
        c.Battery(D2D1::RectF(right - design::kIconWideWidth, kMid - h / 2, right, kMid + h / 2), status_.batteryPercent, status_.charging, ink);
        text(Percent(status_), left, it.text, ink);
    } else if (it.key == L"#tray") { // the bar's tray entry, pointing down to its panel
        PaintIcon(c, Icon::ChevronDown, cx, ink);
    } else if (it.key == L"#netspeed") {
        PaintNetSpeed(c, it, ink);
    } else if (it.key == L"#sysmon") {
        PaintSysMon(c, it, ink);
    } else if (it.key == L"#nowplaying") {
        PaintMusicMark(c, musicBars_, cx, ink);
    } else if (it.key == L"#spotlight") { // a magnifier, as macOS's
        PaintIcon(c, Icon::Search, cx, ink);
    } else if (it.key == L"#control") {
        PaintControlMark(c, cx, ink);
    }
}

std::wstring MenuBar::HoverTipTextFor(size_t itemIndex) const
{
    if (itemIndex < items_.size() && items_[itemIndex].key == L"#nowplaying")
        return TrimTipText(musicTip_); // the track, as on the bar
    if (itemIndex >= items_.size() || !items_[itemIndex].key.starts_with(L"#app:"))
        return {};
    const size_t slot = std::stoul(items_[itemIndex].key.substr(5));
    if (const auto tray = TrayForSlot(slot)) {
        if (const std::wstring tip = TrimTipText(tray->tip); !tip.empty())
            return tip;
    }
    const size_t appIdx = slot < appSlots_.size() ? appSlots_[slot].appIndex : slot;
    return appIdx < apps_.size() ? TrimTipText(apps_[appIdx].name) : std::wstring{};
}

void MenuBar::ArmHoverTip()
{
    KillTimer(surface_.Hwnd(), kTipTimer);
    if (!on_ || !shown_ || hover_ < 0 || HoverTipTextFor(size_t(hover_)).empty()) {
        HideHoverTip();
        return;
    }
    if (tooltip_ && tooltip_->Visible()) {
        ShowHoverTip();
        return;
    }
    SetTimer(surface_.Hwnd(), kTipTimer, kTipDelayMs, nullptr);
}

void MenuBar::ShowHoverTip()
{
    if (!tooltip_ || !on_ || !shown_ || hover_ < 0 || size_t(hover_) >= items_.size()) {
        HideHoverTip();
        return;
    }
    const std::wstring text = HoverTipTextFor(size_t(hover_));
    if (text.empty()) {
        HideHoverTip();
        return;
    }
    hoverTipText_ = text;
    hoverTipItem_ = hover_;
    constexpr float kMaxW = 320.f;
    float wDip = 120.f, hDip = kTipMinH;
    winrt::com_ptr<IDWriteTextFormat> fmt;
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (dwrite_ && SUCCEEDED(UiTextFormat(dwrite_.get(), kTipFontPx * scale_, DWRITE_FONT_WEIGHT_NORMAL, fmt.put()))) {
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        if (SUCCEEDED(UiTextLayout(dwrite_.get(), text, fmt.get(), (kMaxW - 2 * kTipPadX) * scale_, 10000 * scale_, layout.put()))) {
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(layout->GetMetrics(&tm))) {
                wDip = std::clamp(std::ceil(tm.widthIncludingTrailingWhitespace / scale_) + 2 * kTipPadX, 40.f, kMaxW);
                hDip = std::max(kTipMinH, std::ceil(tm.height / scale_) + 2 * design::kSpaceXs);
            }
        }
    }
    hoverTipSize_ = D2D1::SizeF(wDip, hDip);
    const RECT anchor = EntryRect(items_[size_t(hover_)].key);
    const int tipW = std::max(1, int(std::lround(wDip * scale_)));
    const int tipH = std::max(1, int(std::lround(hDip * scale_)));
    const int cx = (anchor.left + anchor.right) / 2;
    const int gap = int(std::lround(design::kSpaceXs * scale_));
    const int left = std::clamp(cx - tipW / 2, int(rect_.left) + gap, std::max(int(rect_.left) + gap, int(rect_.right) - tipW - gap));
    const int top = rect_.bottom + gap;
    tooltip_->Show(RECT{left, top, left + tipW, top + tipH}, false, POINT{cx, anchor.bottom}, false, true);
    tooltip_->Invalidate();
}

void MenuBar::HideHoverTip()
{
    KillTimer(surface_.Hwnd(), kTipTimer);
    hoverTipItem_ = -1;
    hoverTipText_.clear();
    if (tooltip_ && tooltip_->Visible())
        tooltip_->Hide(false);
}

void MenuBar::UpdateHoverTip()
{
    if (hoverTipItem_ < 0 || !tooltip_ || !tooltip_->Visible())
        return;
    if (hover_ < 0 || HoverTipTextFor(size_t(hover_)).empty()) {
        HideHoverTip();
        return;
    }
    ShowHoverTip();
}

void MenuBar::SetStatus(const SystemStatus& status)
{
    if (status == status_)
        return;
    status_ = status;
    if (on_) {
        Layout();
        surface_.Invalidate();
    }
}

void MenuBar::SetIme(const std::wstring& glyph)
{
    if (glyph == ime_)
        return;
    ime_ = glyph;
    if (on_) {
        Layout();
        surface_.Invalidate();
    }
}

void MenuBar::SetMusic(std::shared_ptr<MusicFeed> feed, bool shown, std::wstring tip)
{
    const bool relayout = shown != musicShown_;
    musicFeed_ = std::move(feed);
    musicShown_ = shown;
    musicTip_ = std::move(tip);
    if (!on_)
        return;
    if (relayout)
        Layout();
    UpdateHoverTip();
    surface_.Invalidate();
}

void MenuBar::WakeMusic()
{
    if (on_ && musicShown_ && Shows(L"nowplaying"))
        surface_.Invalidate();
}

bool MenuBar::Shows(const wchar_t* id) const { return std::ranges::find(shownItems_, id) != shownItems_.end(); }

void MenuBar::SetWeather(const Weather& weather)
{
    weather_ = weather;
    if (on_) {
        Layout();
        surface_.Invalidate();
    }
}

void MenuBar::SetRadio(bool btPresent, bool btOn)
{
    if (btPresent_ == btPresent && btOn_ == btOn)
        return;
    btPresent_ = btPresent;
    btOn_ = btOn;
    if (on_) {
        Layout();
        surface_.Invalidate();
    }
}

void MenuBar::SetNetSpeed(const MenuBarNetSpeed& speed)
{
    if (netSpeed_ == speed)
        return;
    netSpeed_ = speed;
    if (on_ && Shows(L"netspeed"))
        surface_.Invalidate();
}

void MenuBar::SetSysMon(const MenuBarSysMon& usage)
{
    if (sysMon_ == usage)
        return;
    const bool gpuVisChanged = (usage.gpu >= 0) != (sysMon_.gpu >= 0);
    sysMon_ = usage;
    if (on_ && Shows(L"sysmon")) {
        if (gpuVisChanged)
            Layout();
        surface_.Invalidate();
    }
}

// A right-hand entry: its panel opens below it.
void MenuBar::Press(int index)
{
    if (index < 0 || size_t(index) >= items_.size())
        return;
    const std::wstring key = items_[size_t(index)].key;
    const RECT anchor = EntryRect(key);
    if (key.starts_with(L"#app:")) { // its tray icon's click when it has one, as in the tray; else the app
        const size_t slot = std::stoul(key.substr(5));
        if (const auto tray = TrayForSlot(slot); tray && onTrayClick) {
            onTrayClick(*tray, anchor, false);
            return;
        }
        const size_t appIdx = slot < appSlots_.size() ? appSlots_[slot].appIndex : slot;
        if (appIdx < apps_.size() && onApp)
            onApp(apps_[appIdx]);
    } else if (key == L"#atrium" && onAtrium)
        onAtrium();
    else if (key == L"#settings" && onSettings)
        onSettings();
    else if (key == L"#files" && onFiles)
        onFiles();
    else if (key == L"#clock" && onClock)
        onClock(anchor, rect_);
    else if (key == L"#network" && onWifi)
        onWifi(anchor, rect_);
    else if (key == L"#bluetooth" && onBluetooth)
        onBluetooth(anchor, rect_);
    else if (key == L"#control" && onControl)
        onControl(anchor, rect_);
    else if (key == L"#tray" && onTray)
        onTray(anchor, rect_);
    else if (key == L"#nowplaying" && onNowPlaying)
        onNowPlaying(anchor, rect_);
    else if (key == L"#spotlight" && onSpotlight)
        onSpotlight();
    else if (key == L"#weather" && onWeather)
        onWeather(anchor, rect_);
    else if (key == L"#netspeed" && onNetSpeed)
        onNetSpeed(anchor, rect_);
    else if (key == L"#ime" && onIme)
        onIme();
}

} // namespace atrium
