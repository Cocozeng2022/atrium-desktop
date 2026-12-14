// What a notification card does when it is clicked, and when its sender's app comes to the front.
#pragma once

#include "notice.h"
#include "shell/messengers.h"
#include "win32_path.h"

#include <windows.h>

#include <string>
#include <string_view>

namespace atrium {

class Notifications;
class TaskModel;
class TrayModel;
struct TrayIcon;
class WeChatSource;

bool TrayIconMatchesNotice(const TrayIcon& icon, const Notice& n);

enum class NoticeAppRoute { OpenSystemNotificationCenter, ActivateTitleWindow, WeChatOpenChat, ClickTrayIcon, ShowAppWindow, ActivateAumid, ShellOpen };

struct NoticeAppRouteInput {
    bool hasMatchingTitleWindow = false, isWeChatChat = false, hasTrayIcon = false, trayFlashing = false, hasAppWindow = false, isPackagedAumid = false,
         openSystemNotificationCenter = false;
};

bool ShouldOpenSystemNotificationCenter(std::wstring_view source, std::wstring_view appId);
bool NoticeMatchesExecutable(std::wstring_view foldedAppId, const std::wstring& exe);
NoticeAppRoute ChooseNoticeAppRoute(const NoticeAppRouteInput& in, std::wstring_view foldedAppId = {});

struct NoticeActionEnv {
    TrayModel* tray = nullptr;
    TaskModel* tasks = nullptr;
    WeChatSource* wechat = nullptr;
    void (*openSettings)(const wchar_t* page) = nullptr;
};
bool RunNoticeAction(const NoticeActionEnv& env, const Notice& n);
IconImage ResolveNoticeIcon(const NoticeActionEnv& env, const Notice& n);
bool IsMessengerMainWindow(HWND h, Messenger m);
bool HasOtherMessengerMainPid(Messenger m, DWORD pid, const TrayModel* tray = nullptr, const TaskModel* tasks = nullptr, const WeChatSource* wechat = nullptr);
bool WithdrawForegroundMessenger(MessengerAlerts& alerts, Notifications* notes, MessengerBadgeTracker* badges = nullptr, WeChatSource* wechat = nullptr,
                                 const TrayModel* tray = nullptr, const TaskModel* tasks = nullptr);
Notice BuildMessengerCardNotice(Messenger m, DWORD pid, const MessengerSourceMeta& meta);
} // namespace atrium
