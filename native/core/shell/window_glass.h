// System app windows in the glass material (setting windowGlass): the global material is laid over
// other apps' top-level windows. Liquid glass is clear: the whole window is composited translucently
// so lists, cards and toolbars show the wallpaper through, with DWM rounded corners and a highlight
// rim; frosted glass keeps the acrylic backdrop. Nothing is injected into other processes and nothing
// on disk is changed. Windows that were already layered, the shell and our own surfaces are left
// alone; every window touched is put back as it was when the setting is turned off or Atrium exits.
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
