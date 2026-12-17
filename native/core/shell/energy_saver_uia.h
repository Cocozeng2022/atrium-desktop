// Instant, silent Energy Saver toggle via the Settings app's real XAML switch.
#pragma once

namespace atrium {

// Switches the Windows 11 Energy Saver to `on` immediately and returns whether
// the live state changed. The Settings window is used in the background and
// closed again if this call opened it; the foreground window is not stolen.
bool ToggleEnergySaverViaUia(bool on);

} // namespace atrium
