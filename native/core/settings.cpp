#include "settings.h"

#include "localization_format.h"
#include "win32_path.h"

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace json = winrt::Windows::Data::Json;

namespace atrium {

namespace {

void ReadStringArrayJson(const json::JsonObject& o, const wchar_t* key, std::vector<std::wstring>& target)
{
    if (o.HasKey(key) && o.GetNamedValue(key).ValueType() == json::JsonValueType::Array) {
        std::vector<std::wstring> items;
        for (const auto& v : o.GetNamedArray(key))
            if (v.ValueType() == json::JsonValueType::String)
                items.emplace_back(v.GetString());
        target = std::move(items);
    }
}

bool ReadTintJson(const json::JsonObject& o, uint32_t& tint)
{
    if (!o.HasKey(L"tint") || o.GetNamedValue(L"tint").ValueType() != json::JsonValueType::String)
        return false;
    std::wstring t(o.GetNamedString(L"tint"));
    auto hex = [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); };
    if (t.size() != 7 || t[0] != L'#' || !std::all_of(t.begin() + 1, t.end(), hex))
        return false;
    tint = static_cast<uint32_t>(wcstoul(t.c_str() + 1, nullptr, 16));
    return true;
}

std::wstring TintText(uint32_t tint)
{
    wchar_t text[8];
    swprintf_s(text, L"#%06X", tint & 0xFFFFFF);
    return text;
}

// A surface's own material (materialTaskbar, ...): an object, its missing values the
// global material's; null: none, the global one; anything else keeps what there was.
void ReadMaterialsJson(const json::JsonObject& o, Settings& s)
{
    for (size_t i = 1; i < kMaterialSurfaces; ++i) {
        const wchar_t* key = kMaterialKeys[i];
        if (!o.HasKey(key))
            continue;
        const auto type = o.GetNamedValue(key).ValueType();
        if (type == json::JsonValueType::Null) {
            s.materials[i].reset();
            continue;
        }
        if (type != json::JsonValueType::Object)
            continue;
        const json::JsonObject m = o.GetNamedObject(key);
        Material out = s.MaterialFor(MaterialSurface::Global);
        auto num = [&](const wchar_t* k, double& v) {
            if (m.HasKey(k) && m.GetNamedValue(k).ValueType() == json::JsonValueType::Number)
                v = m.GetNamedNumber(k);
        };
        if (m.HasKey(L"preset") && m.GetNamedValue(L"preset").ValueType() == json::JsonValueType::String)
            out.preset = std::wstring(m.GetNamedString(L"preset"));
        num(L"transparency", out.transparency);
        num(L"blur", out.blur);
        num(L"refraction", out.refraction);
        num(L"edge", out.edge);
        num(L"dispersion", out.dispersion);
        num(L"highlight", out.highlight);
        num(L"shadow", out.shadow);
        ReadTintJson(m, out.tint);
        s.materials[i] = std::move(out);
    }
}

void WriteMaterialsJson(const json::JsonObject& o, const Settings& s)
{
    for (size_t i = 1; i < kMaterialSurfaces; ++i) {
        if (!s.materials[i]) {
            o.SetNamedValue(kMaterialKeys[i], json::JsonValue::CreateNullValue());
            continue;
        }
        const Material& m = *s.materials[i];
        json::JsonObject e;
        auto num = [&](const wchar_t* k, double v) { e.SetNamedValue(k, json::JsonValue::CreateNumberValue(v)); };
        e.SetNamedValue(L"preset", json::JsonValue::CreateStringValue(m.preset));
        num(L"transparency", m.transparency);
        num(L"blur", m.blur);
        num(L"refraction", m.refraction);
        num(L"edge", m.edge);
        num(L"dispersion", m.dispersion);
        num(L"highlight", m.highlight);
        num(L"shadow", m.shadow);
        e.SetNamedValue(L"tint", json::JsonValue::CreateStringValue(TintText(m.tint)));
        o.SetNamedValue(kMaterialKeys[i], e);
    }
}

// The ranges of the material's values (the global one's and each surface's).
void ClampMaterial(Material& m)
{
    auto c = [](double& v, double lo, double hi, double fallback) {
        v = v != v ? fallback : std::clamp(v, lo, hi); // NaN -> fallback
    };
    const Material d;
    c(m.transparency, 0, 1, d.transparency);
    c(m.blur, 0, 1, d.blur);
    c(m.refraction, 0, 60, d.refraction);
    c(m.edge, 1, 80, d.edge);
    c(m.dispersion, 0, 0.5, d.dispersion);
    c(m.highlight, 0, 1, d.highlight);
    c(m.shadow, 0, 1, d.shadow);
    m.tint &= 0xFFFFFF;
    if (m.preset != L"liquid" && m.preset != L"frosted")
        m.preset = L"custom";
}

// Global's is always none: the global material is Settings' own fields.
void ClampMaterials(std::array<std::optional<Material>, kMaterialSurfaces>& materials)
{
    materials[size_t(MaterialSurface::Global)].reset();
    for (auto& m : materials)
        if (m)
            ClampMaterial(*m);
}

void ReadBarSettingsJson(const json::JsonObject& o, Settings& s)
{
    auto num = [&](const wchar_t* k, double& v) {
        if (o.HasKey(k) && o.GetNamedValue(k).ValueType() == json::JsonValueType::Number)
            v = o.GetNamedNumber(k);
    };
    if (o.HasKey(L"preset") && o.GetNamedValue(L"preset").ValueType() == json::JsonValueType::String)
        s.preset = std::wstring(o.GetNamedString(L"preset"));
    num(L"transparency", s.transparency);
    num(L"cornerRadius", s.cornerRadius);
    num(L"blur", s.blur);
    num(L"refraction", s.refraction);
    num(L"edge", s.edge);
    num(L"dispersion", s.dispersion);
    num(L"highlight", s.highlight);
    num(L"shadow", s.shadow);
    num(L"width", s.width);
    num(L"height", s.height);
    num(L"margin", s.margin);
    ReadTintJson(o, s.tint);
    num(L"iconSize", s.iconSize);
    num(L"iconSpacing", s.iconSpacing);
    num(L"magnify", s.magnify);
    auto flag = [&](const wchar_t* k, bool& v) {
        if (o.HasKey(k) && o.GetNamedValue(k).ValueType() == json::JsonValueType::Boolean)
            v = o.GetNamedBoolean(k);
    };
    flag(L"hoverRise", s.hoverRise);
    flag(L"riseNear", s.riseNear);
    flag(L"magnifyNear", s.magnifyNear);
    flag(L"showStart", s.showStart);
    flag(L"startTray", s.startTray);
    flag(L"startStatus", s.startStatus);
    flag(L"startCentered", s.startCentered);
    flag(L"startWithBar", s.startWithBar);
    flag(L"startHideLabels", s.startHideLabels);
    if (o.HasKey(L"startSize") && o.GetNamedValue(L"startSize").ValueType() == json::JsonValueType::String)
        s.startSize = std::wstring(o.GetNamedString(L"startSize"));
    if (o.HasKey(L"startIcon") && o.GetNamedValue(L"startIcon").ValueType() == json::JsonValueType::String)
        s.startIcon = std::wstring(o.GetNamedString(L"startIcon"));
    flag(L"showClock", s.showClock);
    flag(L"showClockSeconds", s.showClockSeconds);
    flag(L"showTray", s.showTray);
    flag(L"showStatus", s.showStatus);
    flag(L"showNotifications", s.showNotifications);
    flag(L"showDesktop", s.showDesktop);
    flag(L"autoWidth", s.autoWidth);
    flag(L"showRunning", s.showRunning);
    num(L"notifyTimeout", s.notifyTimeout);
    num(L"taskbarAppVolumeStep", s.taskbarAppVolumeStep);
    flag(L"notifyAlways", s.notifyAlways);
    num(L"nearEnter", s.nearEnter);
    num(L"nearLeave", s.nearLeave);
    flag(L"notifyHideBody", s.notifyHideBody);
    flag(L"notifyShowIcon", s.notifyShowIcon);
    flag(L"notifyFullscreen", s.notifyFullscreen);
    flag(L"imeStatus", s.imeStatus);
    flag(L"imeBubble", s.imeBubble);
}

void ReadModuleSettingsJson(const json::JsonObject& o, Settings& s)
{
    auto flag = [&](const wchar_t* k, bool& v) {
        if (o.HasKey(k) && o.GetNamedValue(k).ValueType() == json::JsonValueType::Boolean)
            v = o.GetNamedBoolean(k);
    };
    // Version 1 saved the old default (off) along with everything else; from
    // version 2 the notifications are on unless turned off since.
    bool v1 = o.HasKey(L"version") && o.GetNamedValue(L"version").ValueType() == json::JsonValueType::Number && o.GetNamedNumber(L"version") < 2;
    if (!v1)
        flag(L"notifyListener", s.notifyListener);
    flag(L"notifyWeChat", s.notifyWeChat);
    flag(L"wechatBlockOfficial", s.wechatBlockOfficial);
    flag(L"wechatReadDb", s.wechatReadDb);
    flag(L"notifyFeishu", s.notifyFeishu);
    flag(L"notifyQQ", s.notifyQQ);
    flag(L"notifyWeCom", s.notifyWeCom);
    flag(L"notifyDingTalk", s.notifyDingTalk);
    flag(L"attentionLight", s.attentionLight);
    flag(L"attentionBounce", s.attentionBounce);
    flag(L"moonrise", s.moonrise);
    flag(L"moonriseGameHide", s.moonriseGameHide);
    flag(L"moonClickThrough", s.moonClickThrough);
    flag(L"moonNoAutoFall", s.moonNoAutoFall);
    if (o.HasKey(L"moonQuality") && o.GetNamedValue(L"moonQuality").ValueType() == json::JsonValueType::String)
        s.moonQuality = std::wstring(o.GetNamedString(L"moonQuality"));
    if (o.HasKey(L"moonEdge") && o.GetNamedValue(L"moonEdge").ValueType() == json::JsonValueType::String)
        s.moonEdge = std::wstring(o.GetNamedString(L"moonEdge"));
    flag(L"barBadges", s.barBadges);
    flag(L"bar", s.bar);
    flag(L"widgets", s.widgets);
    flag(L"widgetsOnRight", s.widgetsOnRight);
    flag(L"stageManager", s.stageManager);
    flag(L"stageOnRight", s.stageOnRight);
    flag(L"stageOuterEdge", s.stageOuterEdge);
    flag(L"stageAutoHide", s.stageAutoHide);
    flag(L"stageMinimize", s.stageMinimize);
    flag(L"stageDragMerge", s.stageDragMerge);
    flag(L"stageAvoid", s.stageAvoid);
    flag(L"stageCloseButton", s.stageCloseButton);
    flag(L"stageScrollWrap", s.stageScrollWrap);
    flag(L"stageNotFullscreen", s.stageNotFullscreen);
    flag(L"hideTaskbar", s.hideTaskbar);
    flag(L"hideTaskbarKeepWindow", s.hideTaskbarKeepWindow);
    flag(L"genieMinimize", s.genieMinimize);
    if (o.HasKey(L"genieSpeed") && o.GetNamedValue(L"genieSpeed").ValueType() == json::JsonValueType::String)
        s.genieSpeed = std::wstring(o.GetNamedString(L"genieSpeed"));
    flag(L"windowPeek", s.windowPeek);
    flag(L"barDodge", s.barDodge);
    flag(L"barReserve", s.barReserve);
    flag(L"barFullscreenHide", s.barFullscreenHide);
    flag(L"desktopIconsAvoid", s.desktopIconsAvoid);
    flag(L"hideBanners", s.hideBanners);
    flag(L"trayHost", s.trayHost);
    ReadStringArrayJson(o, L"stageExcluded", s.stageExcluded);
    flag(L"remoteVisible", s.remoteVisible);
    if (!o.HasKey(L"remoteAuto") && (o.HasKey(L"rustDeskAuto") || o.HasKey(L"uuAuto"))) {
        bool rust = false, uu = false;
        flag(L"rustDeskAuto", rust);
        flag(L"uuAuto", uu);
        s.remoteAuto = rust || uu;
    } else {
        flag(L"remoteAuto", s.remoteAuto);
    }
    flag(L"pauseDuringGames", s.pauseDuringGames);
    flag(L"winKeyStart", s.winKeyStart);
    flag(L"winNumbers", s.winNumbers);
    flag(L"startOnLogin", s.startOnLogin);
    flag(L"autoUpdate", s.autoUpdate);
}

// An array of pinned apps under `key` (pins, menuBarApps); false when there is none.
bool ReadPinArrayJson(const json::JsonObject& o, const wchar_t* key, std::vector<PinnedApp>& out)
{
    if (!o.HasKey(key) || o.GetNamedValue(key).ValueType() != json::JsonValueType::Array)
        return false;
    std::vector<PinnedApp> pins;
    for (const auto& v : o.GetNamedArray(key)) {
        if (v.ValueType() != json::JsonValueType::Object)
            continue;
        auto e = v.GetObject();
        auto str = [&](const wchar_t* k) {
            return e.HasKey(k) && e.GetNamedValue(k).ValueType() == json::JsonValueType::String ? std::wstring(e.GetNamedString(k)) : std::wstring();
        };
        PinnedApp p{str(L"name"), str(L"path"), str(L"args"), str(L"aumid")};
        if (e.HasKey(L"multipleWindows") && e.GetNamedValue(L"multipleWindows").ValueType() == json::JsonValueType::Boolean)
            p.multipleWindows = e.GetNamedBoolean(L"multipleWindows");
        if (!p.path.empty() || !p.aumid.empty())
            pins.push_back(std::move(p));
    }
    out = std::move(pins);
    return true;
}

void ReadPinsJson(const json::JsonObject& o, Settings& s)
{
    if (std::vector<PinnedApp> pins; ReadPinArrayJson(o, L"pins", pins))
        s.pins = std::move(pins);
    ReadPinArrayJson(o, L"menuBarApps", s.menuBarApps);
}

void ReadExtrasSettingsJson(const json::JsonObject& o, Settings& s)
{
    auto flag = [&](const wchar_t* k, bool& v) {
        if (o.HasKey(k) && o.GetNamedValue(k).ValueType() == json::JsonValueType::Boolean)
            v = o.GetNamedBoolean(k);
    };
    auto str = [&](const wchar_t* k, std::wstring& v) {
        if (o.HasKey(k) && o.GetNamedValue(k).ValueType() == json::JsonValueType::String)
            v = std::wstring(o.GetNamedString(k));
    };
    flag(L"launchpad", s.launchpad);
    flag(L"showLaunchpad", s.showLaunchpad);
    str(L"launchpadMaterial", s.launchpadMaterial);
    str(L"launchpadLayout", s.launchpadLayout);
    str(L"launchpadShortcut", s.launchpadShortcut);
    flag(L"launchpadHideLabels", s.launchpadHideLabels);
    flag(L"spotlight", s.spotlight);
    flag(L"showSpotlight", s.showSpotlight);
    str(L"spotlightShortcut", s.spotlightShortcut);
    flag(L"showNowPlaying", s.showNowPlaying);
    flag(L"nowPlayingShowPaused", s.nowPlayingShowPaused);
    str(L"nowPlayingMotion", s.nowPlayingMotion);
    str(L"nowPlayingRhythm", s.nowPlayingRhythm);
    str(L"nowPlayingAppMode", s.nowPlayingAppMode);
    ReadStringArrayJson(o, L"nowPlayingApps", s.nowPlayingApps);
    flag(L"showFolderStacks", s.showFolderStacks);
    str(L"folderStackLayout", s.folderStackLayout);
    if (o.HasKey(L"folderStackMax") && o.GetNamedValue(L"folderStackMax").ValueType() == json::JsonValueType::Number) {
        const double raw = o.GetNamedNumber(L"folderStackMax");
        if (raw == raw)
            s.folderStackMax = static_cast<int>(std::lround(std::clamp(raw, 4.0, 24.0)));
    }
    ReadStringArrayJson(o, L"folderStacks", s.folderStacks);
    ReadStringArrayJson(o, L"folderStackFiles", s.folderStackFiles);
}

void NormalizeStringList(std::vector<std::wstring>& list, size_t maxCount = SIZE_MAX)
{
    constexpr std::wstring_view kAsciiWs = L" \t\r\n\v\f";
    for (auto& entry : list) {
        const size_t first = entry.find_first_not_of(kAsciiWs);
        if (first == std::wstring::npos) {
            entry.clear();
            continue;
        }
        entry = entry.substr(first, entry.find_last_not_of(kAsciiWs) - first + 1);
    }
    std::erase_if(list, [](const std::wstring& entry) { return entry.empty(); });
    if (list.size() > maxCount)
        list.resize(maxCount);
}

// The menu bar's look (light unless known), its known entries only (and those always on it), each once,
// in its own order, and at most 16 kept apps.
void NormalizeMenuBar(std::wstring& style, std::vector<std::wstring>& list, std::vector<PinnedApp>& apps)
{
    if (style != L"dark" && style != L"transparent" && style != L"system")
        style = L"light";
    if (apps.size() > 16)
        apps.resize(16);
    std::vector<std::wstring> kept;
    auto fixed = [](const wchar_t* id) { return std::ranges::any_of(kMenuBarFixedItems, [&](const wchar_t* f) { return std::wstring_view(f) == id; }); };
    for (const wchar_t* id : kMenuBarItems)
        if (fixed(id) || std::ranges::find(list, id) != list.end())
            kept.emplace_back(id);
    list = std::move(kept);
}

bool IsFolderSlash(wchar_t ch) { return ch == L'\\' || ch == L'/'; }

bool IsFolderRootSlash(const std::wstring& path)
{
    if (path.size() == 1)
        return IsFolderSlash(path[0]);
    if (path.size() == 2)
        return path[0] == L'\\' && path[1] == L'\\';
    if (path.size() == 3)
        return std::iswalpha(static_cast<wint_t>(path[0])) != 0 && path[1] == L':' && IsFolderSlash(path[2]);
    if (path.size() == 7 && (path.starts_with(L"\\\\?\\") || path.starts_with(L"\\\\.\\")))
        return std::iswalpha(static_cast<wint_t>(path[4])) != 0 && path[5] == L':' && IsFolderSlash(path[6]);
    return false;
}

std::wstring FolderDedupeKey(std::wstring path)
{
    for (wchar_t& ch : path) {
        if (ch == L'/')
            ch = L'\\';
    }
    return FoldCase(path);
}

void NormalizeFolderStacks(std::vector<std::wstring>& list, size_t maxCount, bool stripTrailingSlashes = true)
{
    NormalizeStringList(list);
    std::vector<std::wstring> deduped;
    deduped.reserve(std::min(list.size(), maxCount));
    std::unordered_set<std::wstring> seen;
    for (auto& entry : list) {
        if (stripTrailingSlashes)
            while (!entry.empty() && IsFolderSlash(entry.back()) && !IsFolderRootSlash(entry))
                entry.pop_back();
        if (entry.empty())
            continue;
        if (seen.insert(FolderDedupeKey(entry)).second) {
            deduped.push_back(std::move(entry));
            if (deduped.size() >= maxCount)
                break;
        }
    }
    list = std::move(deduped);
}

void WriteStringArrayJson(const json::JsonObject& o, const wchar_t* key, const std::vector<std::wstring>& list)
{
    json::JsonArray a;
    for (const std::wstring& item : list)
        a.Append(json::JsonValue::CreateStringValue(item));
    o.SetNamedValue(key, a);
}

void WriteBarJson(const json::JsonObject& o, const Settings& s)
{
    auto num = [&](const wchar_t* k, double v) { o.SetNamedValue(k, json::JsonValue::CreateNumberValue(v)); };
    auto flag = [&](const wchar_t* k, bool v) { o.SetNamedValue(k, json::JsonValue::CreateBooleanValue(v)); };
    auto str = [&](const wchar_t* k, const std::wstring& v) { o.SetNamedValue(k, json::JsonValue::CreateStringValue(v)); };
    num(L"version", Settings::kVersion);
    str(L"preset", s.preset);
    num(L"transparency", s.transparency);
    num(L"cornerRadius", s.cornerRadius);
    num(L"blur", s.blur);
    num(L"refraction", s.refraction);
    num(L"edge", s.edge);
    num(L"dispersion", s.dispersion);
    num(L"highlight", s.highlight);
    num(L"shadow", s.shadow);
    str(L"tint", TintText(s.tint));
    WriteMaterialsJson(o, s);
    num(L"width", s.width);
    num(L"height", s.height);
    num(L"margin", s.margin);
    num(L"iconSize", s.iconSize);
    num(L"iconSpacing", s.iconSpacing);
    num(L"magnify", s.magnify);
    flag(L"hoverRise", s.hoverRise);
    flag(L"riseNear", s.riseNear);
    flag(L"magnifyNear", s.magnifyNear);
    flag(L"showStart", s.showStart);
    flag(L"startTray", s.startTray);
    flag(L"startStatus", s.startStatus);
    flag(L"startCentered", s.startCentered);
    flag(L"startWithBar", s.startWithBar);
    flag(L"startHideLabels", s.startHideLabels);
    if (!s.startSize.empty())
        str(L"startSize", s.startSize);
    if (!s.startIcon.empty())
        str(L"startIcon", s.startIcon);
    flag(L"showClock", s.showClock);
    flag(L"showClockSeconds", s.showClockSeconds);
    flag(L"showTray", s.showTray);
    flag(L"showStatus", s.showStatus);
    flag(L"showNotifications", s.showNotifications);
    flag(L"showDesktop", s.showDesktop);
    flag(L"autoWidth", s.autoWidth);
    flag(L"showRunning", s.showRunning);
}

void WriteExtrasJson(const json::JsonObject& o, const Settings& s)
{
    auto flag = [&](const wchar_t* k, bool v) { o.SetNamedValue(k, json::JsonValue::CreateBooleanValue(v)); };
    auto str = [&](const wchar_t* k, const std::wstring& v) { o.SetNamedValue(k, json::JsonValue::CreateStringValue(v)); };
    flag(L"launchpad", s.launchpad);
    flag(L"showLaunchpad", s.showLaunchpad);
    str(L"launchpadMaterial", s.launchpadMaterial);
    str(L"launchpadLayout", s.launchpadLayout);
    str(L"launchpadShortcut", s.launchpadShortcut);
    flag(L"launchpadHideLabels", s.launchpadHideLabels);
    flag(L"spotlight", s.spotlight);
    flag(L"showSpotlight", s.showSpotlight);
    str(L"spotlightShortcut", s.spotlightShortcut);
    flag(L"showNowPlaying", s.showNowPlaying);
    flag(L"nowPlayingShowPaused", s.nowPlayingShowPaused);
    str(L"nowPlayingMotion", s.nowPlayingMotion);
    str(L"nowPlayingRhythm", s.nowPlayingRhythm);
    str(L"nowPlayingAppMode", s.nowPlayingAppMode);
    WriteStringArrayJson(o, L"nowPlayingApps", s.nowPlayingApps);
    flag(L"showFolderStacks", s.showFolderStacks);
    str(L"folderStackLayout", s.folderStackLayout);
    o.SetNamedValue(L"folderStackMax", json::JsonValue::CreateNumberValue(s.folderStackMax));
    WriteStringArrayJson(o, L"folderStacks", s.folderStacks);
    WriteStringArrayJson(o, L"folderStackFiles", s.folderStackFiles);
}

void WriteSystemJson(const json::JsonObject& o, const Settings& s)
{
    auto num = [&](const wchar_t* k, double v) { o.SetNamedValue(k, json::JsonValue::CreateNumberValue(v)); };
    auto flag = [&](const wchar_t* k, bool v) { o.SetNamedValue(k, json::JsonValue::CreateBooleanValue(v)); };
    auto str = [&](const wchar_t* k, const std::wstring& v) { o.SetNamedValue(k, json::JsonValue::CreateStringValue(v)); };
    str(L"language", s.language);
    str(L"textColor", s.textColor);
    str(L"autoHide", s.autoHide);
    str(L"barEdge", s.barEdge);
    str(L"statusStyle", s.statusStyle);
    flag(L"menuBar", s.menuBar);
    flag(L"menuBarMonochrome", s.menuBarMonochrome);
    str(L"menuBarStyle", s.menuBarStyle);
    WriteStringArrayJson(o, L"menuBarItems", s.menuBarItems);
    WriteStringArrayJson(o, L"controlRows", s.controlRows);
    o.SetNamedValue(L"controlButtonSize", json::JsonValue::CreateNumberValue(s.controlButtonSize));
    str(L"dockDisplayMode", s.dockDisplayMode);
    num(L"dockDisplayDelay", s.dockDisplayDelay);
    str(L"dockDisplay", s.dockDisplay);
    str(L"desktopDisplay", s.desktopDisplay);
    str(L"taskbarApps", s.taskbarApps);
    flag(L"taskbarRightPrimaryOnly", s.taskbarRightPrimaryOnly);
    flag(L"windowsContextMenu", s.windowsContextMenu);
    flag(L"clickWindowPicker", s.clickWindowPicker);
    flag(L"taskbarAppVolume", s.taskbarAppVolume);
    num(L"taskbarAppVolumeStep", s.taskbarAppVolumeStep);
    flag(L"touchGestures", s.touchGestures);
    num(L"notifyTimeout", s.notifyTimeout);
    flag(L"notifyAlways", s.notifyAlways);
    num(L"nearEnter", s.nearEnter);
    num(L"nearLeave", s.nearLeave);
    str(L"notifyPlacement", s.notifyPlacement);
    flag(L"notifyHideBody", s.notifyHideBody);
    flag(L"notifyShowIcon", s.notifyShowIcon);
    flag(L"notifyFullscreen", s.notifyFullscreen);
    flag(L"imeStatus", s.imeStatus);
    flag(L"imeBubble", s.imeBubble);
    flag(L"notifyListener", s.notifyListener);
    flag(L"notifyWeChat", s.notifyWeChat);
    flag(L"wechatBlockOfficial", s.wechatBlockOfficial);
    flag(L"wechatReadDb", s.wechatReadDb);
    flag(L"notifyFeishu", s.notifyFeishu);
    flag(L"notifyQQ", s.notifyQQ);
    flag(L"notifyWeCom", s.notifyWeCom);
    flag(L"notifyDingTalk", s.notifyDingTalk);
    flag(L"attentionLight", s.attentionLight);
    flag(L"attentionBounce", s.attentionBounce);
    flag(L"moonrise", s.moonrise);
    flag(L"moonriseGameHide", s.moonriseGameHide);
    flag(L"moonClickThrough", s.moonClickThrough);
    flag(L"moonNoAutoFall", s.moonNoAutoFall);
    str(L"moonQuality", s.moonQuality);
    str(L"moonEdge", s.moonEdge);
    flag(L"barBadges", s.barBadges);
    flag(L"bar", s.bar);
    flag(L"widgets", s.widgets);
    str(L"widgetDisplayMode", s.widgetDisplayMode);
    flag(L"widgetsOnRight", s.widgetsOnRight);
    str(L"widgetBackdrop", s.widgetBackdrop);
    str(L"widgetMaterial", s.widgetMaterial);
    str(L"widgetLocationMode", s.widgetLocationMode);
    str(L"widgetLocationCountry", s.widgetLocationCountry);
    str(L"widgetLocationRegion", s.widgetLocationRegion);
    str(L"widgetLocationCity", s.widgetLocationCity);
    str(L"widgetLocationCoords", s.widgetLocationCoords);
    str(L"widgetLocationTimezone", s.widgetLocationTimezone);
    flag(L"stageManager", s.stageManager);
    str(L"stageDisplayMode", s.stageDisplayMode);
    flag(L"stageOnRight", s.stageOnRight);
    flag(L"stageOuterEdge", s.stageOuterEdge);
    flag(L"stageAutoHide", s.stageAutoHide);
    flag(L"stageMinimize", s.stageMinimize);
    flag(L"stageDragMerge", s.stageDragMerge);
    flag(L"stageAvoid", s.stageAvoid);
    flag(L"stageCloseButton", s.stageCloseButton);
    flag(L"stageScrollWrap", s.stageScrollWrap);
    flag(L"stageNotFullscreen", s.stageNotFullscreen);
    WriteStringArrayJson(o, L"stageExcluded", s.stageExcluded);
    flag(L"hideTaskbar", s.hideTaskbar);
    flag(L"hideTaskbarKeepWindow", s.hideTaskbarKeepWindow);
    flag(L"genieMinimize", s.genieMinimize);
    str(L"genieSpeed", s.genieSpeed);
    flag(L"windowPeek", s.windowPeek);
    flag(L"barDodge", s.barDodge);
    flag(L"barReserve", s.barReserve);
    flag(L"barFullscreenHide", s.barFullscreenHide);
    flag(L"desktopIconsAvoid", s.desktopIconsAvoid);
    flag(L"hideBanners", s.hideBanners);
    flag(L"trayHost", s.trayHost);
    flag(L"remoteVisible", s.remoteVisible);
    flag(L"remoteAuto", s.remoteAuto);
    flag(L"pauseDuringGames", s.pauseDuringGames);
    flag(L"winKeyStart", s.winKeyStart);
    flag(L"winNumbers", s.winNumbers);
    flag(L"startOnLogin", s.startOnLogin);
    str(L"startupMode", s.startupMode);
    flag(L"autoUpdate", s.autoUpdate);
}

void WritePinArrayJson(const json::JsonObject& o, const wchar_t* key, const std::vector<PinnedApp>& pins)
{
    json::JsonArray a;
    for (const auto& p : pins) {
        json::JsonObject e;
        e.SetNamedValue(L"name", json::JsonValue::CreateStringValue(p.name));
        e.SetNamedValue(L"path", json::JsonValue::CreateStringValue(p.path));
        e.SetNamedValue(L"args", json::JsonValue::CreateStringValue(p.args));
        e.SetNamedValue(L"aumid", json::JsonValue::CreateStringValue(p.aumid));
        if (p.multipleWindows)
            e.SetNamedValue(L"multipleWindows", json::JsonValue::CreateBooleanValue(*p.multipleWindows));
        a.Append(e);
    }
    o.SetNamedValue(key, a);
}

void WritePinsJson(const json::JsonObject& o, const Settings& s)
{
    if (s.pins)
        WritePinArrayJson(o, L"pins", *s.pins);
    WritePinArrayJson(o, L"menuBarApps", s.menuBarApps);
}

// Launchpad's and Spotlight's choices: their looks and the shortcuts that open them.
void NormalizeLaunchers(Settings& s)
{
    if (s.launchpadMaterial != L"tint")
        s.launchpadMaterial = L"bar";
    if (s.launchpadLayout != L"fullscreen")
        s.launchpadLayout = L"window";
    if (s.launchpadShortcut != L"alt+l" && s.launchpadShortcut != L"off")
        s.launchpadShortcut = L"alt+backquote";
    if (s.spotlightShortcut != L"ctrl+space" && s.spotlightShortcut != L"off")
        s.spotlightShortcut = L"alt+space";
}

void NormalizeWidgetSettings(Settings& s)
{
    if (s.widgetDisplayMode != L"desktop")
        s.widgetDisplayMode = L"all";
    if (s.widgetBackdrop != L"wallpaper")
        s.widgetBackdrop = L"desktop";
    if (s.widgetMaterial != L"dusk" && s.widgetMaterial != L"color")
        s.widgetMaterial = L"glass";
    if (s.widgetLocationMode != L"manual")
        s.widgetLocationMode = L"auto";
}

} // namespace

Material Settings::MaterialFor(MaterialSurface surface) const
{
    if (const auto& own = materials[size_t(surface)])
        return *own;
    // Popup cards (window previews, control centre) sit over live content. The
    // global liquid material (transparency 0.95) samples the desktop wallpaper
    // almost verbatim, which reads as a wallpaper picture rather than glass.
    // Until the user sets materialPopup, give these cards a genuinely translucent
    // default: a strong tint mix and a heavier blur hide the sampled wallpaper
    // while keeping the refraction / highlight / shadow glass cues.
    if (surface == MaterialSurface::Popup) {
        Material m{preset, transparency, blur, refraction, edge, dispersion, highlight, shadow, tint};
        m.transparency = 0.35; // tintMix 0.65 -> wallpaper no longer shows through
        m.blur = 0.85;         // frosted backdrop, no sharp wallpaper image
        m.preset = L"custom";
        return m;
    }
    return Material{preset, transparency, blur, refraction, edge, dispersion, highlight, shadow, tint};
}

void Settings::Clamp()
{
    auto c = [](double& v, double lo, double hi, double fallback) {
        v = v != v ? fallback : std::clamp(v, lo, hi); // NaN -> fallback
    };
    Settings d;
    c(transparency, 0, 1, d.transparency);
    c(cornerRadius, 0, 200, d.cornerRadius);
    c(blur, 0, 1, d.blur);
    c(refraction, 0, 60, d.refraction);
    c(edge, 1, 80, d.edge);
    c(dispersion, 0, 0.5, d.dispersion);
    c(highlight, 0, 1, d.highlight);
    c(shadow, 0, 1, d.shadow);
    c(width, 200, 8000, d.width);
    c(height, 32, 160, d.height);
    c(margin, 0, 400, d.margin);
    c(iconSize, 16, 64, d.iconSize);
    c(iconSpacing, 2, 40, d.iconSpacing);
    c(magnify, 1, 2, d.magnify);
    c(notifyTimeout, 3, 30, d.notifyTimeout);
    if (moonQuality != L"best" && moonQuality != L"none")
        moonQuality = L"balanced";
    if (moonEdge != L"bottom")
        moonEdge = L"dock";
    c(taskbarAppVolumeStep, 1, 20, d.taskbarAppVolumeStep);
    taskbarAppVolumeStep = std::round(taskbarAppVolumeStep);
    c(nearEnter, 2, 160, d.nearEnter);
    c(nearLeave, 2, 200, d.nearLeave);
    c(dockDisplayDelay, 100, 2000, d.dockDisplayDelay);
    tint &= 0xFFFFFF;
    if (!localization::ValidTag(language))
        language = L"auto";
    else if (language == L"zh")
        language = L"zh-Hans";
    if (textColor != L"light" && textColor != L"dark")
        textColor = L"auto";
    if (autoHide != L"never" && autoHide != L"always")
        autoHide = L"fullscreen";
    if (barEdge != L"top" && barEdge != L"left" && barEdge != L"right")
        barEdge = L"bottom";
    if (statusStyle != L"icons")
        statusStyle = L"ring";
    if (startSize != L"small" && startSize != L"medium" && startSize != L"large" && startSize != L"xlarge")
        startSize.clear();
    if (startIcon != L"small" && startIcon != L"medium" && startIcon != L"large" && startIcon != L"xlarge")
        startIcon.clear();
    if (dockDisplayMode != L"primary" && dockDisplayMode != L"fixed" && dockDisplayMode != L"all")
        dockDisplayMode = L"follow";
    if (stageDisplayMode != L"all")
        stageDisplayMode = L"desktop";
    if (startupMode != L"task")
        startupMode = L"run";
    if (taskbarApps != L"primaryAndWindow" && taskbarApps != L"window")
        taskbarApps = L"all";
    if (notifyPlacement != L"topLeft" && notifyPlacement != L"topRight" && notifyPlacement != L"bottomLeft" && notifyPlacement != L"bottomRight")
        notifyPlacement = L"dock";
    NormalizeWidgetSettings(*this);
    if (genieSpeed != L"fastest" && genieSpeed != L"fast" && genieSpeed != L"slow")
        genieSpeed = L"normal";
    if (nowPlayingMotion != L"off" && nowPlayingMotion != L"subtle" && nowPlayingMotion != L"vivid")
        nowPlayingMotion = L"normal";
    NormalizeLaunchers(*this);
    if (nowPlayingRhythm != L"loop")
        nowPlayingRhythm = L"live";
    if (nowPlayingAppMode != L"allow" && nowPlayingAppMode != L"block")
        nowPlayingAppMode = L"all";
    if (folderStackLayout != L"column")
        folderStackLayout = L"fan";
    folderStackMax = std::clamp(folderStackMax, 4, 24);
    NormalizeStringList(stageExcluded);
    NormalizeStringList(nowPlayingApps, 64);
    NormalizeFolderStacks(folderStacks, 32, true);
    NormalizeFolderStacks(folderStackFiles, 32, false);
    NormalizeControlRows(controlRows);
    controlButtonSize = std::clamp(controlButtonSize, 56, 72);
    NormalizeMenuBar(menuBarStyle, menuBarItems, menuBarApps);
    if (pins && pins->size() > 64)
        pins->resize(64);
    if (preset != L"liquid" && preset != L"frosted")
        preset = L"custom";
    ClampMaterials(materials);
}

std::wstring Settings::ToJson() const
{
    json::JsonObject o;
    WriteBarJson(o, *this);
    WriteExtrasJson(o, *this);
    WriteSystemJson(o, *this);
    WritePinsJson(o, *this);
    return std::wstring(o.Stringify());
}

bool Settings::FromJson(const std::wstring& text, const Settings& base, Settings& out)
{
    json::JsonObject o{nullptr};
    if (!json::JsonObject::TryParse(text, o))
        return false;
    Settings s = base;
    ReadBarSettingsJson(o, s);
    ReadMaterialsJson(o, s); // after the global material: theirs start from it
    ReadModuleSettingsJson(o, s);
    ReadExtrasSettingsJson(o, s);
    auto num = [&](const wchar_t* k, double& v) {
        if (o.HasKey(k) && o.GetNamedValue(k).ValueType() == json::JsonValueType::Number)
            v = o.GetNamedNumber(k);
    };
    auto flag = [&](const wchar_t* k, bool& v) {
        if (o.HasKey(k) && o.GetNamedValue(k).ValueType() == json::JsonValueType::Boolean)
            v = o.GetNamedBoolean(k);
    };
    auto str = [&](const wchar_t* key, std::wstring& value) {
        if (o.HasKey(key) && o.GetNamedValue(key).ValueType() == json::JsonValueType::String)
            value = std::wstring(o.GetNamedString(key));
    };
    str(L"widgetDisplayMode", s.widgetDisplayMode);
    str(L"widgetBackdrop", s.widgetBackdrop);
    str(L"widgetMaterial", s.widgetMaterial);
    str(L"widgetLocationMode", s.widgetLocationMode);
    str(L"widgetLocationCountry", s.widgetLocationCountry);
    str(L"widgetLocationRegion", s.widgetLocationRegion);
    str(L"widgetLocationCity", s.widgetLocationCity);
    str(L"widgetLocationCoords", s.widgetLocationCoords);
    str(L"widgetLocationTimezone", s.widgetLocationTimezone);
    str(L"language", s.language);
    str(L"textColor", s.textColor);
    if (o.HasKey(L"autoHide") && o.GetNamedValue(L"autoHide").ValueType() == json::JsonValueType::String) {
        s.autoHide = std::wstring(o.GetNamedString(L"autoHide"));
        if (s.autoHide == L"dodge" && !o.HasKey(L"barDodge"))
            s.barDodge = true;
    }
    str(L"barEdge", s.barEdge);
    str(L"statusStyle", s.statusStyle);
    flag(L"menuBar", s.menuBar);
    flag(L"menuBarMonochrome", s.menuBarMonochrome);
    str(L"menuBarStyle", s.menuBarStyle);
    ReadStringArrayJson(o, L"menuBarItems", s.menuBarItems);
    if (o.HasKey(L"controlButtonSize") && o.GetNamedValue(L"controlButtonSize").ValueType() == json::JsonValueType::Number) {
        const double raw = o.GetNamedNumber(L"controlButtonSize");
        if (raw == raw)
            s.controlButtonSize = static_cast<int>(std::lround(std::clamp(raw, 56.0, 72.0)));
    }
    // The rows; before them, a list of modules two to a row (controlModules), read into rows.
    if (o.HasKey(L"controlRows")) {
        ReadStringArrayJson(o, L"controlRows", s.controlRows);
    } else if (o.HasKey(L"controlModules")) {
        std::vector<std::wstring> modules{L"stage"}; // not a list: as it was by default
        ReadStringArrayJson(o, L"controlModules", modules);
        s.controlRows = ControlRowsFromModules(std::move(modules));
    }
    str(L"dockDisplayMode", s.dockDisplayMode);
    num(L"dockDisplayDelay", s.dockDisplayDelay);
    str(L"dockDisplay", s.dockDisplay);
    str(L"desktopDisplay", s.desktopDisplay);
    str(L"stageDisplayMode", s.stageDisplayMode);
    str(L"taskbarApps", s.taskbarApps);
    flag(L"taskbarRightPrimaryOnly", s.taskbarRightPrimaryOnly);
    flag(L"windowsContextMenu", s.windowsContextMenu);
    flag(L"clickWindowPicker", s.clickWindowPicker);
    flag(L"taskbarAppVolume", s.taskbarAppVolume);
    flag(L"touchGestures", s.touchGestures);
    str(L"notifyPlacement", s.notifyPlacement);
    str(L"startupMode", s.startupMode);
    ReadPinsJson(o, s);
    s.Clamp();
    out = s;
    return true;
}

} // namespace atrium
