#include "ui/control_center.h"

#include "clock.h"
#include "localization.h"
#include "log.h"
#include "shell/bluetooth_audio.h"
#include "shell/shell_launch.h"
#include "ui/control_layout.h"

#include <imm.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace atrium {

namespace {

using control::kGap;
using control::kRowH;
using control::kTopH;
using control::kW;
constexpr UINT WM_WIFI_LIST = WM_APP + 0x50;   // wParam generation, lParam WifiListResult*
constexpr UINT WM_WIFI_AGAIN = WM_APP + 0x51;  // wParam generation, lParam delay ms
constexpr UINT WM_CC_RADIOS = WM_APP + 0x52;   // lParam RadioRead*
constexpr UINT WM_CC_BRIGHT = WM_APP + 0x53;   // the brightness worker is done (wParam: the value it set last)
constexpr UINT WM_CC_AUDIO = WM_APP + 0x54;    // lParam AudioRead*
constexpr UINT WM_CC_DISPLAYS = WM_APP + 0x55; // the wireless displays in range changed
constexpr UINT WM_CC_PROJECTED = WM_APP + 0x56; // wParam (gen << 1) | ok, lParam std::wstring* the display (null: stopped)
constexpr UINT WM_CC_RADIO_SET = WM_APP + 0x57, WM_CC_OUTPUT_SET = WM_APP + 0x58, WM_CC_MODE = WM_APP + 0x59;
constexpr UINT WM_CC_MON_BRIGHT = WM_APP + 0x5B; // a single display's brightness write completed
} // namespace

struct RadioRead {
    unsigned gen = 0;
    RadioState radios;
    bool devicesRead = false;
    std::vector<BluetoothDevice> devices;
    bool displaysRead = false;
    std::vector<DisplayBrightness> brightDisplays;
    int brightness = -3; // -3: not read this time
};

struct AudioRead {
    unsigned gen = 0;
    std::vector<AudioOutput> outputs;
    std::vector<AudioApp> apps;
    bool icons = false;
};

namespace {

bool In(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

bool NetworkStateChanged(const SystemStatus& a, const SystemStatus& b)
{
    if (a.connected != b.connected || a.wifi != b.wifi || a.network != b.network || a.links.size() != b.links.size())
        return true;
    for (size_t i = 0; i < a.links.size(); ++i) {
        const NetworkLink& x = a.links[i];
        const NetworkLink& y = b.links[i];
        if (x.kind != y.kind || x.luid != y.luid || x.alias != y.alias || x.network != y.network || x.internet != y.internet || x.primary != y.primary)
            return true;
    }
    return false;
}
// Win+K: the system's casting panel (a public shortcut, D11).
void SendWinK()
{
    INPUT in[4] = {};
    for (auto& i : in)
        i.type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[3].ki.wVk = VK_LWIN;
    in[1].ki.wVk = in[2].ki.wVk = 'K';
    in[2].ki.dwFlags = in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}

} // namespace

void ControlCenter::OpenUri(const wchar_t* uri)
{
    LaunchRequest req;
    req.target = uri;
    req.verb = L"open";
    req.kind = LaunchTargetKind::Uri;
    req.privilege = LaunchPrivilege::ShellDefault;
    ShellLaunchAsync(std::move(req));
}

ControlCenter::ControlCenter(HINSTANCE instance) : surface_(instance, L"Atrium Control Center", true), stopEvent_(CreateEventW(nullptr, TRUE, FALSE, nullptr))
{
    surface_.SetMaterial(MaterialSurface::Popup);
    surface_.paint = [this](Canvas& c) { Paint(c); };
    surface_.message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& r) { return Message(m, w, l, r); };
    surface_.onDismiss = [this] { Close(); };
    wchar_t privacy[8] = {};
    private_ = GetEnvironmentVariableW(L"ATRIUM_PRIVACY", privacy, 8) && privacy[0] == L'1';
    ReadRadios(false); // the brightness (WMI is slow) before the first opening
}

ControlCenter::~ControlCenter()
{
    StopTimers();
    if (stopEvent_)
        SetEvent(stopEvent_);
    {
        std::lock_guard lk(resultLock_);
        resultStop_ = true;
    }
    fastWorker_.Stop();
    audioWorker_.Stop();
    slowWorker_.Stop();
    wifiWorker_.Stop();
    if (stopEvent_)
        CloseHandle(stopEvent_);
}

float ControlCenter::MainHeight() const { return kTopH + kGap + ModulesHeight() + kSliderH + kGap + kSliderH; }

float ControlCenter::PageHeight(Page page) const
{
    if (page == Page::Weather) {
        if (!weather_.ok)
            return kHeader + kRowH + kFooter + design::kSpaceS;
        const int days = std::min(int(weather_.days.size()), kDays);
        return kHeader + kNowH + (weather_.hours.empty() ? 0 : kSection + kHoursH) + (days ? kSection + float(days) * kDayH : 0) + kFooter + design::kSpaceS;
    }
    if (page == Page::Network)
        return kHeader + (network_.linked ? kNetBodyH : kNetEmptyH) + kFooter + design::kSpaceS;
    if (page == Page::Sound) {
        int outs = std::clamp(int(outputs_.size()), 1, kListRows), apps = std::clamp(int(apps_.size()), 1, kListRows);
        return kHeader + float(outs) * kRowH + kSection + float(apps) * kAppRowH + kFooter + design::kSpaceS;
    }
    if (page == Page::Cast)
        return kHeader + float(std::clamp(int(displays_.size()), 1, kListRows)) * kRowH + kSection + kModeH + kFooter + design::kSpaceS;
    if (page == Page::Displays)
        return kHeader + float(std::clamp(int(brightDisplays_.size()), 1, kListRows)) * kAppRowH + kFooter + design::kSpaceS;
    size_t n = page == Page::Wifi ? networks_.size() : devices_.size();
    bool off = page == Page::Wifi ? radiosRead_ && !radios_.wifiOn : !radios_.btOn;
    int rows = off ? 1 : std::clamp(int(n), 1, kListRows);
    if (page == Page::Wifi && !off && scanned_) {
        if (networks_.empty() && wifiStatus_ == WifiListStatus::AccessDenied)
            rows = 2;
        else if (!networks_.empty() && wifiListAccessDenied_)
            rows = std::min(int(n), kListRows) + 2; // the location prompt under the list
    }
    return kHeader + float(rows) * kRowH + (page == Page::Wifi && !off ? WifiOpenH() : 0) + kFooter + design::kSpaceS;
}

float ControlCenter::MaxHeight() const
{
    constexpr float kWifiOpenMax = 2 * kRowH + 20; // the password, the reason it failed, the buttons (WifiOpenH)
    constexpr float kWeatherMax = kHeader + kNowH + kSection + kHoursH + kSection + float(kDays) * kDayH + kFooter + design::kSpaceS;
    return std::max({MainHeight(), kHeader + float(kListRows + 2) * kRowH + kFooter + 6, kHeader + float(kListRows) * kRowH + kWifiOpenMax + kFooter + 6,
                     kWeatherMax, kHeader + float(kListRows) * kRowH + kSection + float(kListRows) * kAppRowH + kFooter + 6,
                     kHeader + float(kListRows) * kRowH + kSection + kModeH + kFooter + 6});
}

D2D1_SIZE_F ControlCenter::Size() const { return D2D1::SizeF(kW, MaxHeight()); }

std::vector<ShapeDip> ControlCenter::MainShapes() const
{
    const float modR = std::min(radius_, design::kRadiusXl), colW = (kW - kGap) / 2;
    std::vector<ShapeDip> s;
    s.push_back({D2D1::RectF(0, 0, colW, kTopH), modR});
    s.push_back({D2D1::RectF(colW + kGap, 0, kW, (kTopH - kGap) / 2), modR});
    s.push_back({D2D1::RectF(colW + kGap, (kTopH - kGap) / 2 + kGap, kW, kTopH), modR});
    for (const ShapeDip& m : ModuleShapes())
        s.push_back(m);
    float y = kTopH + kGap + ModulesHeight();
    s.push_back({D2D1::RectF(0, y, kW, y + kSliderH), modR});
    y += kSliderH + kGap;
    s.push_back({D2D1::RectF(0, y, kW, y + kSliderH), modR});
    return s;
}

void ControlCenter::Place()
{
    RECT r = PopupRect(bar_, Size(), PopupAlign::Right);
    if (surface_.Visible())
        surface_.Move(r);
    else
        surface_.Show(r, true, PopupOrigin(bar_, r, anchor_));
}

void ControlCenter::Open(RECT anchor, RECT bar, Panel panel)
{
    BumpGenerations();
    anchor_ = anchor;
    bar_ = bar;
    hover_.clear();
    pressed_.clear();
    dragging_.clear();
    states_.Clear();
    ResetLists(Page::Main);
    alone_ = panel != Panel::All;
    page_ = fromPage_ = panel == Panel::Wifi      ? Page::Wifi :
                        panel == Panel::Bluetooth ? Page::Bluetooth :
                        panel == Panel::Weather   ? Page::Weather :
                        panel == Panel::Network   ? Page::Network :
                                                    Page::Main;
    wifiOpen_.clear(), wifiKey_.clear(), wifiError_.clear();
    btFailed_.clear();
    pageMs_ = ClockMs();
    pageDir_ = 0;
    shownH_ = fromH_ = toH_ = alone_ ? PageHeight(page_) : MainHeight();
    heightMs_ = 0;
    surface_.SetRegion({});
    brightRead_ = false; // changed meanwhile with the keyboard or in Settings
    wifiWriteDone_ = false;
    StopTimers();
    if (onChanged)
        onChanged();
    Place();
    if (panel != Panel::Weather && panel != Panel::Network) {
        ReadRadios(true);
        ReadModules();
        ReadAudio(true);            // ready for the sound's page
        Scan(panel == Panel::Wifi); // what the adapter already knows, ready for the Wi-Fi page (asked anew when it is all there is)
        SetTimer(surface_.Hwnd(), kStatusTimer, 1500, nullptr);
    }
    Log(alone_ ? L"control: opened on one page" : L"control: opened");
}

bool ControlCenter::ReleasePointer(bool releaseCapture)
{
    const bool had = !dragging_.empty() || !pressed_.empty();
    dragging_.clear();
    pressed_.clear();
    if (releaseCapture && GetCapture() == surface_.Hwnd())
        ReleaseCapture();
    return had;
}

void ControlCenter::Close()
{
    ReleasePointer();
    if (!surface_.Visible())
        return;
    StopTimers();
    Typing(false);
    wifiKey_.clear(); // a password typed and not used is not kept
    BumpGenerations();
    radioPending_ = audioPending_ = scanPending_ = false;
    radioDevices_ = audioIcons_ = scanRescan_ = false;
    finder_.Stop();
    surface_.Hide();
    lastClosed_ = GetTickCount64();
}

void ControlCenter::SetWeather(const Weather& weather)
{
    weather_ = weather;
    if (surface_.Visible() && page_ == Page::Weather)
        surface_.Invalidate();
}

void ControlCenter::SetNetwork(const NetworkSnapshot& net)
{
    network_ = net;
    if (surface_.Visible() && page_ == Page::Network)
        surface_.Invalidate();
}

void ControlCenter::SetStatus(const SystemStatus& status)
{
    if (dragging_.empty() && !(status_ == status)) {
        const bool rescanWifi = page_ == Page::Wifi && surface_.Visible() && NetworkStateChanged(status_, status);
        status_ = status;
        surface_.Invalidate();
        if (rescanWifi)
            Scan(false);
    }
}

// The header's back button: to the main page, or closed when the page was opened alone.
void ControlCenter::Back()
{
    if (alone_)
        Close();
    else
        ShowPage(Page::Main);
}

void ControlCenter::ShowPage(Page page)
{
    if (page == page_)
        return;
    if (page_ == Page::Cast)
        finder_.Stop();
    pageDir_ = page == Page::Main ? -1 : 1;
    fromPage_ = page_;
    page_ = page;
    pageMs_ = ClockMs();
    if (page != Page::Main)
        ResetLists(page); // a page opens at its top, with its current row in view
    if (page != Page::Wifi)
        wifiOpen_.clear(), wifiKey_.clear(), wifiError_.clear(), Typing(false);
    // The sound page follows the apps' volumes closely (a taskbar wheel, another mixer) while it shows.
    if (page == Page::Sound)
        SetTimer(surface_.Hwnd(), kAudioRefreshTimer, 500, nullptr);
    else
        KillTimer(surface_.Hwnd(), kAudioRefreshTimer);
    hover_.clear();
    Place();
    surface_.Invalidate();
}

void ControlCenter::Scan(bool rescan)
{
    scanning_ = true;
    scanRescan_ |= rescan;
    if (scanBusy_) {
        scanPending_ = true;
        return;
    }
    scanBusy_ = true;
    scanPending_ = false;
    rescan = std::exchange(scanRescan_, false);
    unsigned gen = ++scanGen_;
    wifiWorker_.Post(L"scan", [this, rescan, gen] {
        WifiListResult res = ListWifi(rescan, stopEvent_);
        PostResult(WM_WIFI_LIST, [this, gen, &res] { wifiListSlot_ = {gen, std::move(res)}; });
    });
}

void ControlCenter::ReadRadios(bool devices)
{
    radioDevices_ |= devices;
    if (radioBusy_ || radioWriteBusy_) {
        radioPending_ = true;
        return;
    }
    radioBusy_ = true;
    radioPending_ = false;
    devices = std::exchange(radioDevices_, false);
    unsigned gen = radioGen_;
    bool bright = !brightRead_;
    slowWorker_.Post(L"radios", [this, devices, bright, gen] {
        auto r = std::make_unique<RadioRead>();
        r->gen = gen;
        r->radios = QueryRadios();
        if (devices && r->radios.btOn) {
            r->devices = ListBluetooth();
            r->devicesRead = true;
        }
        if (bright) {
            r->brightDisplays = QueryDisplayBrightnesses();
            r->brightness = AggregateBrightness(r->brightDisplays);
            r->displaysRead = true;
        }
        PostResult(WM_CC_RADIOS, [this, &r] { radioSlot_ = std::move(r); });
    });
}

void ControlCenter::SetRadioAsync(bool bluetooth, bool on)
{
    // Shown at once; the next reading confirms it (or puts it back).
    (bluetooth ? radios_.btOn : radios_.wifiOn) = on;
    surface_.Invalidate();
    (bluetooth ? bluetoothIntent_ : wifiIntent_) = on;
    ++radioGen_; // an older read cannot undo the optimistic switch
    KillTimer(surface_.Hwnd(), kRadioRefreshTimer);
    WriteRadios();
}

void ControlCenter::WriteRadios()
{
    if (radioWriteBusy_ || (!wifiIntent_ && !bluetoothIntent_))
        return;
    radioWriteBusy_ = true;
    auto wifi = std::exchange(wifiIntent_, std::nullopt);
    auto bluetooth = std::exchange(bluetoothIntent_, std::nullopt);
    // Reading WMI or enumerating devices may be slow. It never holds up the
    // ordered writes; their latest intent has its own single bounded worker.
    slowWorker_.Post({}, [this, wifi, bluetooth] {
        if (wifi)
            SetRadio(false, *wifi);
        if (bluetooth)
            SetRadio(true, *bluetooth);
        PostResult(WM_CC_RADIO_SET, [] {}, wifi.has_value() ? 1 : 0);
    });
}

void ControlCenter::AudioChanged()
{
    ++audioGen_; // discard a read started before the taskbar write completed
    if (surface_.Visible())
        ReadAudio(false);
}

void ControlCenter::ReadAudio(bool icons)
{
    audioIcons_ |= icons;
    if (audioBusy_ || outputWriteBusy_) {
        audioPending_ = true;
        return;
    }
    audioBusy_ = true;
    audioPending_ = false;
    icons = std::exchange(audioIcons_, false);
    unsigned gen = audioGen_;
    int px = int(std::lround(26 * surface_.Scale()));
    // WMI brightness/radio queries must not delay volume feedback.
    audioWorker_.Post(L"audio", [this, px, icons, gen] {
        auto r = std::make_unique<AudioRead>();
        r->gen = gen;
        r->outputs = ListAudioOutputs();
        r->apps = ListAudioApps(icons ? px : 0);
        r->icons = icons;
        PostResult(WM_CC_AUDIO, [this, &r] { audioSlot_ = std::move(r); });
    });
}

void ControlCenter::WriteOutput()
{
    if (outputWriteBusy_ || outputIntent_.empty())
        return;
    outputWriteBusy_ = true;
    auto output = std::exchange(outputIntent_, {});
    fastWorker_.Post(L"out", [this, output] {
        SetDefaultOutput(output);
        PostResult(WM_CC_OUTPUT_SET, [] {});
    });
}

void ControlCenter::ReadMode()
{
    fastWorker_.Post(L"mode", [this] {
        int mon = 1;
        ProjectionMode m = CurrentProjectionMode(&mon);
        PostResult(WM_CC_MODE, [] {}, WPARAM(m), LPARAM(mon));
    });
}

std::wstring ControlCenter::HitAt(POINT pt) const
{
    // The hits are the page's own coordinates: it hangs from the glass's top.
    float s = surface_.Scale(), x = float(pt.x) / s, y = float(pt.y) / s - cardTop_;
    // Small controls first: they sit on larger rows.
    for (const Hit& h : hits_)
        if ((h.id.starts_with(L"w:") || h.id == L"mute" || h.id == L"wifi" || h.id == L"bt" || h.id == L"rescan" || h.id == L"castoff" || h.id == L"castscan" ||
             h.id == L"disprefresh" || h.id.starts_with(L"amute:")) &&
            In(h.rect, x, y))
            return h.id;
    for (const Hit& h : hits_)
        if (In(h.rect, x, y))
            return h.id;
    return {};
}

void ControlCenter::SetSliderAt(const std::wstring& id, float x)
{
    if (id.starts_with(L"app:")) {
        size_t i = size_t(std::stoul(id.substr(4)));
        if (i >= apps_.size() || i >= appTracks_.size() || appTracks_[i].right <= appTracks_[i].left)
            return;
        const D2D1_RECT_F& tr = appTracks_[i];
        int v = int(std::lround(std::clamp((x - tr.left) / (tr.right - tr.left), 0.f, 1.f) * 100));
        if (v == apps_[i].volume && (!apps_[i].muted || v == 0))
            return;
        apps_[i].volume = v;
        ++audioGen_;
        if (v > 0)
            apps_[i].muted = false;
        fastWorker_.Post(L"av:" + apps_[i].key, [key = apps_[i].key, v] { SetAppVolume(key, v); });
        surface_.Invalidate();
        return;
    }
    if (id.starts_with(L"mon:")) {
        const size_t i = size_t(std::stoul(id.substr(4)));
        if (i >= brightDisplays_.size() || i >= monTracks_.size() || monTracks_[i].right <= monTracks_[i].left)
            return;
        const D2D1_RECT_F& tr = monTracks_[i];
        const int v = int(std::lround(std::clamp((x - tr.left) / (tr.right - tr.left), 0.f, 1.f) * 100));
        if (v == brightDisplays_[i].brightness)
            return;
        SetMonitorBrightnessAsync(i, v);
        surface_.Invalidate();
        return;
    }
    const D2D1_RECT_F& tr = id == L"bright" ? brightTrack_ : volumeTrack_;
    if (tr.right <= tr.left)
        return;
    int v = int(std::lround(std::clamp((x - tr.left) / (tr.right - tr.left), 0.f, 1.f) * 100));
    if (id == L"bright") {
        if (v == brightness_)
            return;
        SetBrightnessAsync(v);
    } else if (!SetVolumeIf(v, v > 0)) {
        return;
    }
    surface_.Invalidate();
}

void ControlCenter::SetBrightnessAsync(int percent)
{
    int v = std::clamp(percent, 0, 100);
    brightness_ = brightPending_ = v;
    for (DisplayBrightness& d : brightDisplays_) {
        if (d.brightness < 0)
            continue; // not adjustable
        d.brightness = v;
        monPending_.erase(d.id);
    }
    if (!brightBusy_) {
        // Dragging and the wheel share one worker, which follows the latest value.
        brightBusy_ = true;
        std::vector<DisplayBrightness> targets = brightDisplays_;
        fastWorker_.Post(L"bright", [this, targets = std::move(targets), v] {
            SetAllDisplaysBrightness(targets, v);
            PostResult(WM_CC_BRIGHT, [] {}, WPARAM(v));
        });
    }
}

void ControlCenter::SetMonitorBrightnessAsync(size_t index, int percent)
{
    if (index >= brightDisplays_.size() || brightDisplays_[index].brightness < 0)
        return;
    const int v = std::clamp(percent, 0, 100);
    brightDisplays_[index].brightness = v;
    brightness_ = AggregateBrightness(brightDisplays_);
    const std::wstring id = brightDisplays_[index].id;
    monPending_[id] = v;
    if (!monBusy_.insert(id).second)
        return;
    DisplayBrightness target = brightDisplays_[index];
    monPending_.erase(id);
    fastWorker_.Post(L"mon:" + id, [this, target = std::move(target), v] {
        SetDisplayBrightness(target, v);
        PostResult(WM_CC_MON_BRIGHT, [this, id = target.id, v] { monDone_.emplace_back(id, v); });
    });
}

bool ControlCenter::ActivateUri(const std::wstring& id)
{
    static constexpr std::pair<const wchar_t*, const wchar_t*> kUris[] = {
        {L"castproject", L"ms-settings:project"}, {L"dispsettings", L"ms-settings:display"}, {L"soundsettings", L"ms-settings:sound"},
        {L"mixer", L"ms-settings:apps-volume"},   {L"netsettings", L"ms-settings:network"},  {L"netstatus", L"ms-settings:network-status"},
        {L"netlist", L"ms-availablenetworks:"},   {L"btsettings", L"ms-settings:bluetooth"}, {L"btadd", L"ms-settings-connectabledevices:devicediscovery"},
        {L"weatherapp", L"bingweather:"},
    };
    for (const auto& [key, uri] : kUris)
        if (id == key)
            return Close(), OpenUri(uri), true;
    if (id.starts_with(L"bt:"))
        return Close(), OpenUri(L"ms-settings:bluetooth"), true;
    if (id == L"battery")
        return Close(), OpenUri(status_.battery ? L"ms-settings:batterysaver" : L"ms-settings:powersleep"), true;
    return false;
}

void ControlCenter::Activate(const std::wstring& id)
{
    if (id.starts_with(L"bt:")) { // an audio device connects or goes here; the rest are Settings'
        const size_t i = size_t(std::stoul(id.substr(3)));
        if (i < devices_.size() && devices_[i].audio) {
            ToggleBluetooth(i);
            return;
        }
    }
    if (ActivateWifi(id) || ActivateSubpage(id) || ActivateUri(id))
        return;
    if (id == L"wifi") {
        if (radios_.wifiPresent)
            SetRadioAsync(false, !radios_.wifiOn);
    } else if (id == L"bt") {
        if (radios_.btPresent)
            SetRadioAsync(true, !radios_.btOn);
    } else if (id == L"wifi-page") {
        ShowPage(Page::Wifi);
        Scan(true);
    } else if (id == L"bt-page") {
        ShowPage(Page::Bluetooth);
        ReadRadios(true);
    } else if (id == L"back") {
        Back();
    } else if (id == L"rescan") {
        Scan(true);
        surface_.Invalidate();
    } else if (id == L"mute") {
        if (status_.audio) {
            status_.muted = !status_.muted;
            fastWorker_.Post({}, [] { ToggleMute(); });
        }
        surface_.Invalidate();
        if (onChanged)
            onChanged();
    } else if (id.starts_with(L"mod:")) {
        FlipModule(id.substr(4));
    } else if (id == L"stage") {
        stageOn_ = !stageOn_;
        surface_.Invalidate();
        if (onStage)
            onStage(stageOn_);
    } else if (id == L"cast") {
        ShowPage(Page::Cast);
        ReadMode();
        finder_.Start(surface_.Hwnd(), WM_CC_DISPLAYS);
    } else if (id == L"castscan") {
        finder_.Start(surface_.Hwnd(), WM_CC_DISPLAYS);
        surface_.Invalidate();
    } else if (id == L"castpanel") {
        Close();
        SendWinK();
    } else if (id == L"sound-page") {
        ShowPage(Page::Sound);
        ReadAudio(true);
    } else if (id == L"display-page") {
        ShowPage(Page::Displays);
    } else if (id == L"disprefresh") {
        brightRead_ = false;
        ReadRadios(false);
        surface_.Invalidate();
    }
    Log(L"control: %s", id.starts_with(L"net:") ? L"network" : id.starts_with(L"bt:") ? L"device" : id.starts_with(L"disp:") ? L"project" : id.c_str());
}

void ControlCenter::SetStage(bool on, bool onRight)
{
    if (on == stageOn_ && onRight == stageRight_)
        return;
    stageOn_ = on;
    stageRight_ = onRight;
    if (surface_.Visible())
        surface_.Invalidate();
}

void ControlCenter::BrightnessChanged(int percent)
{
    bool updatedInternal = false;
    const bool lockAll = dragging_ == L"bright" || brightBusy_;
    for (size_t i = 0; i < brightDisplays_.size(); ++i) {
        DisplayBrightness& d = brightDisplays_[i];
        if (d.transport != BrightnessTransport::Wmi)
            continue;
        const bool lockOne = lockAll || monBusy_.contains(d.id) || dragging_ == L"mon:" + std::to_wstring(i);
        if (!lockOne && d.brightness != percent) {
            d.brightness = percent;
            updatedInternal = true;
        }
    }
    const int agg = brightDisplays_.empty() ? percent : AggregateBrightness(brightDisplays_);
    if (lockAll || (agg == brightness_ && !updatedInternal) || brightness_ == -1)
        return;
    brightness_ = agg;
    if (surface_.Visible())
        surface_.Invalidate();
}

void ControlCenter::OnProjected()
{
    auto r = TakeResult(castSlot_);
    if (!r || unsigned(r->first >> 1) != castGen_)
        return;
    connecting_.clear();
    if (r->first & 1) {
        projecting_ = std::move(r->second);
    } else if (surface_.Visible()) {
        // Windows refused (or the display wants a PIN): its own panel takes over.
        Close();
        SendWinK();
        return;
    }
    surface_.Invalidate();
}

void ControlCenter::OnRadiosResult()
{
    auto r = TakeResult(radioSlot_);
    radioBusy_ = false;
    if (!r || r->gen != radioGen_ || radioWriteBusy_) {
        if (radioPending_ && !radioWriteBusy_)
            ReadRadios(radioDevices_);
        return;
    }
    radios_ = r->radios;
    radiosRead_ = true;
    if (r->devicesRead) {
        devices_ = std::move(r->devices);
        devicesRead_ = true;
    }
    if (r->displaysRead) {
        brightRead_ = true;
        std::wstring heldId;
        if (dragging_.starts_with(L"mon:")) {
            const size_t idx = size_t(std::stoul(dragging_.substr(4)));
            if (idx < brightDisplays_.size())
                heldId = brightDisplays_[idx].id;
        }
        std::map<std::wstring, int> keptLevels;
        for (const DisplayBrightness& cur : brightDisplays_) {
            if (dragging_ == L"bright" || brightBusy_ || monBusy_.contains(cur.id) || monPending_.contains(cur.id) || cur.id == heldId)
                keptLevels[cur.id] = cur.brightness;
        }
        brightDisplays_ = std::move(r->brightDisplays);
        for (DisplayBrightness& d : brightDisplays_) {
            if (const auto it = keptLevels.find(d.id); it != keptLevels.end())
                d.brightness = it->second;
        }
        if (dragging_ != L"bright" && !brightBusy_)
            brightness_ = AggregateBrightness(brightDisplays_);
    } else if (r->brightness != -3) {
        brightRead_ = true;
        if (dragging_ != L"bright" && !brightBusy_)
            brightness_ = r->brightness;
    }
    if (r->devicesRead)
        SettleBluetooth();
    surface_.Invalidate();
    if (radioPending_ && !radioWriteBusy_)
        ReadRadios(radioDevices_);
}

void ControlCenter::OnMonitorBrightResult()
{
    auto done = TakeResult(monDone_);
    for (const auto& [id, lastWritten] : done) {
        monBusy_.erase(id);
        const auto pend = monPending_.find(id);
        if (pend == monPending_.end())
            continue;
        const int pendingVal = pend->second;
        monPending_.erase(pend);
        if (pendingVal == lastWritten)
            continue;
        for (size_t i = 0; i < brightDisplays_.size(); ++i) {
            if (brightDisplays_[i].id == id) {
                SetMonitorBrightnessAsync(i, pendingVal);
                break;
            }
        }
    }
}

void ControlCenter::OnAudioResult()
{
    auto r = TakeResult(audioSlot_);
    audioBusy_ = false;
    if (audioPending_ && !outputWriteBusy_)
        ReadAudio(audioIcons_);
    if (!r || r->gen != audioGen_ || outputWriteBusy_ || !surface_.Visible())
        return;
    if (!dragging_.empty() && dragging_ != L"slider")
        return; // an app's slider is held: keep what it shows
    bool missing = false;
    for (AudioApp& a : r->apps) {
        if (!a.icon.Empty())
            continue;
        auto old = std::ranges::find_if(apps_, [&](const AudioApp& o) { return o.key == a.key; });
        if (old != apps_.end() && !old->icon.Empty())
            a.icon = old->icon;
        else if (!r->icons && !a.path.empty() && !iconTried_.contains(a.key))
            missing = true;
        if (r->icons && iconTried_.size() > 256)
            iconTried_.clear();
        if (r->icons)
            iconTried_.insert(a.key);
    }
    outputs_ = std::move(r->outputs);
    apps_ = std::move(r->apps);
    audioRead_ = true;
    if (missing)
        ReadAudio(true);
    surface_.Invalidate();
}

void ControlCenter::OnWifiList()
{
    auto r = TakeResult(wifiListSlot_);
    scanBusy_ = false;
    bool again = scanPending_;
    if (again && surface_.Visible())
        Scan(scanRescan_);
    if (r && r->first > acceptedGen_ && surface_.Visible() && (r->first == scanGen_ || !r->second.networks.empty())) {
        acceptedGen_ = r->first;
        wifiStatus_ = r->second.status;
        wifiListAccessDenied_ = r->second.listAccessDenied;
        networks_ = std::move(r->second.networks);
        scanned_ = true;
        scanning_ = again || r->first != scanGen_;
        surface_.Invalidate();
    }
}
bool ControlCenter::HandleWorkerMessage(UINT m, WPARAM w)
{
    switch (m) {
    case WM_CC_MODULES: TakeModules(); return true;
    case WM_CC_RADIO_SET:
        radioWriteBusy_ = false, wifiWriteDone_ |= w != 0;
        if (wifiIntent_ || bluetoothIntent_)
            WriteRadios();
        else if (surface_.Visible())
            SetTimer(surface_.Hwnd(), kRadioRefreshTimer, wifiWriteDone_ ? 1500 : 900, nullptr);
        else
            wifiWriteDone_ = false;
        return true;
    case WM_CC_OUTPUT_SET:
        outputWriteBusy_ = false;
        if (!outputIntent_.empty())
            WriteOutput();
        else {
            if (onChanged)
                onChanged();
            if (surface_.Visible())
                ReadAudio(true);
        }
        return true;
    case WM_CC_RADIOS: OnRadiosResult(); return true;
    case WM_CC_AUDIO: OnAudioResult(); return true;
    case WM_CC_DISPLAYS: displays_ = finder_.Displays(), surface_.Invalidate(); return true;
    case WM_CC_PROJECTED: OnProjected(); return true;
    case WM_CC_BRIGHT:
        brightBusy_ = false;
        if (brightPending_ >= 0 && brightPending_ != int(w))
            SetBrightnessAsync(brightPending_);
        else
            brightPending_ = -1;
        return true;
    case WM_CC_MON_BRIGHT: OnMonitorBrightResult(); return true;
    case WM_CC_JOINED: OnJoined(); return true;
    case WM_CC_BT_DONE: OnBluetoothDone(); return true;
    case WM_WIFI_LIST: OnWifiList(); return true;
    default: return false;
    }
}

bool ControlCenter::HandleMouseMove(WPARAM w, POINT pt)
{
    if (!tracking_) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, surface_.Hwnd(), 0};
        tracking_ = TrackMouseEvent(&tme) != FALSE;
    }
    if (dragging_.empty() && pressed_ == L"mute" && status_.audio && (w & MK_LBUTTON) && std::abs(pt.x - downX_) > int(4 * surface_.Scale()))
        pressed_ = dragging_ = L"slider";
    if (!dragging_.empty() && (w & MK_LBUTTON)) {
        SetSliderAt(dragging_, float(pt.x) / surface_.Scale());
        return true;
    }
    if (!(w & MK_LBUTTON) && ReleasePointer())
        surface_.Invalidate();
    if (std::wstring h = HitAt(pt); h != hover_)
        hover_ = std::move(h), surface_.Invalidate();
    return true;
}

bool ControlCenter::HandleLeftDown(POINT pt)
{
    if (const float y = float(pt.y) / surface_.Scale(); y < cardTop_ || y >= cardTop_ + shownH_)
        return Close(), true;
    pressed_ = HitAt(pt);
    if ((pressed_ == L"slider" && status_.audio) || (pressed_ == L"bright" && CanSetBrightness()) || pressed_.starts_with(L"app:") ||
        pressed_.starts_with(L"mon:"))
        dragging_ = pressed_, SetCapture(surface_.Hwnd()), SetSliderAt(dragging_, float(pt.x) / surface_.Scale());
    else if (pressed_ == L"mute")
        downX_ = pt.x, SetCapture(surface_.Hwnd());
    else if (!pressed_.empty())
        surface_.Ripple(float(pt.x) / surface_.Scale(), float(pt.y) / surface_.Scale());
    surface_.Invalidate();
    return true;
}

bool ControlCenter::HandleLeftUp(POINT pt)
{
    const bool volume = dragging_ == L"slider", same = dragging_.empty() && !pressed_.empty() && HitAt(pt) == pressed_;
    const std::wstring h = pressed_;
    ReleasePointer();
    surface_.Invalidate();
    if (volume && onChanged)
        onChanged();
    else if (same)
        Activate(h);
    return true;
}

bool ControlCenter::HandleMouseWheel(WPARAM w, POINT pt)
{
    if (page_ != Page::Main) {
        if (page_ == Page::Displays) {
            const int notches = GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA;
            const std::wstring hit = HitAt(surface_.ScreenToContent(pt));
            if (notches && hit.starts_with(L"mon:")) {
                const size_t i = size_t(std::stoul(hit.substr(4)));
                if (i < brightDisplays_.size()) {
                    const int v = std::clamp(brightDisplays_[i].brightness + 2 * notches, 0, 100);
                    if (v != brightDisplays_[i].brightness)
                        SetMonitorBrightnessAsync(i, v), surface_.Invalidate();
                }
                return true;
            }
        }
        ScrollListAt(pt, GET_WHEEL_DELTA_WPARAM(w));
        return true;
    }
    const int notches = GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA;
    if (!notches)
        return true;
    const std::wstring hit = HitAt(surface_.ScreenToContent(pt));
    if (hit == L"bright" && brightness_ >= 0) {
        if (const int v = std::clamp(brightness_ + 2 * notches, 0, 100); v != brightness_)
            SetBrightnessAsync(v), surface_.Invalidate();
    } else if (status_.audio && (hit == L"slider" || hit == L"mute" || hit == L"sound-page") &&
               SetVolumeIf(std::clamp(status_.volume + 2 * notches, 0, 100), notches > 0)) {
        surface_.Invalidate();
        if (onChanged)
            onChanged();
    }
    return true;
}

bool ControlCenter::Message(UINT m, WPARAM w, LPARAM l, LRESULT& /*result*/)
{
    if (HandleWorkerMessage(m, w))
        return true;
    const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && surface_.Visible())
            Close();
        return false;
    case WM_TIMER:
        if (w == kCaretTimer) {
            caretOn_ = !caretOn_;
            surface_.Invalidate();
            return true;
        }
        if (w == kAudioRefreshTimer) {
            if (surface_.Visible() && page_ == Page::Sound && dragging_.empty())
                ReadAudio(false);
            return true;
        }
        if (w != kStatusTimer)
            return OnAsync(m, w, l);
        if (onChanged)
            onChanged();
        ReadRadios(page_ == Page::Bluetooth);
        if (page_ == Page::Cast)
            ReadMode();
        return true;
    case WM_MOUSEMOVE: return HandleMouseMove(w, pt);
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (dragging_.empty())
            hover_.clear(), pressed_.clear();
        surface_.Invalidate();
        return true;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(l) != surface_.Hwnd() && ReleasePointer(false))
            surface_.Invalidate();
        return true;
    case WM_LBUTTONDOWN: return HandleLeftDown(pt);
    case WM_LBUTTONUP: return HandleLeftUp(pt);
    case WM_MOUSEWHEEL: return HandleMouseWheel(w, pt);
    case WM_KEYDOWN:
    case WM_CHAR: return HandleKey(m, w);
    default: return OnAsync(m, w, l);
    }
}

bool ControlCenter::SetVolumeIf(int v, bool unmute)
{
    if (v == status_.volume && (!unmute || !status_.muted))
        return false;
    status_.volume = v;
    status_.muted = status_.muted && !unmute;
    fastWorker_.Post(L"vol", [v] { SetVolume(v); });
    return true;
}

void ControlCenter::WifiOp(WifiNetwork n, bool connect, UINT delayMs)
{
    KillTimer(surface_.Hwnd(), kWifiAgainTimer);
    wifiWorker_.Post({}, [this, n = std::move(n), connect, gen = scanGen_, delayMs] {
        connect ? ConnectWifi(n) : DisconnectWifi(&n.interfaceGuid);
        PostResult(WM_WIFI_AGAIN, [] {}, gen, LPARAM(delayMs));
    });
}

void ControlCenter::CastOp(std::wstring t)
{
    slowWorker_.Post({}, [this, t = std::move(t), g = castGen_]() mutable {
        bool ok = t.empty() ? StopProjecting() : ProjectTo(t);
        PostResult(WM_CC_PROJECTED, [this, g, ok, &t] { castSlot_.emplace((WPARAM(g) << 1) | WPARAM(ok), std::move(t)); });
    });
}

bool ControlCenter::OnAsync(UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CC_MODE && (ProjectionMode(w) != mode_ || int(l) != monitors_)) {
        mode_ = ProjectionMode(w);
        monitors_ = int(l);
        surface_.Invalidate();
    } else if (m == WM_WIFI_AGAIN && unsigned(w) == scanGen_ && surface_.Visible()) {
        SetTimer(surface_.Hwnd(), kWifiAgainTimer, UINT(l), nullptr);
    } else if (m == WM_TIMER && (w == kRadioRefreshTimer || w == kWifiAgainTimer)) {
        KillTimer(surface_.Hwnd(), w);
        if (surface_.Visible()) {
            if (w == kRadioRefreshTimer)
                ReadRadios(true);
            else if (onChanged)
                onChanged();
            if (w == kWifiAgainTimer || std::exchange(wifiWriteDone_, false))
                Scan(false);
        }
    } else if (m != WM_CC_MODE && m != WM_WIFI_AGAIN) {
        return false;
    }
    return true;
}

bool ControlCenter::ActivateSubpage(const std::wstring& id)
{
    if (id.starts_with(L"disp:")) {
        size_t i = size_t(std::stoul(id.substr(5)));
        if (i < displays_.size() && connecting_.empty() && displays_[i].id != projecting_) {
            connecting_ = displays_[i].id;
            CastOp(connecting_);
            surface_.Invalidate();
        }
        return true;
    }
    if (id == L"castoff") {
        CastOp({});
        return true;
    }
    if (id.starts_with(L"mode:")) {
        const ProjectionMode modes[4] = {ProjectionMode::Internal, ProjectionMode::Clone, ProjectionMode::Extend, ProjectionMode::External};
        ProjectionMode m = modes[std::clamp(int(std::stoul(id.substr(5))), 0, 3)];
        Close();
        fastWorker_.Post(L"sm", [m] { SetProjectionMode(m); });
        return true;
    }
    if (id.starts_with(L"out:")) {
        size_t i = size_t(std::stoul(id.substr(4)));
        if (i < outputs_.size() && !outputs_[i].isDefault) {
            for (size_t k = 0; k < outputs_.size(); ++k)
                outputs_[k].isDefault = k == i;
            outputIntent_ = outputs_[i].id;
            ++audioGen_;
            WriteOutput();
            surface_.Invalidate();
        }
        return true;
    }
    if (id.starts_with(L"amute:")) {
        size_t i = size_t(std::stoul(id.substr(6)));
        if (i < apps_.size()) {
            apps_[i].muted = !apps_[i].muted;
            ++audioGen_;
            fastWorker_.Post(L"am:" + apps_[i].key, [key = apps_[i].key, m = apps_[i].muted] { SetAppMute(key, m); });
            surface_.Invalidate();
        }
        return true;
    }
    if (id == L"locsettings") {
        Close();
        OpenUri(L"ms-settings:privacy-location");
        return true;
    }
    return false;
}

ControlCenter::Page ControlCenter::PageOf(List list)
{
    return list == List::Wifi           ? Page::Wifi :
           list == List::Bluetooth      ? Page::Bluetooth :
           list == List::Displays       ? Page::Cast :
           list == List::BrightDisplays ? Page::Displays :
                                          Page::Sound;
}

// The wheel over a list of the page showing scrolls it (only that one, as on macOS).
bool ControlCenter::ScrollListAt(POINT screen, int delta)
{
    if (page_ == Page::Main || !dragging_.empty())
        return false;
    const POINT p = surface_.ScreenToContent(screen);
    const float s = surface_.Scale(), x = float(p.x) / s, y = float(p.y) / s - cardTop_;
    for (size_t i = 0; i < size_t(List::Count); ++i) {
        const List list = List(i);
        const D2D1_RECT_F& r = listRooms_[i];
        if (PageOf(list) == page_ && x >= r.left && x < r.right && y >= r.top && y < r.bottom)
            return lists_[i].Wheel(delta, (list == List::Apps || list == List::BrightDisplays) ? kAppRowH : kRowH, ClockMs()) && (surface_.Invalidate(), true);
    }
    return false;
}

// A page's lists back at their top (Page::Main: every page's, as the centre opens).
void ControlCenter::ResetLists(Page page)
{
    for (size_t i = 0; i < size_t(List::Count); ++i)
        if (page == Page::Main || PageOf(List(i)) == page) {
            lists_[i].Reset();
            listRooms_[i] = {};
            listReveal_[i] = true;
        }
}

} // namespace atrium
