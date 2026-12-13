// Moonrise's windows: one thin sea layer along a Dock's screen edge, and the
// glass balls that rise out of it. The sea is shared by every ball on that
// Dock; each app gets its own ball and its own timeline, so different apps can
// rise and fall independently. Lives on the UI thread.
#pragma once

#include "icon_image.h"
#include "ui/buoy_model.h"
#include "ui/moonrise_model.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace atrium {

class Bar;

struct MoonConfig {
    BuoyTuning buoy{};
    MoonSeaTuning sea{};
    bool clickThrough = false;
    bool followDock = true; // false: sea fixed to the screen's bottom edge
};

class Moonrise {
public:
    explicit Moonrise(HINSTANCE instance);
    ~Moonrise();

    Moonrise(const Moonrise&) = delete;
    Moonrise& operator=(const Moonrise&) = delete;

    void SetConfig(const MoonConfig& config);
    const MoonConfig& Config() const { return config_; }

    // A new attention for `key` on this bar. Same app extends/rises again;
    // different apps add another ball on the same sea.
    void Announce(Bar& bar, const std::wstring& key);
    // A second flash for an app that already has a ball: extend/rise/spin it.
    // Ignored when that app has no live ball (the first edge still creates it).
    void NotifyAgain(Bar& bar, const std::wstring& key);
    void CancelFor(Bar& bar);
    void CancelAll();
    void OnBarShown(Bar& bar);

    std::function<void(const std::wstring& key, HMONITOR monitor)> onActivate;
    std::function<IconImage(const std::wstring& key, int px)> iconProvider;

private:
    class Host;
    HINSTANCE instance_ = nullptr;
    MoonConfig config_{};
    std::vector<std::unique_ptr<Host>> hosts_;
};

} // namespace atrium
