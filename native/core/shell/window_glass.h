// System app windows in the glass material (setting windowGlass): other apps' top-level windows get
// a real acrylic pane — the wallpaper is blurred live behind the whole window, so lists, cards and
// toolbars all sit on glass while the app still paints its own crisp text and partitions. DWM adds
// rounded corners and a highlight rim; a light, neutral veil keeps text readable in either theme.
// Transparency and blur feed a continuous mapping, so every slider step changes the glass and there
// is no preset cliff. Nothing is injected into other processes and nothing on disk is changed.
// Windows that were already layered, the shell and our own surfaces are left alone; every window
// touched is put back as it was when the setting is turned off or Atrium exits.
#pragma once

#include "settings.h"

#include <windows.h>

#include <memory>

namespace atrium {

class WindowGlass {
public:
    WindowGlass();
    ~WindowGlass();
    WindowGlass(const WindowGlass&) = delete;
    WindowGlass& operator=(const WindowGlass&) = delete;

    // Applies the setting and the global material; safe to call for every settings change.
    void Apply(const Settings& settings);
    // Puts every window back and removes the hooks (also done by the destructor).
    void Shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace atrium
