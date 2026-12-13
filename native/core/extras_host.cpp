#include "extras_host.h"

#include "bar.h"
#include "log.h"
#include "posted.h"
#include "settings.h"
#include "shell/keyboard_hook.h"

#include <algorithm>

namespace atrium {

namespace {

// The workers' news, on ExtrasHost's own window.
constexpr UINT WM_MEDIA_STATE = WM_APP + 1; // lParam: MediaSnapshot*
constexpr UINT WM_STACKS_READY = WM_APP + 2;
constexpr UINT WM_MEDIA_WAKE = WM_APP + 3;
constexpr UINT WM_SPOTLIGHT = WM_APP + 4; // its shortcut, from the hook thread
constexpr UINT WM_LAUNCHPAD_KEY = WM_APP + 5; // Launchpad's shortcut, from the hook thread
constexpr wchar_t kWindowClass[] = L"AtriumExtras";

// nowPlayingMotion as the bars' reach.
float Intensity(const std::wstring& motion)
{
    if (motion == L"off")
        return 0.f;
    if (motion == L"subtle")
        return 0.55f;
    return motion == L"vivid" ? 1.45f : 1.f;
}

// A click on an entry whose popup is open closes it; the click that just closed it (the popup lost
// the focus to the same bar) does not open it again.
template<class Popup> bool JustClosed(const Popup& popup, bool sameBar) { return sameBar && GetTickCount64() - popup.LastClosed() < 400; }

} // namespace

HWND ExtrasHost::CreateHost(HINSTANCE instance, ExtrasHost* self)
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = Proc;
    wc.hInstance = instance;
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc); // a second host (never made) would find it registered
    const HWND h = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    if (h)
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    return h;
}

LRESULT CALLBACK ExtrasHost::Proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    auto* self = reinterpret_cast<ExtrasHost*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_MEDIA_STATE) {
        const auto snapshot = TakePosted<MediaSnapshot>(l); // always taken back; a stale one is dropped
        if (self && self->media_ && snapshot)
            self->OnMedia(*snapshot);
        return 0;
    }
    if (self && m == WM_STACKS_READY) {
        self->stacks_.Refresh();
        return 0;
    }
    if (self && m == WM_SPOTLIGHT) {
        self->ToggleSpotlight();
        return 0;
    }
    if (self && m == WM_LAUNCHPAD_KEY) {
        self->ToggleLaunchpad();
        return 0;
    }
    if (self && m == WM_MEDIA_WAKE) {
        self->wakeQueued_->store(false, std::memory_order_release);
        self->WakeMusic();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

ExtrasHost::ExtrasHost(HINSTANCE instance, AppCatalog& catalog, ForEachBar forBars)
    : forBars_(std::move(forBars)),
      host_(CreateHost(instance, this)),
      feed_(std::make_shared<MusicFeed>()),
      launchpad_(instance, catalog),
      card_(instance),
      stackModel_(host_, WM_STACKS_READY),
      stacks_(instance, stackModel_),
      spotlight_(instance, catalog)
{
    card_.SetFeed(feed_);
    card_.onCommand = [this](MediaCommand command, int64_t positionUs) {
        if (media_)
            media_->Command(command, positionUs);
    };
    card_.onClose = [this] { UpdateSampling(); };
    stacks_.onManageFolders = [this] {
        if (onOpenSettings)
            onOpenSettings(L"stacks");
    };
    spotlight_.onEnhance = [this] {
        if (onOpenSettings)
            onOpenSettings(L"spotlight");
    };
}

ExtrasHost::~ExtrasHost()
{
    if (spotlightHook_ > 0)
        KeyboardHook::Instance().Remove(std::exchange(spotlightHook_, 0));
    if (launchpadHook_ > 0)
        KeyboardHook::Instance().Remove(std::exchange(launchpadHook_, 0));
    Shutdown();
    if (host_) {
        SetWindowLongPtrW(host_, GWLP_USERDATA, 0);
        DestroyWindow(host_);
    }
}

void ExtrasHost::Apply(const Settings& s, float radius)
{
    const float intensity = Intensity(s.nowPlayingMotion);
    const bool loop = s.nowPlayingRhythm == L"loop";
    const bool motionChanged = intensity != feed_->intensity.exchange(intensity, std::memory_order_relaxed);
    const bool rhythmChanged = loop != feed_->loop.exchange(loop, std::memory_order_relaxed);
    liveRhythm_ = s.nowPlayingMotion != L"off" && !loop;
    musicMenu_ = s.menuBar && std::ranges::find(s.menuBarItems, L"nowplaying") != s.menuBarItems.end();
    musicOn_ = s.showNowPlaying || musicMenu_;
    if (musicOn_ && !media_) {
        samplingActive_.reset();
        const std::shared_ptr<MusicFeed> feed = feed_;
        const std::shared_ptr<std::atomic<bool>> wakeQueued = wakeQueued_;
        const HWND host = host_;
        bool wasAudible = false;
        media_ = std::make_unique<MediaSessionWatcher>(host_, WM_MEDIA_STATE, [feed, wakeQueued, host, wasAudible](float peak, bool sampling) mutable {
            feed->peak.store(peak, std::memory_order_relaxed);
            if (sampling)
                feed->playing.store(true, std::memory_order_relaxed);
            const bool audible = feed->playing.load(std::memory_order_relaxed) && MusicBars::Loudness(feed->EffectivePeak()) > 0.f;
            if (audible && (!wasAudible || feed->needWake.exchange(false, std::memory_order_acq_rel)) && host &&
                !wakeQueued->exchange(true, std::memory_order_acq_rel)) {
                if (!PostMessageW(host, WM_MEDIA_WAKE, 0, 0))
                    wakeQueued->store(false, std::memory_order_release);
            }
            wasAudible = audible;
        });
    } else if (!musicOn_ && media_) {
        media_.reset();
        samplingActive_.reset();
        OnMedia(MediaSnapshot{}); // the entry and its card go with the setting
    }
    if (media_) {
        media_->SetFilter(s.nowPlayingShowPaused, s.nowPlayingAppMode, s.nowPlayingApps);
        UpdateSampling();
    }
    feed_->playing.store(musicOn_ && last_.active && last_.state == MediaPlaybackState::Playing, std::memory_order_relaxed);
    if (motionChanged || rhythmChanged)
        WakeMusic();
    const bool stacksChanged =
        !stacksCached_ || stacksOn_ != s.showFolderStacks || lastFolderStacks_ != s.folderStacks || lastFolderStackFiles_ != s.folderStackFiles;
    stacksCached_ = true;
    stacksOn_ = s.showFolderStacks;
    lastFolderStacks_ = s.folderStacks;
    lastFolderStackFiles_ = s.folderStackFiles;
    stacks_.SetOptions(s.folderStackLayout != L"column", size_t(s.folderStackMax));
    if (stacksChanged)
        stackModel_.SetFolders(stacksOn_ ? s.folderStacks : std::vector<std::wstring>{}, stacksOn_ ? s.folderStackFiles : std::vector<std::wstring>{},
                               96); // read once at a size every scale draws from
    if (!stacksOn_)
        stacks_.Close();
    launchpadOn_ = s.launchpad;
    launchpad_.SetTint(s.launchpadMaterial == L"tint");
    launchpad_.SetFullscreen(s.launchpadLayout == L"fullscreen");
    launchpad_.SetHideLabels(s.launchpadHideLabels);
    if (!launchpadOn_)
        launchpad_.Close(false);
    PrewarmLaunchpad();
    ApplyLaunchpadShortcut(s);
    ApplySpotlight(s, radius);
    card_.SetRadius(radius);
    launchpad_.SetRadius(radius);
    stacks_.SetRadius(radius);
}

void ExtrasHost::ConfigureBar(Bar& bar)
{
    bar.SetMusic(feed_, musicShown_, MusicTip());
    bar.onExtraClick = [this, &bar](const std::wstring& key, RECT entry) { Click(bar, key, entry); };
    bar.onTuckChanged = [this] { UpdateSampling(); };
}

void ExtrasHost::OnBarRetiring(const Bar* bar)
{
    if (!bar || lastBar_ != bar)
        return;
    lastBar_ = nullptr;
    launchpad_.Close(false);
    spotlight_.Close();
    card_.Close();
    stacks_.Close();
    UpdateSampling();
}

void ExtrasHost::UpdateSampling()
{
    if (!media_)
        return;
    const bool cardVisible = card_.Visible();
    media_->SetCardVisible(cardVisible);
    bool seen = cardVisible || (musicMenu_ && musicShown_);
    forBars_([&](Bar& bar) { seen = seen || bar.Seen(); });
    const bool want = liveRhythm_ && seen;
    if (samplingActive_ == want)
        return;
    samplingActive_ = want;
    media_->SetSamplingActive(want);
}

void ExtrasHost::WakeMusic()
{
    forBars_([](Bar& b) { b.WakeRender(); });
    card_.WakeBars();
    if (menuMusicWake_)
        menuMusicWake_();
}

void ExtrasHost::Click(Bar& bar, const std::wstring& key, RECT entry)
{
    const bool sameBar = &bar == lastBar_;
    if (key == L"#launchpad") {
        if (sameBar && (launchpad_.Visible() || JustClosed(launchpad_, sameBar))) {
            launchpad_.Close(false);
            return;
        }
        lastBar_ = &bar;
        MONITORINFO mi{sizeof(mi)};
        RECT barRect = bar.BarRect();
        GetMonitorInfoW(MonitorFromRect(&barRect, MONITOR_DEFAULTTONEAREST), &mi);
        launchpad_.Open(mi.rcWork, bar.PreviousForeground());
    } else if (key == L"#spotlight") {
        if (spotlight_.Visible() || JustClosed(spotlight_, true)) {
            spotlight_.Close();
            return;
        }
        lastBar_ = &bar;
        launchpad_.Close(false);
        card_.Close();
        stacks_.Close();
        MONITORINFO mi{sizeof(mi)};
        RECT barRect = bar.BarRect();
        GetMonitorInfoW(MonitorFromRect(&barRect, MONITOR_DEFAULTTONEAREST), &mi);
        spotlight_.Open(mi.rcWork, bar.PreviousForeground());
    } else if (key == L"#music") {
        if (sameBar && (card_.Visible() || JustClosed(card_, sameBar))) {
            card_.Close();
            UpdateSampling();
            return;
        }
        lastBar_ = &bar;
        card_.Open(entry, bar.BarRect());
    } else if (key == L"#stacks") {
        if (sameBar && (stacks_.Visible() || JustClosed(stacks_, sameBar))) {
            stacks_.Close();
            return;
        }
        lastBar_ = &bar;
        stacks_.Open(entry, bar.BarRect());
    } else {
        return;
    }
    UpdateSampling();
    if (onPanelsChanged)
        onPanelsChanged();
}

void ExtrasHost::OnMedia(const MediaSnapshot& snapshot)
{
    const bool playing = snapshot.active && snapshot.state == MediaPlaybackState::Playing;
    if (!playing)
        feed_->peak.store(0.f);
    feed_->playing.store(playing);
    const bool shown = musicOn_ && snapshot.active;
    const bool changed = shown != musicShown_;
    musicShown_ = shown;
    last_ = snapshot;
    // Every bar learns whether the entry is there (a layout) and wakes for the bars' motion.
    const std::wstring tip = MusicTip();
    forBars_([&](Bar& bar) { bar.SetMusic(feed_, shown, tip); });
    if (menuMusic_)
        menuMusic_(feed_, shown, tip);
    if (changed)
        Log(L"now playing: entry %s", shown ? L"shown" : L"gone");
    card_.Update(snapshot);
    UpdateSampling();
}

void ExtrasHost::SetMenuMusic(std::function<void(const std::shared_ptr<MusicFeed>& feed, bool shown, const std::wstring& tip)> changed,
                              std::function<void()> wake)
{
    menuMusic_ = std::move(changed);
    menuMusicWake_ = std::move(wake);
    if (menuMusic_)
        menuMusic_(feed_, musicShown_, MusicTip());
}

void ExtrasHost::ToggleNowPlaying(RECT entry, RECT bar)
{
    if (card_.Visible() || JustClosed(card_, lastBar_ == nullptr)) {
        card_.Close();
    } else {
        lastBar_ = nullptr; // the menu bar's
        card_.Open(entry, bar);
    }
    UpdateSampling();
    if (onPanelsChanged)
        onPanelsChanged();
}

std::wstring ExtrasHost::MusicTip() const
{
    if (last_.title.empty())
        return last_.appName;
    return last_.artist.empty() ? last_.title : last_.title + L" \u00b7 " + last_.artist;
}

void ExtrasHost::OnCatalogChanged(bool listChanged)
{
    launchpad_.Refresh(listChanged);
    spotlight_.Refresh();
    if (listChanged)
        PrewarmLaunchpad();
}

// Every app's icon read ahead for the main display, so Launchpad opens with them all.
void ExtrasHost::PrewarmLaunchpad()
{
    if (!launchpadOn_)
        return;
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi))
        launchpad_.Prewarm(mi.rcWork);
}

void ExtrasHost::PickApps(std::wstring title, const std::vector<std::wstring>& chosen, Launchpad::PickDone done)
{
    POINT pt{};
    GetCursorPos(&pt);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
    launchpad_.Pick(mi.rcWork, std::move(title), chosen, std::move(done));
}

void ExtrasHost::ApplySpotlight(const Settings& s, float radius)
{
    spotlightKeys_ = !s.spotlight ? 0 : s.spotlightShortcut == L"ctrl+space" ? 2 : s.spotlightShortcut == L"off" ? 0 : 1;
    if (spotlightKeys_ != 0 && spotlightHook_ <= 0)
        spotlightHook_ = KeyboardHook::Instance().Add(&ExtrasHost::SpotlightKey, this);
    else if (spotlightKeys_ == 0 && spotlightHook_ > 0)
        KeyboardHook::Instance().Remove(std::exchange(spotlightHook_, 0));
    spotlightOn_ = s.spotlight;
    spotlight_.SetRadius(radius);
    if (!spotlightOn_)
        spotlight_.Close();
}

bool ExtrasHost::SpotlightKey(void* context, DWORD vk, DWORD, bool, bool down, bool, ULONG_PTR extraInfo)
{
    auto* self = static_cast<ExtrasHost*>(context);
    if (vk != VK_SPACE || extraInfo == kAtriumSyntheticKey)
        return false;
    const int keys = self->spotlightKeys_.load(std::memory_order_relaxed);
    auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    const bool alt = held(VK_MENU), ctrl = held(VK_CONTROL), shift = held(VK_SHIFT), win = held(VK_LWIN) || held(VK_RWIN);
    const bool match = !shift && !win && ((keys == 1 && alt && !ctrl) || (keys == 2 && ctrl && !alt));
    if (!match) {
        if (!down)
            self->spotlightHeld_ = false;
        return false;
    }
    if (!down) {
        self->spotlightHeld_ = false;
        return true;
    }
    if (self->spotlightHeld_.exchange(true))
        return true; // the key repeating
    if (keys == 1) {
        // A key nobody uses between Alt's press and release: the app in front does not take the lone
        // Alt for its menu bar.
        INPUT in[2]{};
        for (INPUT& i : in)
            i.type = INPUT_KEYBOARD, i.ki.wVk = 0xE8, i.ki.dwExtraInfo = kAtriumSyntheticKey;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
    }
    PostMessageW(self->host_, WM_SPOTLIGHT, 0, 0);
    return true;
}

void ExtrasHost::ApplyLaunchpadShortcut(const Settings& s)
{
    launchpadKeys_ = !launchpadOn_ ? 0 : s.launchpadShortcut == L"alt+l" ? 2 : s.launchpadShortcut == L"off" ? 0 : 1;
    if (launchpadKeys_ != 0 && launchpadHook_ <= 0)
        launchpadHook_ = KeyboardHook::Instance().Add(&ExtrasHost::LaunchpadKey, this);
    else if (launchpadKeys_ == 0 && launchpadHook_ > 0)
        KeyboardHook::Instance().Remove(std::exchange(launchpadHook_, 0));
}

bool ExtrasHost::LaunchpadKey(void* context, DWORD vk, DWORD, bool, bool down, bool, ULONG_PTR extraInfo)
{
    auto* self = static_cast<ExtrasHost*>(context);
    const int keys = self->launchpadKeys_.load(std::memory_order_relaxed);
    if (vk != (keys == 2 ? DWORD('L') : DWORD(VK_OEM_3)) || extraInfo == kAtriumSyntheticKey) // Alt+L, or Alt+` (the key under Esc)
        return false;
    auto held = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    const bool match = keys != 0 && held(VK_MENU) && !held(VK_CONTROL) && !held(VK_SHIFT) && !held(VK_LWIN) && !held(VK_RWIN);
    if (!match) {
        if (!down)
            self->launchpadHeld_ = false;
        return false;
    }
    if (!down) {
        self->launchpadHeld_ = false;
        return true;
    }
    if (self->launchpadHeld_.exchange(true))
        return true; // the key repeating
    // As Spotlight's: a key nobody uses before Alt goes up, so the app in front does not open its menu.
    INPUT in[2]{};
    for (INPUT& i : in)
        i.type = INPUT_KEYBOARD, i.ki.wVk = 0xE8, i.ki.dwExtraInfo = kAtriumSyntheticKey;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
    PostMessageW(self->host_, WM_LAUNCHPAD_KEY, 0, 0);
    return true;
}

void ExtrasHost::ToggleLaunchpad()
{
    if (!launchpadOn_)
        return;
    if (launchpad_.Visible()) {
        launchpad_.Close(false);
        return;
    }
    POINT pt{};
    GetCursorPos(&pt);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
    spotlight_.Close();
    card_.Close();
    stacks_.Close();
    launchpad_.Open(mi.rcWork, GetForegroundWindow());
}

void ExtrasHost::ToggleSpotlight()
{
    if (!spotlightOn_)
        return;
    POINT pt{};
    GetCursorPos(&pt);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY), &mi);
    if (!spotlight_.Visible()) {
        launchpad_.Close(false);
        card_.Close();
        stacks_.Close();
    }
    spotlight_.Toggle(mi.rcWork, GetForegroundWindow());
    if (onPanelsChanged)
        onPanelsChanged();
}

void ExtrasHost::ClosePopups()
{
    lastBar_ = nullptr;
    spotlight_.Close();
    launchpad_.Close(false);
    card_.Close();
    stacks_.Close();
    UpdateSampling();
}

bool ExtrasHost::AnyPopupVisible() const { return launchpad_.Visible() || card_.Visible() || stacks_.Visible() || spotlight_.Visible(); }

void ExtrasHost::Shutdown()
{
    ClosePopups();
    media_.reset();
}

} // namespace atrium
