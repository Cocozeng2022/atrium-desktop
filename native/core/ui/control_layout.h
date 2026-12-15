// The control centre's main page measures (DIP), shared by its parts (control_center.cpp,
// control_modules.cpp) and mirrored by the settings app's StatusScene.
#pragma once

#include "design_tokens.h"

namespace atrium::control {

// The right-hand popups' width; modules of the module padding, a gap apart (DESIGN.md §10).
constexpr float kW = design::kPopupWidth, kGap = design::kPopupGap, kPad = design::kPopupPadModule;
constexpr float kModuleH = design::kRowXl; // a module's tile (Stage Manager, the system's switches): as tall as the sliders
constexpr float kTopH = 2 * kModuleH + kGap; // Wi-Fi and Bluetooth beside the battery over the cast
constexpr float kRowH = design::kRowM;
// Every module's leading column: 36 wide (the Wi-Fi and Bluetooth discs), the module padding in. The discs, the
// battery's ring and every symbol are centred on its middle; the words start 12 past it, in one line down the panel.
constexpr float kLeadW = 36, kLeadX = kPad + kLeadW / 2, kTextX = kPad + kLeadW + design::kSpaceM;

} // namespace atrium::control
