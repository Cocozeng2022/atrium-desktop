// What each desktop widget draws, after macOS's widgets: clear glass with its
// ink and a few of macOS's colours. desktop_widgets owns the windows, the grid,
// the input and the saved layout.
#pragma once

#include "icon_image.h"
#include "shell/bluetooth_batteries.h"
#include "shell/desktop_shelf.h"
#include "shell/lunar.h"
#include "shell/media_snapshot.h"
#include "shell/network_monitor.h"
#include "shell/system_status.h"
#include "shell/weather.h"
#include "design_tokens.h"
#include "ui/kit.h"
#include "ui/surface.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace atrium {

// Music: the session playing, as the now-playing card shows it. DeskFiles, DeskApps: the desktop's files
// and its apps' shortcuts gathered into a box (desktop organizers).
// New kinds go last: HandleAddWidgetMessage accepts up to DeskApps.
enum class WidgetKind { Clock, Calendar, Battery, Digital, System, Notes, Reminders, Photos, Weather, Bluetooth, Network, Music, DeskFiles, DeskApps };
enum class WidgetSize { Small, Medium, Large };
// Glass: the bar's clear glass, its ink adapting to what shows through. Dusk: the same glass
// dimmed by a dark veil, everything on it white (macOS's dimmed desktop widgets). Color: each
// widget's own opaque face, white or (weather) its sky, as macOS's full-colour widgets.
enum class WidgetMaterial { Glass, Dusk, Color };

// macOS's grid: a small widget is a square, a medium one two squares wide, a
// large one two by two (DIP).
constexpr float kWidgetCell = design::kWidgetCell, kWidgetGap = design::kWidgetGap, kWidgetRadius = design::kRadiusXl;
inline int WidgetCols(WidgetSize s) { return s == WidgetSize::Small ? 1 : 2; }
inline int WidgetRows(WidgetSize s) { return s == WidgetSize::Large ? 2 : 1; }
inline float WidgetWidth(WidgetSize s) { return float(WidgetCols(s)) * kWidgetCell + float(WidgetCols(s) - 1) * kWidgetGap; }
inline float WidgetHeight(WidgetSize s) { return float(WidgetRows(s)) * kWidgetCell + float(WidgetRows(s) - 1) * kWidgetGap; }
bool WidgetSupports(WidgetKind kind, WidgetSize size);

struct WidgetGridSlot {
    WidgetSize size = WidgetSize::Small;
    int savedCol = 0;
    int savedRow = 0;
    int col = 0;
    int row = 0;
    bool overflowHidden = false;
};

// Two-pass grid refit onto `cols x rows`: pass 1 locks every widget whose saved (savedCol, savedRow)
// still fits so overflowing widgets never evict valid placements; pass 2 assigns remaining widgets
// to the nearest non-overlapping cell or marks overflowHidden while preserving savedCol/savedRow.
inline void RefitWidgetGrid(std::vector<WidgetGridSlot>& items, int cols, int rows)
{
    cols = (std::max)(1, cols);
    rows = (std::max)(1, rows);
    std::vector<size_t> placed;
    placed.reserve(items.size());
    std::vector<size_t> displaced;
    auto fits = [&](const WidgetGridSlot& item, int c, int r) {
        const int spanC = WidgetCols(item.size);
        const int spanR = WidgetRows(item.size);
        if (c < 0 || r < 0 || c + spanC > cols || r + spanR > rows)
            return false;
        for (size_t j : placed) {
            const WidgetGridSlot& o = items[j];
            if (c < o.col + WidgetCols(o.size) && o.col < c + spanC && r < o.row + WidgetRows(o.size) && o.row < r + spanR)
                return false;
        }
        return true;
    };
    for (size_t i = 0; i < items.size(); ++i) {
        WidgetGridSlot& item = items[i];
        if (fits(item, item.savedCol, item.savedRow)) {
            item.col = item.savedCol;
            item.row = item.savedRow;
            item.overflowHidden = false;
            placed.push_back(i);
        } else {
            displaced.push_back(i);
        }
    }
    for (size_t i : displaced) {
        WidgetGridSlot& item = items[i];
        int bestC = 0, bestR = 0;
        double bestDist = 1e18;
        bool found = false;
        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                if (!fits(item, c, r))
                    continue;
                const double dc = double(c - item.savedCol);
                const double dr = double(r - item.savedRow);
                const double d = dc * dc + dr * dr;
                if (!found || d < bestDist) {
                    bestDist = d;
                    bestC = c;
                    bestR = r;
                    found = true;
                }
            }
        }
        if (found) {
            item.col = bestC;
            item.row = bestR;
            item.overflowHidden = false;
            placed.push_back(i);
        } else {
            item.overflowHidden = true;
        }
    }
}

// The cities a world clock can show, each with its Windows time zone.
struct WorldCity {
    const wchar_t* name;
    const wchar_t* zone;
};
const std::vector<WorldCity>& WorldCities();
inline std::wstring CanonicalCity(const std::wstring& name)
{
    static constexpr std::pair<const wchar_t*, const wchar_t*> kLegacy[] = {
        {L"北京", L"Beijing"},       {L"上海", L"Shanghai"},
        {L"香港", L"Hong Kong"},     {L"台北", L"Taipei"},
        {L"东京", L"Tokyo"},         {L"首尔", L"Seoul"},
        {L"新加坡", L"Singapore"},   {L"曼谷", L"Bangkok"},
        {L"新德里", L"New Delhi"},   {L"迪拜", L"Dubai"},
        {L"莫斯科", L"Moscow"},      {L"伊斯坦布尔", L"Istanbul"},
        {L"开罗", L"Cairo"},         {L"约翰内斯堡", L"Johannesburg"},
        {L"柏林", L"Berlin"},        {L"巴黎", L"Paris"},
        {L"伦敦", L"London"},        {L"圣保罗", L"São Paulo"},
        {L"纽约", L"New York"},      {L"多伦多", L"Toronto"},
        {L"芝加哥", L"Chicago"},     {L"丹佛", L"Denver"},
        {L"洛杉矶", L"Los Angeles"}, {L"温哥华", L"Vancouver"},
        {L"安克雷奇", L"Anchorage"}, {L"檀香山", L"Honolulu"},
        {L"悉尼", L"Sydney"},        {L"墨尔本", L"Melbourne"},
        {L"奥克兰", L"Auckland"},
    };
    for (const auto& [legacy, canonical] : kLegacy)
        if (name == legacy)
            return canonical;
    return name;
}
// The world clocks of a widget (the medium Clock shows four, the medium Digital three): its own
// choice where it made one, else the defaults.
bool HasWorldClocks(WidgetKind kind, WidgetSize size);
std::vector<std::wstring> WidgetCities(WidgetKind kind, const std::vector<std::wstring>& chosen);

struct Reminder {
    std::wstring text;
    bool done = false;
};

// A widget's own content and its editing state.
inline constexpr size_t kNoSelection = size_t(-1);

struct WidgetContent {
    std::wstring text;           // notes
    std::vector<Reminder> items; // reminders
    std::wstring folder;         // photos: the folder (empty: Pictures)
    std::vector<std::wstring> cities; // world clocks: their cities (WorldCities' names; empty: the defaults)
    std::wstring photo;          // the photo shown
    std::shared_ptr<const IconImage> image; // it, cropped and scaled to the widget
    std::wstring imageKey;       // the canvas's cache key of `image`
    bool editing = false;
    int item = -1;     // reminders: the item being edited
    size_t caret = 0;  // in the text being edited
    size_t anchor = kNoSelection; // notes: the selection's other end (kNoSelection: none)
    // Notes: where the pointer pressed or dragged (content DIP), turned into the caret by the next paint
    // (its layout); `placeExtends` keeps the anchor (a drag, Shift+click).
    std::optional<D2D1_POINT_2F> place;
    bool placeExtends = false;
    bool caretOn = true; // blinking
    float scroll = 0;   // reminders, the organizers: viewport offset, not saved
    std::vector<ShelfPin> pins; // the organizers: what was added to them (saved)
    std::vector<std::wstring> hidden; // the organizers: desktop items removed from this box (saved)
    std::vector<std::wstring> order;  // the organizers: custom item order by path (saved)
    bool hideNames = false;     // the organizers: the icons without their names (saved)
    std::optional<D2D1_POINT_2F> pointer; // the organizers: the pointer over the widget (content DIP), its item lit
    bool dropHover = false;               // the organizers: external files hovering over the widget
    std::wstring dragPath;                // the organizers: path of the icon being reordered
    std::optional<D2D1_POINT_2F> dragAt;  // the organizers: floating drag position (content DIP)
    int dragTarget = -1;                  // the organizers: the gap the dragged icon would fill (in the list without it)
    // The organizers: where each icon is drawn (its cell's top left, unscrolled), gliding to its cell as
    // Launchpad's tiles do; a dropped icon glides home from where it was let go (dropFrom, content DIP).
    std::unordered_map<std::wstring, D2D1_POINT_2F> slide;
    double slideMs = 0;
    std::wstring dropPath;
    std::optional<D2D1_POINT_2F> dropFrom;
    kit::States states; // interactive hover/drop states for the organizers
};

// What every widget may show.
struct WidgetWorld {
    SYSTEMTIME now{};
    std::wstring city; // the local time zone's first city
    const ChineseCalendar* lunar = nullptr;
    SystemStatus status;
    float cpu = 0, memory = 0, disk = 0; // in use, 0..1
    double memoryGb = 0, memoryTotalGb = 0, diskFreeGb = 0;
    Weather weather; // the forecast (weather.ok false: none yet)
    std::vector<BluetoothBattery> bluetooth; // the connected devices' batteries
    bool bluetoothRead = false;              // false until the first reading
    const NetworkMonitor* network = nullptr; // the link's rates and their minute of history
    const MediaSnapshot* media = nullptr;    // the music widget's session (null: not read yet)
    IconImage mediaArt;                      // its art, corners rounded
    uint64_t mediaArtVersion = 0;
    std::optional<D2D1_COLOR_F> mediaTint;   // the art's colour (the card's bars)
    bool mediaLyricsOn = false;              // the player's lyrics turned on from a widget
    std::array<float, 5> mediaBars{};        // the painted music widget's bars (0..1), MusicBars'
    const std::vector<ShelfItem>* shelf = nullptr; // what lies on the desktop (null: not read yet)
};

// Places in a widget that respond to the pointer (content DIP): "toggle:<i>"
// and "item:<i>" (a reminder's circle and text), "add" (a new reminder),
// "text" (the note). "caret" is where the caret is (the input method's window).
struct WidgetHit {
    D2D1_RECT_F rect;
    std::wstring id;
};

constexpr float kReminderTop = 42, kReminderRow = 27, kReminderBottom = 14;
float ReminderScrollMax(const WidgetContent& content, WidgetSize size);
// A desktop organizer's scrolling: how far its grid goes past the widget.
float ShelfScrollMax(WidgetKind kind, WidgetSize size, const WidgetContent& content, const WidgetWorld& world);
float ShelfRowHeight(WidgetKind kind, WidgetSize size, bool hideNames); // a wheel notch scrolls one row
bool ShelfPathEqual(std::wstring_view a, std::wstring_view b);
std::vector<size_t> ShelfVisibleItems(WidgetKind kind, const WidgetContent& content, const std::vector<ShelfItem>& shelf);
int ShelfSlotAt(WidgetKind kind, WidgetSize size, const WidgetContent& content, size_t shownCount, D2D1_POINT_2F pt);
// A dragged icon at the grid's top (-1) or bottom (1) rim: resting there turns the page; 0 elsewhere.
int ShelfDragEdge(WidgetKind kind, WidgetSize size, const WidgetContent& content, D2D1_POINT_2F pt);
float ShelfPageHeight(WidgetKind kind, WidgetSize size, bool hideNames); // the rows the box shows at once
void ShelfReorder(std::vector<std::wstring>& order, const std::vector<std::wstring>& visiblePaths, size_t fromIdx, size_t toIdx, size_t maxEntries);
void ShelfRemoveItem(WidgetContent& content, std::wstring_view path, bool isDesktopItem, size_t maxEntries);
bool ShelfAddPaths(WidgetKind kind, WidgetContent& content, const std::vector<std::wstring>& paths, size_t maxEntries);

bool ResolveWidgetTimeZone(const std::wstring& zoneKey, SYSTEMTIME& out);
SYSTEMTIME ApplyUtcOffsetSeconds(const SYSTEMTIME& utc, int offsetSeconds);

// Paints the content over the widget's glass (the face and the ink of `material` included).
// A weather symbol (WMO `code`) of `size` DIP centred on (cx, cy), in the one colour `ink` (the menu bar's).
void PaintWeatherSymbol(Canvas& c, int code, bool day, float cx, float cy, float size, D2D1_COLOR_F ink);
// The same in macOS's colours (a yellow sun, white or grey clouds, blue rain) over glass whose ink is
// dark or light; event: 1 a sunrise, 2 a sunset.
void PaintWeatherIcon(Canvas& c, int code, bool day, float cx, float cy, float size, int event, bool darkInk);
// A temperature's colour on a day's span: blue when cold, through green and yellow, to red.
D2D1_COLOR_F WeatherTempColor(float celsius);
// Network widget's link speed caption ("1.0 Gbps", "866 Mbps", or empty) and medium-card traffic body
// (down/up rates, 60-second sparkline, session totals), shared with the menu bar's network card.
std::wstring FormatNetworkLink(double mbps);
void PaintNetworkCardBody(Canvas& c, const NetworkSnapshot& net, D2D1_RECT_F box, D2D1_COLOR_F text, D2D1_COLOR_F sub, D2D1_COLOR_F track, D2D1_COLOR_F downInk,
                          D2D1_COLOR_F upInk);
void PaintWidget(Canvas& c, WidgetKind kind, WidgetSize size, WidgetMaterial material, WidgetContent& content, const WidgetWorld& world,
                 std::vector<WidgetHit>& hits);

} // namespace atrium
