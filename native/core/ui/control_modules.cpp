// The control centre's optional modules (controlRows, control_rows.h): under the connections, in rows
// of four cells, each module a round button (its symbol; its name and state over it while the pointer
// is), a tile (a round switch with its name and state, as macOS's tiles) or a wide tile across the row.
// Stage Manager's goes to the core; the system's switches (shell/quick_toggles) are read when the
// centre opens and flipped on the slow worker, shown flipped at once; the actions (a screenshot, a
// recording, the calculator, Windows' Settings) close the centre and start.
#include "ui/control_center.h"
#include "design_tokens.h"

#include "localization.h"
#include "log.h"
#include "shell/quick_toggles.h"
#include "shell/system_chrome.h"
#include "ui/control_layout.h"

#include <algorithm>
#include <cstdint>

namespace atrium {

namespace {

using control::kGap;
using control::kModuleH;
using control::kPad;
using control::kTopH;
using control::kW;
// The modules' symbols: one size everywhere (the round buttons' and the tiles'), a tile's on the leading column.
constexpr float kIcon = design::kIconLgBox;

struct ModuleSpec {
    const wchar_t* id;
    Icon icon;
    const wchar_t* title;
    const wchar_t* action = nullptr; // what it starts (a URI); none: a switch
    uint32_t tint = 0;               // its colour when on, as iOS's (airplane mode orange, Do Not Disturb indigo); 0: the accent
};
constexpr ModuleSpec kSpecs[] = {
    {L"stage", Icon::WindowStack, L"Stage Manager"},
    {L"energysaver", Icon::Leaf, L"Energy saver"},
    {L"darkmode", Icon::Moon, L"Dark mode"},
    {L"hotspot", Icon::AccessPoint, L"Mobile hotspot"},
    {L"dnd", Icon::BellOff, L"Do Not Disturb", nullptr, design::kColorIndigo},
    {L"airplane", Icon::Plane, L"Airplane mode", nullptr, design::kColorOrange},
    {L"hideicons", Icon::EyeOff, L"Hide desktop icons"},
    {L"screenshot", Icon::Scissors, L"Screenshot", L"ms-screenclip:"},
    {L"record", Icon::Record, L"Screen recording", L"ms-screenclip://capture/video?user-agent=Atrium"},
    {L"calculator", Icon::Calculator, L"Calculator", L"calculator:"},
    {L"settings", Icon::Settings, L"Settings", L"ms-settings:"},
};

const ModuleSpec* Spec(const std::wstring& id)
{
    const auto* const it = std::ranges::find_if(kSpecs, [&](const ModuleSpec& s) { return id == s.id; });
    return it == std::end(kSpecs) ? nullptr : &*it;
}

using kit::Alpha;

D2D1_COLOR_F Lit(const ModuleSpec& spec, const Theme& t) { return spec.tint ? kit::Argb(spec.tint) : t.accent; }

// The system's switches; may block (worker thread).
std::optional<bool> ReadSwitch(const std::wstring& id)
{
    if (id == L"energysaver")
        return ReadEnergySaver();
    if (id == L"darkmode")
        return ReadDarkMode();
    if (id == L"hotspot")
        return ReadMobileHotspot();
    if (id == L"airplane")
        return ReadAirplaneMode();
    if (id == L"hideicons")
        return ReadDesktopIconsHidden();
    return std::nullopt;
}

bool SetSwitch(const std::wstring& id, bool on)
{
    if (id == L"energysaver")
        return SetEnergySaver(on);
    if (id == L"darkmode")
        return SetDarkMode(on);
    if (id == L"hotspot")
        return SetMobileHotspot(on);
    if (id == L"hideicons")
        return SetDesktopIconsHidden(on);
    return id == L"airplane" && SetAirplaneMode(on);
}

// What an action's tile says under its name.
const wchar_t* ActionNote(const std::wstring& id)
{
    if (id == L"screenshot")
        return L"Snip part of the screen";
    if (id == L"record")
        return L"Record the screen";
    if (id == L"calculator")
        return L"Open Calculator";
    return L"Open Windows Settings";
}

std::wstring ModuleStateText(const ModuleSpec& spec, bool wide, bool stageOn, bool stageRight, bool known, const std::optional<bool>& on)
{
    if (spec.action)
        return Tr(ActionNote(spec.id));
    if (std::wstring(spec.id) == L"stage" && wide)
        return stageOn ? (stageRight ? Tr(L"On · recent apps on the right") : Tr(L"On · recent apps on the left")) : Tr(L"Off");
    if (!known)
        return L"…";
    if (!on)
        return Tr(L"Unavailable");
    return *on ? Tr(L"On") : Tr(L"Off");
}

} // namespace

void ControlCenter::SetDoNotDisturb(bool on)
{
    if (dndOn_ == on)
        return;
    dndOn_ = on;
    moduleOn_[L"dnd"] = on;
    if (surface_.Visible())
        surface_.Invalidate();
}

void ControlCenter::SetModules(std::vector<std::wstring> rows, int buttonSize)
{
    const float size = float(std::clamp(buttonSize, 56, 70));
    if (rows == moduleRowsText_ && size == buttonSize_)
        return;
    buttonSize_ = size;
    moduleRowsText_ = std::move(rows);
    int count = 0;
    places_ = PlaceControlRows(moduleRowsText_, &count);
    std::erase_if(places_, [](const ControlPlace& p) { return !Spec(p.id); });
    moduleRows_ = count;
    if (surface_.Visible())
        Close(); // its size changes: the next opening lays it out anew
}

float ControlCenter::ModulesHeight() const { return float(moduleRows_) * (kModuleH + kGap); }

// A module's state now: on, off, or unavailable (none); `known` once read.
std::optional<bool> ControlCenter::ModuleOn(const std::wstring& id, bool& known) const
{
    const auto read = moduleOn_.find(id);
    const bool action = Spec(id) && Spec(id)->action;
    known = id == L"stage" || id == L"dnd" || action || read != moduleOn_.end();
    if (action)
        return false;
    if (id == L"stage")
        return stageOn_;
    if (read != moduleOn_.end())
        return read->second;
    if (id == L"dnd")
        return dndOn_;
    return std::nullopt;
}

std::vector<ShapeDip> ControlCenter::ModuleShapes() const
{
    // Four cells to a row; a round button is a circle in its cell's middle (buttonSize_ across, its row kModuleH tall).
    const float cellW = (kW - 3 * kGap) / 4, modR = std::min(radius_, design::kRadiusXl), d = buttonSize_;
    std::vector<ShapeDip> shapes;
    for (const ControlPlace& p : places_) {
        const float left = float(p.cell) * (cellW + kGap), top = kTopH + kGap + float(p.row) * (kModuleH + kGap);
        if (p.form == ModuleForm::Circle) {
            const float x = left + (cellW - d) / 2, y = top + (kModuleH - d) / 2;
            shapes.push_back({D2D1::RectF(x, y, x + d, y + d), d / 2});
        } else {
            shapes.push_back({D2D1::RectF(left, top, left + float(p.span) * cellW + float(p.span - 1) * kGap, top + kModuleH), modR});
        }
    }
    return shapes;
}

void ControlCenter::PaintModules(Canvas& c, const Theme& t)
{
    const std::vector<ShapeDip> shapes = ModuleShapes();
    for (size_t i = 0; i < shapes.size() && i < places_.size(); ++i)
        PaintModule(c, t, places_[i], shapes[i]);
}

void ControlCenter::PaintModule(Canvas& c, const Theme& t, const ControlPlace& place, const ShapeDip& shape)
{
    const ModuleSpec& spec = *Spec(place.id);
    const D2D1_RECT_F r = shape.rect;
    bool known = false;
    const std::optional<bool> on = ModuleOn(place.id, known);
    const bool live = place.id == L"stage" || place.id == L"dnd" || on.has_value(); // unknown yet or unavailable: nothing to press
    const std::wstring hit = place.id == L"stage" ? std::wstring(L"stage") : L"mod:" + place.id;
    const kit::State s = live ? states_.Of(c, hit, hover_ == hit, pressed_ == hit) : kit::State{};
    const bool lit = on.value_or(false);
    const D2D1_COLOR_F mark = lit ? t.accentText : known && !on ? t.faint : t.text;
    if (live)
        hits_.push_back({r, hit});
    const D2D1_COLOR_F tint = Lit(spec, t);
    const bool halo = c.halo;
    if (place.form == ModuleForm::Circle) {
        // As macOS's: off, a faint plate under the symbol; on, the whole button in its colour. Its name and
        // state show over it (PaintModuleTip).
        const float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, rad = (r.right - r.left) / 2;
        if (lit) {
            c.Circle(cx, cy, rad, Alpha(tint, 0.85f));
            if (s.press > 0.005f)
                c.Circle(cx, cy, rad, kit::Plate(t, kit::State{0.f, s.press}));
        } else {
            c.Circle(cx, cy, rad, kit::Mix(kit::Mix(t.card, t.cardHot, s.hover), t.press, s.press));
        }
        c.halo = halo && !lit;
        c.BeginGroup(1, kit::PressScale(s.press), cx, cy);
        c.Icon(spec.icon, D2D1::RectF(cx - kIcon, cy - kIcon, cx + kIcon, cy + kIcon), kIconLg, mark);
        c.EndGroup();
        c.halo = halo;
        return;
    }
    // A tile: on, the whole of it lit (as Windows' quick settings), its words and symbol white.
    if (lit) {
        c.Fill(r, shape.radius, Alpha(tint, 0.85f));
        if (s.press > 0.005f)
            c.Fill(r, shape.radius, kit::Plate(t, kit::State{0.f, s.press}));
    } else {
        c.Fill(r, shape.radius, kit::Plate(t, s));
    }
    const float ix = r.left + control::kLeadX, cy = (r.top + r.bottom) / 2;
    c.halo = halo && !lit;
    c.Icon(spec.icon, D2D1::RectF(ix - kIcon, cy - kIcon, ix + kIcon, cy + kIcon), kIconLg, mark);
    const std::wstring state = ModuleStateText(spec, place.form == ModuleForm::Wide, stageOn_, stageRight_, known, on);
    const float tx = r.left + control::kTextX;
    c.Text(Tr(spec.title), D2D1::RectF(tx, cy - 18, r.right - kPad, cy), design::kTypeBody, lit ? t.accentText : t.text, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    c.Text(state, D2D1::RectF(tx, cy, r.right - kPad, cy + 18), design::kTypeFootnote, lit ? kit::AccentSubtext(t) : t.subtext);
    c.halo = halo;
}

// A round button's name and state, on a small plate over it while the pointer is on it.
void ControlCenter::PaintModuleTip(Canvas& c, const Theme& t)
{
    const std::vector<ShapeDip> shapes = ModuleShapes();
    for (size_t i = 0; i < shapes.size() && i < places_.size(); ++i) {
        const ControlPlace& place = places_[i];
        if (place.form != ModuleForm::Circle)
            continue;
        bool known = false;
        const std::optional<bool> on = ModuleOn(place.id, known);
        const bool live = place.id == L"stage" || place.id == L"dnd" || on.has_value();
        const std::wstring hit = place.id == L"stage" ? std::wstring(L"stage") : L"mod:" + place.id;
        const float hv = live ? states_.Hover(c, hit, hover_ == hit) : 0.f;
        if (hv < 0.01f)
            continue;
        const ModuleSpec& spec = *Spec(place.id);
        std::wstring text = Tr(spec.title);
        if (!spec.action)
            text += L" · " + ModuleStateText(spec, false, stageOn_, stageRight_, known, on);
        const D2D1_RECT_F r = shapes[i].rect;
        const D2D1_SIZE_F sz = kit::TooltipSize(c, text);
        const float w = sz.width, h = sz.height;
        const float cx = std::clamp((r.left + r.right) / 2, w / 2 + 2, kW - w / 2 - 2);
        const float bottom = r.top - design::kControlTooltipGap;
        const D2D1_RECT_F tip = D2D1::RectF(cx - w / 2, bottom - h, cx + w / 2, bottom);
        c.BeginGroup(hv, 1, cx, tip.bottom);
        kit::Tooltip(c, t, tip, text);
        c.EndGroup();
    }
}

void ControlCenter::ReadModules()
{
    std::vector<std::wstring> ids;
    for (const ControlPlace& p : places_)
        if (p.id != L"stage" && !Spec(p.id)->action)
            ids.push_back(p.id);
    if (ids.empty())
        return;
    const bool dndLocal = dndOn_;
    const bool ours = quietIsOurs && quietIsOurs();
    slowWorker_.Post(L"modules", [this, ids = std::move(ids), dndLocal, ours] {
        std::map<std::wstring, std::optional<bool>> read;
        for (const std::wstring& id : ids) {
            if (id == L"dnd")
                read[id] = dndLocal ? true : (ours ? false : IsQuietProfileActive(QuietProfile()));
            else
                read[id] = ReadSwitch(id);
        }
        PostResult(WM_CC_MODULES, [&] { moduleSlot_ = std::move(read); });
    });
}

// An action: the centre closes, then it starts (a capture once the centre has gone from the screen).
void ControlCenter::RunAction(const std::wstring& id)
{
    const ModuleSpec* spec = Spec(id);
    if (!spec || !spec->action)
        return;
    const bool capture = id == L"screenshot" || id == L"record";
    Close();
    if (!capture) {
        OpenUri(spec->action);
        return;
    }
    fastWorker_.Post({}, [this, uri = spec->action] {
        if (WaitForSingleObject(stopEvent_, 350) == WAIT_TIMEOUT)
            OpenUri(uri);
    });
}

void ControlCenter::FlipDnd()
{
    if (moduleBusy_.contains(L"dnd"))
        return;
    const auto it = moduleOn_.find(L"dnd");
    const bool cur = it != moduleOn_.end() && it->second.has_value() ? *it->second : dndOn_;
    const bool want = !cur;
    dndOn_ = want;
    moduleOn_[L"dnd"] = want;
    moduleBusy_.insert(L"dnd");
    surface_.Invalidate();
    if (onDnd)
        onDnd(want);
    const bool ours = quietIsOurs && quietIsOurs();
    slowWorker_.Post({}, [this, want, ours] {
        if (!ours && !SetQuietProfile(want ? kQuietProfile : kQuietProfileOff))
            Log(L"control: dnd could not be switched %s in Windows", want ? L"on" : L"off");
        PostResult(WM_CC_MODULES, [&] {
            if (!moduleSlot_)
                moduleSlot_.emplace();
            (*moduleSlot_)[L"dnd"] = want;
        });
    });
}

void ControlCenter::FlipModule(const std::wstring& id)
{
    if (const ModuleSpec* spec = Spec(id); spec && spec->action) {
        RunAction(id);
        return;
    }
    if (id == L"dnd") {
        FlipDnd();
        return;
    }
    const auto it = moduleOn_.find(id);
    if (it == moduleOn_.end() || !it->second || moduleBusy_.contains(id))
        return;
    const bool want = !*it->second;
    it->second = want; // shown flipped at once
    moduleBusy_.insert(id);
    surface_.Invalidate();
    slowWorker_.Post({}, [this, id, want] {
        const bool switched = SetSwitch(id, want);
        if (!switched)
            Log(L"control: %s could not be switched %s", id.c_str(), want ? L"on" : L"off");
        if (id == L"airplane" && !switched)
            OpenUri(L"ms-settings:network-airplanemode");
        std::optional<bool> now = ReadSwitch(id);
        // Plugged in, Windows keeps energy saver to its own switch (the threshold only counts on battery):
        // the threshold goes back and its settings page opens instead.
        if (id == L"energysaver" && want && now == false) {
            SetEnergySaver(false);
            OpenUri(L"ms-settings:batterysaver");
        }
        PostResult(WM_CC_MODULES, [&] {
            if (!moduleSlot_)
                moduleSlot_.emplace();
            (*moduleSlot_)[id] = now;
        });
    });
}

void ControlCenter::TakeModules()
{
    auto read = TakeResult(moduleSlot_);
    if (!read)
        return;
    bool airplaneChanged = false;
    for (auto& [id, on] : *read) {
        if (id == L"dnd" && on.has_value())
            dndOn_ = *on;
        if (id == L"airplane" && moduleBusy_.contains(id))
            airplaneChanged = true;
        moduleOn_[id] = on;
        moduleBusy_.erase(id);
    }
    if (airplaneChanged) {
        if (onChanged)
            onChanged();
        if (surface_.Visible())
            SetTimer(surface_.Hwnd(), kRadioRefreshTimer, 900, nullptr);
    }
    if (surface_.Visible())
        surface_.Invalidate();
}

} // namespace atrium
