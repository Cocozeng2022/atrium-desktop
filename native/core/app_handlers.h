// Host window message-group dispatchers and messenger/shell event handlers.
#pragma once

#include "shell/badge_apps.h"
#include "shell/messengers.h"

#include <windows.h>

#include <string>

namespace atrium {

bool MessengerOn(Messenger m);
void MessengerFlashed(const std::wstring& program, DWORD pid = 0, const std::wstring& hostKey = {});
BadgeApp BadgeAppOfWindow(HWND root);
void BadgeAppFlashed(HWND window, const std::wstring& program);
bool WithdrawForegroundBadgeApp();
void ReleaseAllAppBars();
void HandleTaskbarCreated();
bool HandleUiAndStatusMessage(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT& result);
bool HandleSystemAndLifecycleMessage(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT& result);

} // namespace atrium
