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
constexpr UINT kTipDelayMs = 350;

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

void PaintMiniArrow(Canvas& c, float cx, float cy, float r, bool down, D2D1_COLOR_F ink)
{
    const float w = 1.1f;
    const float tip = down ? cy + r : cy - r, tail = down ? cy - r : cy + r;
    const float head = down ? tip - r * 0.65f : tip + r * 0.65f;
    c.Capsule(cx, tail, cx, tip, ink, w);
    c.Capsule(cx, tip, cx - r * 0.65f, head, ink, w);
    c.Capsule(cx, tip, cx + r * 0.65f, head, ink, w);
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
    case MenuBarStyle::System: SetAccent(surface_.Hwnd(), kAccentAcrylic, 0x80F0F0F0); break;
    case MenuBarStyle::Dark: SetAccent(surface_.Hwnd(), kAccentAcrylic, 0x70201E1E); break;
    case MenuBarStyle::Transparent: SetAccent(surface_.Hwnd(), kAccentDisabled, 0); break;
    }
}

float MenuBar::TextWidth(const std::wstring& s, bool bold) const
{
    if (!dwrite_ || s.empty())
        return 0;
    return MeasureUiText(dwrite_.get(), s, kTextPx * scale_, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL) / scale_;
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
    const float x = float(px.x) / scale_, y = float(px.y) / scale_;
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

// DirectWrite includes side bearings in the advance and extra leading in the line box.
// Measure the same tabular text and weight as Canvas::Text, once per layout.
MenuBar::Label MenuBar::MeasureLabel(const std::wstring& text, float size) const
{
    if (text.empty())
        return {};
    winrt::com_ptr<IDWriteTextFormat> format;
    winrt::com_ptr<IDWriteTextLayout> layout;
    DWRITE_OVERHANG_METRICS over{};
    constexpr float kWidth = 2048;
    if (SUCCEEDED(UiTextFormat(dwrite_.get(), size * scale_, DWRITE_FONT_WEIGHT_MEDIUM, format.put()))) {
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (SUCCEEDED(UiTextLayout(dwrite_.get(), text, format.get(), kWidth, kHeight * scale_, layout.put())) &&
            SUCCEEDED(layout->GetOverhangMetrics(&over)) && kWidth + over.left + over.right > 0) {
            return {(kWidth + over.left + over.right) / scale_, size, over.left / scale_, (over.top - over.bottom) / (2 * scale_)};
        }
    }
    return {MeasureUiText(dwrite_.get(), text, size * scale_, DWRITE_FONT_WEIGHT_MEDIUM) / scale_, size};
}

float MenuBar::ImeSize() const
{
    // The generated IME paths are centred in em units. Lowercase a has a much smaller
    // x-height than the other marks. Size by the path while preserving its case and aspect.
    if (const auto* glyph = ime_glyph::Find(ime_)) {
        float y = 0;
        for (const auto& p : glyph->cmds)
            y = std::max({y, std::abs(p.y1), std::abs(p.y2), std::abs(p.y3)});
        if (y > 0)
            return kMarkH / (2 * y);
    }
    return 13;
}

MenuBar::Label MenuBar::MeasureClock(float size) const
{
        // Tabular digits advance equally, but the trailing ink of 1 and 0 differs.
        // Keep the whole row stationary when the minute changes.
    auto sample = clock_;
    if (!sample.empty() && sample.back() >= L'0' && sample.back() <= L'9')
        sample.back() = L'0';
    return MeasureLabel(sample, size);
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

void MenuBar::LayoutMonitors(float& r)
{
    auto place = [&](std::wstring key, float markWidth, Label label = {}) {
        const float left = r - markWidth - kStatusGap;
        items_.push_back({std::move(key), left, r, label});
        r = left;
    };
    if (Shows(L"netspeed")) {
        constexpr float kNetFont = 9.5f, kNetArrowW = 8.f;
        const float textW = std::ceil(MeasureLabel(L"99.9 MB/s", kNetFont).width);
        place(L"#netspeed", kNetArrowW + textW, {textW, kNetFont});
    }
    if (Shows(L"sysmon")) {
        constexpr float kStatusTextSize = 12, kSysCapSize = 11.f, kSysPairGap = 3.5f, kSysItemGap = 6.f;
        const Label val = MeasureLabel(L"100%", kStatusTextSize);
        const float valW = std::ceil(val.width);
        const float cpuW = std::ceil(MeasureLabel(L"CPU", kSysCapSize).width);
        const float gpuW = std::ceil(MeasureLabel(L"GPU", kSysCapSize).width);
        const float ramW = std::ceil(MeasureLabel(L"RAM", kSysCapSize).width);
        float totalW = cpuW + kSysPairGap + valW + kSysItemGap + ramW + kSysPairGap + valW;
        if (sysMon_.gpu >= 0)
            totalW += gpuW + kSysPairGap + valW + kSysItemGap;
        place(L"#sysmon", totalW, {valW, kStatusTextSize, val.dx, val.dy});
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
        const float tw = std::ceil(TextWidth(text, bold)) + 2 * kTitlePad;
        items_.push_back({std::wstring(L"#") + id, x, x + tw});
        x += tw;
    };
    title(L"atrium", L"Atrium", true);
    title(L"settings", Tr(L"Settings"), false);
    title(L"files", Tr(L"Files"), false);
    titleCount_ = items_.size();
    // The entries from the right end leftwards: the reverse of kMenuBarItems' order, then the kept apps.
    float r = w - kEdge;
    auto place = [&](std::wstring key, float markWidth, Label label = {}) {
        const float left = r - markWidth - kStatusGap;
        items_.push_back({std::move(key), left, r, label});
        r = left;
    };
    constexpr float kStatusTextSize = 12; // Weather, battery and clock share a single text style.
    if (Shows(L"clock")) {
        const Label time = MeasureClock(kStatusTextSize);
        place(L"#clock", time.width, time);
    }
    if (musicShown_ && Shows(L"nowplaying"))
        place(L"#nowplaying", 13);
    if (Shows(L"control"))
        place(L"#control", kControlW);
    if (Shows(L"spotlight"))
        place(L"#spotlight", kMarkH);
    if (Shows(L"network"))
        place(L"#network", !status_.airplane && (!status_.connected || status_.wifi) ? kFanR * 1.33f : kMarkH);
    if (status_.battery && Shows(L"battery")) {
        const Label level = MeasureLabel(Percent(status_), kStatusTextSize);
        place(L"#battery", kBatteryW + (level.width > 0 ? kPairGap + level.width : 0), level);
    }
    if (btPresent_ && Shows(L"bluetooth"))
        place(L"#bluetooth", 7);
    if (weather_.ok && Shows(L"weather")) {
        const Label temp = MeasureLabel(Degrees(weather_.temp), kStatusTextSize);
        place(L"#weather", kMarkH + kPairGap + temp.width, temp);
    }
    // The IME glyph is centred in a fixed cell so changing case or language never moves the tray.
    if (!ime_.empty() && Shows(L"ime"))
        place(L"#ime", kMarkH, {kMarkH, ImeSize()});
    if (Shows(L"tray"))
        place(L"#tray", kMarkH);
    LayoutMonitors(r);
    for (size_t i = appSlots_.size(); i-- > 0;)
        place(L"#app:" + std::to_wstring(i), PrepareSlot(i));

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
        c.Fill(D2D1::RectF(0, kHeight - 0.5f, w, kHeight), 0, look == MenuBarStyle::Light ? Rgba(0x000000, 0.08f) : Rgba(0x000000, 0.35f));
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
    const bool light = c.inkDark > 0.5f;
    const D2D1_COLOR_F ink = adaptive ? c.theme.text : light ? Rgba(0x000000, 0.86f) : Rgba(0xFFFFFF, 0.94f);
    D2D1_COLOR_F plate = adaptive ? c.theme.hover : light ? Rgba(0x000000, 0.14f) : Rgba(0xFFFFFF, 0.40f);
    if (adaptive)
        plate.a = std::min(1.f, plate.a * 2.f);
    for (size_t i = begin; i < end; ++i) {
        const Item& it = items_[i];
        const float hot = int(i) == pressed_ ? 1.f : int(i) == hover_ ? 0.6f : 0.f;
        if (hot > 0) { // grey under the pointer, deeper while pressed
            D2D1_COLOR_F p = plate;
            p.a *= hot;
            c.Fill(D2D1::RectF(it.left, kPlateInset, it.right, kHeight - kPlateInset), kPlateR, p);
        }
        PaintEntry(c, it, ink);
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
        const float fit = std::min(kAppH / trimmed.height, 1.5f * kAppH / trimmed.width);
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
        c.Circle(cx + x, mid - y, 2.5f, D2D1::ColorF(0.96f, 0.22f, 0.25f, pulse));
        c.Continue();
    }
}

void MenuBar::PaintEntry(Canvas& c, const Item& it, D2D1_COLOR_F ink)
{
    const float mid = kHeight / 2, cx = (it.left + it.right) / 2;
    const D2D1_RECT_F all = D2D1::RectF(it.left, 0, it.right, kHeight), glyph = D2D1::RectF(cx - 9, mid - 9, cx + 9, mid + 9);
    const float left = it.left + kStatusGap / 2;
    auto label = [&](const std::wstring& text, float x) {
        const auto& m = it.label;
        if (m.width > 0)
            c.Text(text, D2D1::RectF(x + m.dx, m.dy, x + m.width + kStatusGap / 2, kHeight + m.dy), m.size, ink, DWRITE_FONT_WEIGHT_MEDIUM);
    };
    D2D1_COLOR_F faint = ink;
    faint.a *= 0.45f;
    if (it.key.starts_with(L"#app:"))
        PaintApp(c, std::stoul(it.key.substr(5)), cx, mid, ink);
    else if (it.key == L"#atrium") // where macOS has its apple: the name, in bold
        c.Text(L"Atrium", all, kTextPx, ink, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1);
    else if (it.key == L"#settings")
        c.Text(Tr(L"Settings"), all, kTextPx, ink, DWRITE_FONT_WEIGHT_NORMAL, 1);
    else if (it.key == L"#files")
        c.Text(Tr(L"Files"), all, kTextPx, ink, DWRITE_FONT_WEIGHT_NORMAL, 1);
    else if (it.key == L"#clock")
        label(clock_, left);
    else if (it.key == L"#ime")
        c.ImeGlyph(ime_, all, it.label.size, ink, DWRITE_FONT_WEIGHT_MEDIUM);
    else if (it.key == L"#bluetooth")
        c.Glyph(L"\uE702", glyph, kMarkH, btOn_ ? ink : faint);
    else if (it.key == L"#weather") {
        PaintWeatherSymbol(c, weather_.code, weather_.day, left + kMarkH / 2, mid, kMarkH, ink);
        label(Degrees(weather_.temp), left + kMarkH + kPairGap);
    } else if (it.key == L"#network") {
        if (status_.airplane)
            c.Glyph(L"\uE709", glyph, kMarkH, ink);
        else if (status_.connected && !status_.wifi)
            c.Glyph(L"\uE839", glyph, kMarkH, ink);
        else
            c.WifiFan(cx, mid - 0.01425f * kFanR, kFanR, status_.connected ? WifiSteps(status_.signal) : 0, ink);
    } else if (it.key == L"#battery") {
        // As macOS with its percentage shown: "68%", then the symbol.
        const float right = it.right - kStatusGap / 2;
        c.Battery(D2D1::RectF(right - kBatteryW, mid - kMarkH / 2, right, mid + kMarkH / 2), status_.batteryPercent, status_.charging, ink);
        label(Percent(status_), left);
    } else if (it.key == L"#tray") { // the bar's tray entry, pointing down to its panel
        c.Glyph(L"\uE70D", glyph, kMarkH, ink);
    } else if (it.key == L"#netspeed") {
        const float right = it.right - kStatusGap / 2;
        const D2D1_COLOR_F rowInk = netSpeed_.linked ? ink : faint;
        D2D1_COLOR_F upInk = rowInk;
        upInk.a *= 0.72f;
        PaintMiniArrow(c, left + 2.5f, 6.75f, 2.4f, false, upInk);
        PaintMiniArrow(c, left + 2.5f, 17.25f, 2.4f, true, rowInk);
        c.Text(FormatNetRate(netSpeed_.linked ? netSpeed_.upBps : 0.0), D2D1::RectF(left + 7.f, 1.0f, right, 12.2f), it.label.size, upInk,
               DWRITE_FONT_WEIGHT_MEDIUM, 2);
        c.Text(FormatNetRate(netSpeed_.linked ? netSpeed_.downBps : 0.0), D2D1::RectF(left + 7.f, 11.8f, right, 23.0f), it.label.size, rowInk,
               DWRITE_FONT_WEIGHT_MEDIUM, 2);
    } else if (it.key == L"#sysmon") {
        constexpr float kSysCapSize = 11.f, kSysPairGap = 3.5f, kSysItemGap = 6.f;
        const float valW = it.label.width;
        D2D1_COLOR_F capInk = ink;
        capInk.a *= 0.62f;
        float x = left;
        auto metric = [&](const wchar_t* name, int pct) {
            const Label cap = MeasureLabel(name, kSysCapSize);
            const float capW = std::ceil(cap.width);
            const float capDy = it.label.dy + 0.35f;
            c.Text(name, D2D1::RectF(x + cap.dx, capDy, x + capW + kStatusGap / 2, kHeight + capDy), kSysCapSize, capInk, DWRITE_FONT_WEIGHT_MEDIUM);
            x += capW + kSysPairGap;
            label(std::to_wstring(std::clamp(pct, 0, 100)) + L"%", x);
            x += valW + kSysItemGap;
        };
        metric(L"CPU", sysMon_.cpu);
        if (sysMon_.gpu >= 0)
            metric(L"GPU", sysMon_.gpu);
        metric(L"RAM", sysMon_.ram);
    } else if (it.key == L"#nowplaying") { // the bar's five bars (BarExtrasPainter::DrawMusic), in the menu bar's ink
        const float side = kMarkH, bar = side * 0.11f, gap = side * 0.0925f;
        float x = cx - (float(MusicBars::kCount) * bar + float(MusicBars::kCount - 1) * gap) / 2;
        for (size_t i = 0; i < MusicBars::kCount; ++i, x += bar + gap) {
            const float h = std::max(bar, side * musicBars_.Height(i));
            c.Fill(D2D1::RectF(x, mid - h / 2, x + bar, mid + h / 2), bar / 2, ink);
        }
    } else if (it.key == L"#spotlight") { // a magnifier, as macOS's
        c.Glyph(L"\uE721", glyph, kMarkH, ink);
    } else if (it.key == L"#control") { // the control centre's two switches: light outlines, as macOS's
        // Scale the original 14 x 11.2 glyph as a unit, matching ControlGlyph in Settings.
        constexpr float kScale = kControlW / 14;
        constexpr float kRadius = 2.35f * kScale, kKnob = 1.5f * kScale, kStroke = 1.1f * kScale;
        const float l = cx - kControlW / 2, r = cx + kControlW / 2;
        const float top = mid - 5.6f * kScale, bottom = mid + 5.6f * kScale;
        c.Stroke(D2D1::RectF(l, top, r, top + 2 * kRadius), kRadius, ink, kStroke);
        c.Stroke(D2D1::RectF(l, bottom - 2 * kRadius, r, bottom), kRadius, ink, kStroke);
        c.Circle(l + kRadius, top + kRadius, kKnob, ink);
        c.Circle(r - kRadius, bottom - kRadius, kKnob, ink);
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
    const float wDip =
        dwrite_ ?
            std::clamp(std::ceil(MeasureUiText(dwrite_.get(), text, kTipFontPx * scale_, DWRITE_FONT_WEIGHT_NORMAL) / scale_) + 2 * kTipPadX, 40.f, 340.f) :
            120.f;
    const float hDip = std::max(kTipMinH, std::ceil(kTipFontPx * 1.4f) + 2 * kTipPadY);
    hoverTipSize_ = D2D1::SizeF(wDip, hDip);
    const RECT anchor = EntryRect(items_[size_t(hover_)].key);
    const int tipW = std::max(1, int(std::lround(wDip * scale_)));
    const int tipH = std::max(1, int(std::lround(hDip * scale_)));
    const int cx = (anchor.left + anchor.right) / 2;
    const int gap = std::max(4, int(std::lround(4 * scale_)));
    const int left = std::clamp(cx - tipW / 2, int(rect_.left + 4), std::max(int(rect_.left + 4), int(rect_.right - tipW - 4)));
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
