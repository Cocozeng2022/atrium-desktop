#include "notice_actions.h"
#include "shell/badge_apps.h"
#include "shell/messengers.h"
#include "shell/notification_listener.h"
#include "shell/task_rules.h"
#include "shell/tray_model.h"
#include "shell/wechat_db.h"
#include "shell/wechat_source.h"
#include "ui/notification_layout.h"

#include <bcrypt.h>
#include <gtest/gtest.h>
#include <windows.h>
#include <winsqlite/winsqlite3.h>

#include <array>
#include <cstring>
#include <map>
#include <vector>

using namespace atrium;

namespace {

TEST(MessengersTest, ProgramAndNoticeRecognition)
{
    EXPECT_EQ(MessengerOfProgram(L"D:\\Download App\\Tencent\\Weixin\\Weixin.exe"), Messenger::WeChat) << "WeChat 4 by its program";
    EXPECT_EQ(MessengerOfProgram(L"C:\\Program Files (x86)\\Tencent\\TIM\\Bin\\TIM.exe"), Messenger::QQ) << "TIM recognized as QQ";
    EXPECT_EQ(MessengerOfNotice(L"windows", L"TIM", L"TIM"), Messenger::QQ) << "TIM notification recognized as QQ";
    EXPECT_EQ(MessengerOfProgram(L"c:\\program files\\wxwork\\WXWork.exe"), Messenger::WeCom) << "WeCom by its program";
    EXPECT_EQ(MessengerOfProgram(L"D:\\Tencent\\WXWorkLocalPro\\WXWorkLocalPro.exe"), Messenger::WeCom) << "WeCom private edition";
    EXPECT_EQ(MessengerOfProgram(L"DingTalk.exe"), Messenger::DingTalk) << "DingTalk by its file name";
    EXPECT_EQ(MessengerOfProgram(L"C:\\Windows\\explorer.exe"), Messenger::None) << "other programs are none of them";
    EXPECT_EQ(MessengerOfNotice(L"windows", L"QQ", L"QQ"), Messenger::QQ) << "QQ's Windows notification (AUMID QQ)";
    EXPECT_EQ(MessengerOfNotice(L"windows", L"\u9489\u9489", L""), Messenger::DingTalk) << "a notification by its shown name";
    EXPECT_EQ(MessengerOfNotice(L"wechat", L"WeChat", L""), Messenger::WeChat) << "the WeChat reader's card";
    EXPECT_EQ(MessengerOfNotice(L"windows", L"Mail", L"microsoft.windowscommunicationsapps_8wekyb3d8bbwe!microsoft.windowslive.mail"), Messenger::None)
        << "other apps' notifications follow notifyListener";
    EXPECT_EQ(MessengerOfNotice(L"windows", L"QQ Music", L"QQMusic"), Messenger::None) << "a name only containing QQ is not QQ";
}

TEST(MessengersTest, MessengerAlertsAndMultiInstance)
{
    MessengerAlerts alerts;
    EXPECT_TRUE(alerts.Flash(Messenger::WeCom, 1000)) << "a first flash begins a burst";
    EXPECT_FALSE(alerts.Flash(Messenger::WeCom, 1500)) << "flashes within a burst add nothing";
    EXPECT_TRUE(alerts.Due(3000).empty()) << "nothing is due before the wait";
    auto due = alerts.Due(4000);
    ASSERT_EQ(due.size(), 1u) << "a burst with no card gets a plain one";
    EXPECT_EQ(due[0], Messenger::WeCom) << "a burst with no card gets a plain one";
    EXPECT_TRUE(alerts.Due(9000).empty()) << "once";
    EXPECT_FALSE(alerts.Flash(Messenger::WeCom, 9000)) << "a flash soon after the last is the same burst";
    EXPECT_TRUE(alerts.Flash(Messenger::WeCom, 30000)) << "after a quiet spell a new burst";
    alerts.Noticed(Messenger::WeCom, 31000);
    EXPECT_TRUE(alerts.Due(34000).empty()) << "a card with the text follows: no plain card";
    alerts.Noticed(Messenger::QQ, 50000);
    EXPECT_FALSE(alerts.Flash(Messenger::QQ, 52000)) << "QQ flashes do not synthesize textless notification cards";
    EXPECT_TRUE(alerts.Due(56000).empty()) << "a card just before the flash counts too";
    bool waiting = false;
    EXPECT_TRUE(alerts.Flash(Messenger::WeChat, 60000) && alerts.Due(61000, &waiting).empty() && waiting) << "still waiting";
    alerts.Cancel(Messenger::WeChat);
    EXPECT_TRUE(alerts.Due(65000, &waiting).empty() && !waiting) << "cancelled burst produces no plain card";
    EXPECT_TRUE(alerts.Flash(Messenger::WeChat, 66000)) << "flash after cancel begins a new burst";

    // Multi-instance isolation for apps that still use flash-only fallback cards.
    MessengerAlerts multi;
    EXPECT_TRUE(multi.Flash(Messenger::WeCom, 1000, 101) && multi.Flash(Messenger::WeCom, 1100, 202)) << "two WeCom PIDs begin independent flash bursts";
    multi.Noticed(Messenger::WeCom, 1200, 101);
    multi.Cancel(Messenger::WeChat, 303);
    const auto dueMulti = multi.DueInstances(5000);
    ASSERT_EQ(dueMulti.size(), 1u) << "noticed/cancel on PID 101 does not suppress PID 202";
    EXPECT_EQ(dueMulti[0], (MessengerAlerts::DueAlert{Messenger::WeCom, 202})) << "noticed/cancel on PID 101 does not suppress PID 202";
    MessengerAlerts qqFlashes;
    for (ULONGLONG now : {1000ull, 1500ull, 12000ull, 30000ull}) {
        EXPECT_TRUE(!qqFlashes.Flash(Messenger::QQ, now, 101) && !qqFlashes.Flash(Messenger::QQ, now, 202)) << "flashing QQ accounts do not arm fallback cards";
        EXPECT_TRUE(qqFlashes.DueInstances(now + 4000).empty()) << "repeated unread QQ flashes never create blank reminder cards";
    }
    EXPECT_TRUE(multi.Flash(Messenger::WeChat, 10000, 111) && multi.Flash(Messenger::WeChat, 10100, 222)) << "two WeChat PIDs begin independent flash bursts";
    multi.Cancel(Messenger::WeChat, 111);
    const auto dueWeChat = multi.DueInstances(14000);
    ASSERT_EQ(dueWeChat.size(), 1u) << "cancelling one WeChat PID keeps sibling PID pending";
    EXPECT_EQ(dueWeChat[0], (MessengerAlerts::DueAlert{Messenger::WeChat, 222})) << "cancelling one WeChat PID keeps sibling PID pending";

    Notice cardPid1{.source = L"wechat", .title = L"文件传输助手", .pid = 111};
    Notice cardPid2{.source = L"wechat", .title = L"文件传输助手", .pid = 222};
    const Notice withdrawPid1{.source = L"wechat", .title = L"文件传输助手", .unread = false, .pid = 111};
    EXPECT_TRUE(notification::WithdrawNotice(cardPid1, withdrawPid1)) << "matching PID withdraws notice";
    EXPECT_FALSE(notification::WithdrawNotice(cardPid2, withdrawPid1)) << "mismatched PID must not withdraw sibling account notice";
}

TEST(MessengersTest, WeChatTime)
{
    EXPECT_TRUE(IsWeChatTime(L"17:06")) << "24h clock time";
    EXPECT_TRUE(IsWeChatTime(L"10/27")) << "month/day date";
    EXPECT_TRUE(IsWeChatTime(L"2025/10/27")) << "slash date";
    EXPECT_TRUE(IsWeChatTime(L"2025-10-27")) << "dash date";
    EXPECT_TRUE(IsWeChatTime(L"刚刚")) << "just now";
    EXPECT_TRUE(IsWeChatTime(L"昨天")) << "yesterday in Chinese";
    EXPECT_TRUE(IsWeChatTime(L"前天")) << "day before yesterday in Chinese";
    EXPECT_TRUE(IsWeChatTime(L"星期三")) << "weekday in Chinese";
    EXPECT_TRUE(IsWeChatTime(L"Yesterday")) << "yesterday in English";
    EXPECT_TRUE(IsWeChatTime(L"3:45 PM")) << "12h PM time";
    EXPECT_TRUE(IsWeChatTime(L"11:05 am")) << "12h am time";
    EXPECT_TRUE(IsWeChatTime(L"5分钟前")) << "minutes ago";
    EXPECT_TRUE(IsWeChatTime(L"2小时前")) << "hours ago";
    EXPECT_TRUE(IsWeChatTime(L"2025年10月27日")) << "CJK full date";
    EXPECT_FALSE(IsWeChatTime(L"")) << "empty string is not a time";
    EXPECT_FALSE(IsWeChatTime(L"你好")) << "greeting text is not a time";
    EXPECT_FALSE(IsWeChatTime(L"[图片]")) << "media tag is not a time";
    EXPECT_FALSE(IsWeChatTime(L"---")) << "punctuation alone is not a time";
    EXPECT_TRUE(!IsWeChatTime(L"1") && !IsWeChatTime(L"666") && !IsWeChatTime(L"123456")) << "pure numbers are not times";
}

TEST(MessengersTest, WeChatRows)
{
    EXPECT_TRUE(IsCollapsedWeChatRow(L"折叠的群聊")) << "collapsed group chats";
    EXPECT_TRUE(IsCollapsedWeChatRow(L"折叠置顶聊天")) << "collapsed pinned chats";
    EXPECT_TRUE(IsCollapsedWeChatRow(L"折叠的聊天")) << "collapsed chats";
    EXPECT_TRUE(IsCollapsedWeChatRow(L"Collapsed Chats")) << "English collapsed chats";
    EXPECT_TRUE(IsCollapsedWeChatRow(L"Folded Group Chats")) << "English folded group chats";
    EXPECT_FALSE(IsCollapsedWeChatRow(L"产品讨论群")) << "normal group is not collapsed";
    EXPECT_TRUE(IsOfficialWeChatRow(L"公众号") && IsOfficialWeChatRow(L" 服务号 ") && IsOfficialWeChatRow(L"Official Accounts")) << "official accounts' rows";
    EXPECT_TRUE(!IsOfficialWeChatRow(L"公众号运营群") && !IsOfficialWeChatRow(L"Alice")) << "a chat is not the official accounts' row";
    EXPECT_TRUE(ParseWeChatRow(L"订阅号消息\n[3条] 某号: 今日推送\n17:06").official) << "an official accounts' row parses as such";

    const WeChatRow plain = ParseWeChatRow(L"Alice\n你好吗\n17:06");
    EXPECT_TRUE(plain.chat == L"Alice" && plain.summary == L"你好吗" && plain.unread == 0 && !plain.muted && !plain.collapsed) << "plain text row";

    const WeChatRow sticker = ParseWeChatRow(L"Alice\n[1条] [动画表情]\n17:06");
    EXPECT_TRUE(sticker.unread == 1 && sticker.summary == L"[动画表情]" && !sticker.muted) << "inline sticker after unread tag";

    const WeChatRow splitLink = ParseWeChatRow(L"Bob\n[2条]\n[链接] 标题\n3:45 PM");
    EXPECT_TRUE(splitLink.unread == 2 && splitLink.summary == L"[链接] 标题") << "split unread line and link summary";

    const WeChatRow mention = ParseWeChatRow(L"工作群\n[有人@我]\n[1条] 请看下文档\n5分钟前");
    EXPECT_TRUE(mention.unread == 1 && mention.summary == L"请看下文档") << "mention badge before unread tag";

    const WeChatRow pinnedFile = ParseWeChatRow(L"工作群\n已置顶\n[2条] [文件] report.pdf\n昨天");
    EXPECT_TRUE(pinnedFile.unread == 2 && pinnedFile.summary == L"[文件] report.pdf") << "pinned badge before unread file tag";

    const WeChatRow enUnread = ParseWeChatRow(L"Team\n[3 unread] Standup at 4\nYesterday");
    EXPECT_TRUE(enUnread.unread == 3 && enUnread.summary == L"Standup at 4") << "English unread tag";

    const WeChatRow enMessages = ParseWeChatRow(L"Team\n[2 messages]\n[图片]\n10:20 AM");
    EXPECT_TRUE(enMessages.unread == 2 && enMessages.summary == L"[图片]") << "English messages tag with image";

    const WeChatRow saturated = ParseWeChatRow(L"大群\n[99+条] 收到\n刚刚");
    EXPECT_TRUE(saturated.unread == 99 && saturated.summary == L"收到") << "99+ saturated unread count";

    const WeChatRow muted = ParseWeChatRow(L"通知群\n[5条] 周报提醒\n消息免打扰\n10:00");
    EXPECT_TRUE(muted.unread == 5 && muted.muted && !muted.collapsed && muted.summary == L"周报提醒") << "muted row";

    const WeChatRow collapsed = ParseWeChatRow(L"折叠的群聊\n[4条] 群A: 收到\n2小时前");
    EXPECT_TRUE(collapsed.collapsed && collapsed.muted && collapsed.unread == 4 && collapsed.summary == L"群A: 收到") << "collapsed row is muted";

    const WeChatRow collapsedPinned = ParseWeChatRow(L"折叠置顶聊天\n[1条] 群B: 测试\n2025年10月27日");
    EXPECT_TRUE(collapsedPinned.collapsed && collapsedPinned.muted && collapsedPinned.unread == 1) << "collapsed pinned row is muted";

    const WeChatRow fallbackUsed = ParseWeChatRow(L"Alice\n[1条]\n10:00", L"[语音]");
    EXPECT_TRUE(fallbackUsed.unread == 1 && fallbackUsed.summary == L"[语音]") << "fallback text fills missing summary";

    const WeChatRow fallbackIgnored = ParseWeChatRow(L"Alice\n[1条]\n10:00", L"Alice");
    EXPECT_TRUE(fallbackIgnored.unread == 1 && fallbackIgnored.summary.empty()) << "fallback matching chat name is ignored";

    const WeChatRow fallbackTimeIgnored = ParseWeChatRow(L"Alice\n[1条]\n10:00", L"10:00");
    EXPECT_TRUE(fallbackTimeIgnored.unread == 1 && fallbackTimeIgnored.summary.empty()) << "fallback matching time is ignored";

    const WeChatRow numericSummary = ParseWeChatRow(L"Alice\n[1条] 666\n17:06");
    EXPECT_TRUE(numericSummary.unread == 1 && numericSummary.summary == L"666") << "pure numeric summary is not dropped as time";

    EXPECT_TRUE(ParseWeChatRow(L"通知群\n[2条] hi\n10:00 消息免打扰").muted) << "substring mute on line";
    EXPECT_TRUE(ParseWeChatRow(L"通知群\n已置顶 免打扰\n[2条] hi").muted) << "short mute variant";
    EXPECT_TRUE(ParseWeChatRow(L"通知群\n訊息免打擾\n[2条] hi").muted) << "traditional mute variant";
    EXPECT_TRUE(ParseWeChatRow(L"通知群\n免打擾\n[2条] hi").muted) << "traditional short mute variant";
    EXPECT_TRUE(ParseWeChatRow(L"Team\n[1 unread] hi\nMute Notifications").muted) << "English Mute Notifications";
    EXPECT_TRUE(ParseWeChatRow(L"Team\nnotifications muted\n10:00").muted) << "English Notifications Muted case-insensitive";
    EXPECT_TRUE(ParseWeChatRow(L"Team\nMuted\n10:00").muted) << "English Muted line";
    EXPECT_FALSE(ParseWeChatRow(L"免打扰群\n[1条] hi\n10:00").muted) << "a chat named with the mark is not muted";
    const WeChatRow saysMute = ParseWeChatRow(L"Alice\n[1条] 我把群设成免打扰了\n10:00");
    EXPECT_TRUE(!saysMute.muted && saysMute.summary == L"我把群设成免打扰了") << "a summary mentioning the mark is not muted";
    EXPECT_FALSE(ParseWeChatRow(L"Team\n[1 unread] I muted the call\n10:00").muted) << "an English summary mentioning muted is not muted";

    const WeChatRow mutedFallback = ParseWeChatRow(L"通知群\n[1条] 周报\n10:00", L"消息免打扰");
    EXPECT_TRUE(mutedFallback.muted && mutedFallback.summary == L"周报") << "fallback mute applies even when summary is present";
    EXPECT_TRUE(ParseWeChatRow(L"Team\n[1 unread] hi\n10:00", L"Notifications Muted").muted) << "fallback English mute";

    const WeChatRow mutedStatus = ParseWeChatRow(L"通知群\n[1条] 周报\n10:00", L"", L"免打扰");
    EXPECT_TRUE(mutedStatus.muted && mutedStatus.summary == L"周报") << "itemStatus mute applies";
    EXPECT_TRUE(ParseWeChatRow(L"Team\n[1 unread] hi\n10:00", L"", L"muted").muted) << "itemStatus English mute";

    EXPECT_TRUE(MatchesWeChatCellName(L"Alice\n[1条] hi\n10:00", L"Alice")) << "cell match exact";
    EXPECT_TRUE(MatchesWeChatCellName(L"Alice\n已置顶\n[2条] hello\n消息免打扰\n10:00", L"Alice")) << "cell match with badges";
    EXPECT_FALSE(MatchesWeChatCellName(L"Alice Smith\n[1条] hi\n10:00", L"Alice")) << "cell match is not substring";
    EXPECT_FALSE(MatchesWeChatCellName(L"Alice\n[1条] hi\n10:00", L"")) << "cell match rejects empty chat";
    EXPECT_FALSE(MatchesWeChatCellName(L"", L"Alice")) << "cell match rejects empty cell name";
}

TEST(MessengersTest, WeChatDiff)
{
    std::map<std::wstring, WeChatChatState> s{{L"off", {2, L"old"}}, {L"big", {99, L"m1"}}};
    EXPECT_TRUE(DiffWeChatRows({{L"a", {L"A", L"hi", 0}}}, false, false, s).empty() && s[L"off"].unread == 2) << "keep";
    EXPECT_TRUE(DiffWeChatRows({{L"off", {L"Off", L"old", 2}}}, true, false, s).empty()) << "no re-fire";
    auto c = DiffWeChatRows({{L"off", {L"Off", L"old", 0}}}, false, false, s);
    ASSERT_EQ(c.size(), 1u) << "unread -> 0 clears";
    EXPECT_TRUE(!c[0].unread && s[L"off"].unread == 0) << "unread -> 0 clears";
    EXPECT_TRUE(DiffWeChatRows({{L"big", {L"Big", L"m1", 99}}}, true, false, s).empty()) << "99+ same";
    auto sat = DiffWeChatRows({{L"big", {L"Big", L"m2", 99}}}, true, false, s);
    ASSERT_EQ(sat.size(), 1u) << "99+ new summary";
    EXPECT_TRUE(sat[0].unread && sat[0].body == L"m2") << "99+ new summary";

    std::vector<std::pair<std::wstring, WeChatRow>> rows{
        {L"a", {L"Alice", L"hi", 3, false, false, false}},
        {L"m", {L"Muted", L"hi", 5, true, false, false}},
        {L"c", {L"Collapsed", L"hi", 4, false, true, false}},
        {L"o", {L"公众号", L"news", 2, false, false, true}},
    };
    EXPECT_EQ(SumWeChatUnread(rows, false), 5) << "sum excludes muted and collapsed";
    EXPECT_EQ(SumWeChatUnread(rows, true), 3) << "sum excludes official when blocked";
    EXPECT_EQ(SumWeChatUnread({}, true), 0) << "empty rows sum to 0";

    // Unmuting a previously muted chat alerts again (no sticky lastMuted).
    std::map<std::wstring, WeChatChatState> muteStates;
    EXPECT_TRUE(DiffWeChatRows({{L"g", {L"Group", L"m1", 1, true}}}, true, false, muteStates).empty()) << "muted chat suppressed";
    auto unmuted = DiffWeChatRows({{L"g", {L"Group", L"m2", 2, false}}}, true, false, muteStates);
    ASSERT_EQ(unmuted.size(), 1u) << "unmuted chat alerts again";
    EXPECT_TRUE(unmuted[0].unread && unmuted[0].title == L"Group") << "unmuted chat alerts again";

    // #190: open-chat (unread == 0) summary change alerts once; unchanged/unseen/muted/collapsed/blocked ignored;
    // oldUnread > 0 -> 0 stays withdrawal; baseline == false syncs silently.
    std::map<std::wstring, WeChatChatState> openStates{
        {L"open", {0, L"msg1"}}, {L"muted0", {0, L"m1"}}, {L"collapsed0", {0, L"c1"}}, {L"official0", {0, L"o1"}}, {L"wasunread", {2, L"old"}},
    };
    EXPECT_TRUE(DiffWeChatRows({{L"open", {L"OpenChat", L"msg1", 0}}}, true, false, openStates).empty()) << "#190: unchanged unread==0 summary is ignored";
    EXPECT_TRUE(DiffWeChatRows({{L"unseen0", {L"Unseen", L"hi", 0}}}, true, false, openStates).empty())
        << "#190: unseen unread==0 chat does not alert on first appearance";
    EXPECT_TRUE(DiffWeChatRows({{L"muted0", {L"Muted0", L"m2", 0, true}}}, true, false, openStates).empty())
        << "#190: muted unread==0 summary change is ignored";
    EXPECT_TRUE(DiffWeChatRows({{L"collapsed0", {L"Collapsed0", L"c2", 0, false, true}}}, true, false, openStates).empty())
        << "#190: collapsed unread==0 summary change is ignored";
    EXPECT_TRUE(DiffWeChatRows({{L"official0", {L"Official0", L"o2", 0, false, false, true}}}, true, true, openStates).empty())
        << "#190: blocked official unread==0 summary change is ignored";

    const auto openAlert = DiffWeChatRows({{L"open", {L"OpenChat", L"msg2", 0}}}, true, false, openStates);
    ASSERT_EQ(openAlert.size(), 1u) << "#190: open-chat unread==0 summary change alerts once";
    EXPECT_TRUE(openAlert[0].unread && openAlert[0].title == L"OpenChat" && openAlert[0].body == L"msg2")
        << "#190: open-chat unread==0 summary change alerts once";
    EXPECT_TRUE(DiffWeChatRows({{L"open", {L"OpenChat", L"msg2", 0}}}, true, false, openStates).empty())
        << "#190: open-chat unread==0 summary change does not repeat";

    const auto withdrawn = DiffWeChatRows({{L"wasunread", {L"WasUnread", L"new summary", 0}}}, true, false, openStates);
    ASSERT_EQ(withdrawn.size(), 1u) << "#190: oldUnread > 0 -> 0 stays withdrawal even when summary changes";
    EXPECT_FALSE(withdrawn[0].unread) << "#190: oldUnread > 0 -> 0 stays withdrawal even when summary changes";

    // baseline == false (e.g. ForegroundShown -> None silent sync) updates summary without posting a card.
    EXPECT_TRUE(DiffWeChatRows({{L"open", {L"OpenChat", L"sent in foreground", 0}}}, false, false, openStates).empty())
        << "#190: baseline==false suppresses open-chat unread==0 summary alert";
    EXPECT_TRUE(openStates[L"open"].summary == L"sent in foreground" &&
                DiffWeChatRows({{L"open", {L"OpenChat", L"sent in foreground", 0}}}, true, false, openStates).empty())
        << "#190: baseline==false silently syncs summary so next baseline==true poll stays quiet";

    // ForegroundShown -> None sync frame (allowOpenSummary = false) suppresses openSummaryRose
    // while still alerting when real unread messages arrive immediately after leaving WeChat.
    std::map<std::wstring, WeChatChatState> switchStates{{L"open", {0, L"before"}}, {L"peer", {0, L"p0"}}};
    const auto switchEv =
        DiffWeChatRows({{L"open", {L"OpenChat", L"typed in front", 0}}, {L"peer", {L"Peer", L"new msg", 1}}}, true, false, switchStates, false);
    ASSERT_EQ(switchEv.size(), 1u) << "#190: ForegroundShown -> None sync silences open-chat summary while delivering real unread 0 -> 1";
    EXPECT_TRUE(switchEv[0].unread && switchEv[0].title == L"Peer" && switchStates[L"open"].summary == L"typed in front")
        << "#190: ForegroundShown -> None sync silences open-chat summary while delivering real unread 0 -> 1";
}

TEST(MessengersTest, WeChatThrottle)
{
    // Initial foreground sample when nothing is held yet.
    {
        WeChatThrottleInput in{WeChatBusyState::ForegroundShown, false, 0, 5000, 1000, 0, false, false, 0};
        const auto out = EvaluateWeChatThrottle(in);
        EXPECT_TRUE(out.waitMs == 0 && out.nextSampledWhileBusy) << "initial foreground sample reads immediately";
    }
    // ForegroundShown with unread == 0 stays blocked when held rows already exist.
    {
        WeChatThrottleInput in{WeChatBusyState::ForegroundShown, true, 0, 5000, 1000, 0, true, false, 0};
        const auto out = EvaluateWeChatThrottle(in);
        EXPECT_EQ(out.waitMs, 1000u) << "foreground with zero unread does not poll UIA";
    }
    // ForegroundShown with unread > 0 debounces at 2s so reading inside WeChat clears Atrium's badge.
    {
        WeChatThrottleInput soon{WeChatBusyState::ForegroundShown, true, 3, 2500, 1000, 0, true, false, 0};
        const auto waitSoon = EvaluateWeChatThrottle(soon);
        EXPECT_EQ(waitSoon.waitMs, 500u) << "foreground unread read debounces until 2s";

        WeChatThrottleInput due{WeChatBusyState::ForegroundShown, true, 3, 3000, 1000, 0, true, false, 0};
        const auto allowDue = EvaluateWeChatThrottle(due);
        EXPECT_EQ(allowDue.waitMs, 0u) << "foreground unread read proceeds after 2s";
    }
    // Modal dialogs stay blocked even when unread > 0.
    {
        WeChatThrottleInput dlg{WeChatBusyState::Dialog, true, 3, 5000, 1000, 0, true, false, 0};
        const auto out = EvaluateWeChatThrottle(dlg);
        EXPECT_EQ(out.waitMs, 1000u) << "dialog state never polls UIA";
    }
    // Cool-down break transitions and throttle bypass.
    {
        EXPECT_TRUE(ShouldBreakWeChatCooldown(WeChatBusyState::None, WeChatBusyState::ForegroundShown)) << "None -> ForegroundShown breaks";
        EXPECT_TRUE(ShouldBreakWeChatCooldown(WeChatBusyState::ForegroundShown, WeChatBusyState::None)) << "ForegroundShown -> None breaks";
        EXPECT_TRUE(ShouldBreakWeChatCooldown(WeChatBusyState::Foreground, WeChatBusyState::None)) << "Foreground -> None breaks";
        EXPECT_FALSE(ShouldBreakWeChatCooldown(WeChatBusyState::None, WeChatBusyState::Foreground)) << "None -> Foreground does not break";
        EXPECT_FALSE(ShouldBreakWeChatCooldown(WeChatBusyState::ForegroundShown, WeChatBusyState::ForegroundShown)) << "same state does not break";
        EXPECT_FALSE(ShouldBreakWeChatCooldown(WeChatBusyState::Dialog, WeChatBusyState::None)) << "Dialog -> None does not break";

        WeChatThrottleInput enter{WeChatBusyState::ForegroundShown, true, 3, 1500, 1000, 0, true, false, 0, true};
        const auto enterOut = EvaluateWeChatThrottle(enter);
        EXPECT_TRUE(enterOut.waitMs == 0 && enterOut.nextSampledWhileBusy) << "breakCooldown bypasses 2s wait on ForegroundShown";

        WeChatThrottleInput leave{WeChatBusyState::None, true, 3, 1500, 1000, 1700, true, false, 0, true};
        const auto leaveOut = EvaluateWeChatThrottle(leave);
        EXPECT_EQ(leaveOut.waitMs, 0u) << "breakCooldown bypasses busyUntilTick and 1s gap on None";

        // #190: ForegroundShown with unread==0 keeps 1000 ms wait and 0 polls even on breakCooldown.
        WeChatThrottleInput fgZeroBreak{WeChatBusyState::ForegroundShown, true, 0, 1500, 1000, 0, true, false, 0, true};
        const auto fgZeroBreakOut = EvaluateWeChatThrottle(fgZeroBreak);
        EXPECT_EQ(fgZeroBreakOut.waitMs, 1000u) << "#190: ForegroundShown with unread==0 keeps 1000 ms wait and zero UIA polls on breakCooldown";

        // #190: None 300 ms cooldown wait delays polling until cooldown expires.
        WeChatThrottleInput noneCooldown{WeChatBusyState::None, true, 0, 1100, 1000, 1300, false, false, 0, false};
        const auto noneCooldownOut = EvaluateWeChatThrottle(noneCooldown);
        EXPECT_EQ(noneCooldownOut.waitMs, 200u) << "#190: None 300 ms cooldown delays until expiry";
    }
}

TEST(MessengersTest, TraeCnNoticeReusesProjectWindow)
{
    const auto id = FoldCase(L"ByteDance.TraeCN");
    const bool match = NoticeMatchesExecutable(id, LR"(C:\Apps\Trae CN\Trae CN.exe)");
    ASSERT_TRUE(match);
    EXPECT_EQ(ChooseNoticeAppRoute({.hasAppWindow = match}, id), NoticeAppRoute::ShowAppWindow);
    EXPECT_EQ(ChooseNoticeAppRoute({.hasTrayIcon = true, .trayFlashing = true, .hasAppWindow = match}, id), NoticeAppRoute::ShowAppWindow);
    EXPECT_EQ(ChooseNoticeAppRoute({.hasMatchingTitleWindow = true, .hasAppWindow = match}, id), NoticeAppRoute::ActivateTitleWindow);
    EXPECT_EQ(ChooseNoticeAppRoute({.hasTrayIcon = true}, id), NoticeAppRoute::ClickTrayIcon);
    EXPECT_EQ(ChooseNoticeAppRoute({}, id), NoticeAppRoute::ShellOpen);
    EXPECT_FALSE(NoticeMatchesExecutable(id, L"Trae.exe"));
    EXPECT_FALSE(NoticeMatchesExecutable(L"other.traecn", L"Trae CN.exe"));
    EXPECT_TRUE(NoticeMatchesExecutable(L"hyperdown", L"Hyperdown.exe"));
    EXPECT_TRUE(NoticeMatchesExecutable(L"msedge.userdata.profile1", LR"(C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe)"));
    EXPECT_TRUE(
        NoticeMatchesExecutable(L"microsoft.microsoftedge.stable_8wekyb3d8bbwe!app", LR"(C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe)"));
    EXPECT_FALSE(NoticeMatchesExecutable(L"msedge._crx_abcdefgh", LR"(C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe)"));
    EXPECT_TRUE(NoticeMatchesExecutable(L"chrome.userdata.default", LR"(C:\Program Files\Google\Chrome\Application\chrome.exe)"));
    EXPECT_FALSE(NoticeMatchesExecutable(L"chrome._crx_abcdefgh", LR"(C:\Program Files\Google\Chrome\Application\chrome.exe)"));
}

TEST(MessengersTest, NoticeRouting)
{
    EXPECT_TRUE(ChooseNoticeAppRoute({true, true, true, true, true, true}) == NoticeAppRoute::ActivateTitleWindow &&
                ChooseNoticeAppRoute({false, true, true, true, true, true}) == NoticeAppRoute::WeChatOpenChat &&
                ChooseNoticeAppRoute({false, false, true, true, true, false}) == NoticeAppRoute::ClickTrayIcon &&
                ChooseNoticeAppRoute({false, false, true, false, false, false}) == NoticeAppRoute::ClickTrayIcon &&
                ChooseNoticeAppRoute({false, false, true, false, true, false}) == NoticeAppRoute::ShowAppWindow &&
                ChooseNoticeAppRoute({false, false, false, false, true, true}) == NoticeAppRoute::ShowAppWindow &&
                ChooseNoticeAppRoute({false, false, false, false, false, true}) == NoticeAppRoute::ActivateAumid &&
                ChooseNoticeAppRoute({}) == NoticeAppRoute::ShellOpen &&
                ChooseNoticeAppRoute({true, false, true, false, true, true, true}) == NoticeAppRoute::OpenSystemNotificationCenter)
        << "notice app routing";
    EXPECT_TRUE(ShouldOpenSystemNotificationCenter(L"windows", L"Microsoft.ScreenSketch_8wekyb3d8bbwe!App") &&
                ShouldOpenSystemNotificationCenter(L"windows", L"MicrosoftWindows.Client.CBS_cw5n1h2txyewy!ScreenClippingHost") &&
                !ShouldOpenSystemNotificationCenter(L"wechat", L"Microsoft.ScreenSketch_8wekyb3d8bbwe!App") &&
                !ShouldOpenSystemNotificationCenter(L"windows", L"Microsoft.WindowsStore_8wekyb3d8bbwe!App"))
        << "#179: snipping tool Windows toasts route to Windows notification center";
}

TEST(MessengersTest, ToastDiff)
{
    const std::map<uint32_t, SeenToast> seen{{1, {10, true, L"QQ", L"QQ"}}, {2, {20, false, L"Mail", L"mail"}}, {3, {30, true, L"WeCom", L"wxwork.exe"}}};
    const std::map<uint32_t, SeenToast> now{{3, {30, true, L"WeCom", L"wxwork.exe"}}};
    auto never = [](const SeenToast&) { return false; };
    const auto normal = DiffGoneToasts(seen, now, false, false, never);
    const auto front = DiffGoneToasts(seen, now, false, true, [](const SeenToast& t) { return t.appId == L"QQ"; });
    EXPECT_TRUE(DiffGoneToasts(seen, now, true, false, never).empty()) << "toast diff";
    EXPECT_TRUE(DiffGoneToasts({}, now, false, false, never).empty()) << "toast diff";
    ASSERT_EQ(normal.size(), 1u) << "toast diff";
    EXPECT_TRUE(normal[0].source == L"windows" && normal[0].externalId == 1 && !normal[0].unread) << "toast diff";
    EXPECT_TRUE(DiffGoneToasts(seen, now, false, true, never).empty()) << "toast diff";
    ASSERT_EQ(front.size(), 1u) << "toast diff";
    EXPECT_TRUE(front[0].externalId == 1 && !front[0].unread) << "toast diff";
}

TEST(MessengersTest, MsixNoticeMatching)
{
    EXPECT_EQ(ExtractPackageFamilyName(L"30904jthinking.EffishMail_vnfbjjvc1q4p6!App"), L"30904jthinking.effishmail_vnfbjjvc1q4p6")
        << "#160: ExtractPackageFamilyName extracts lowercase family from AUMID";
    EXPECT_EQ(ExtractPackageFamilyName(L"C:\\Program Files\\WindowsApps\\30904JThinking.EffishMail_0.2.6.0_x64__vnfbjjvc1q4p6\\EffishMail.exe"),
              L"30904jthinking.effishmail_vnfbjjvc1q4p6")
        << "#160: ExtractPackageFamilyName extracts lowercase family from WindowsApps exe";
    EXPECT_EQ(ExtractPackageFamilyName(L"D:\\Apps\\WindowsApps\\Foo.Bar_1.2.3_x64_res_pub\\app.exe"), L"foo.bar_pub")
        << "#160: ExtractPackageFamilyName skips version/arch/resource segments";
    EXPECT_TRUE(ExtractPackageFamilyName(L"NoUnderscore!App").empty() && ExtractPackageFamilyName(L"C:\\Program Files\\Vendor\\App.exe").empty())
        << "#160: ExtractPackageFamilyName rejects non-MSIX strings";

    Notice effish;
    effish.source = L"windows";
    effish.app = L"邮件鱼";
    effish.appId = L"30904jthinking.EffishMail_vnfbjjvc1q4p6!App";
    effish.action = L"app:30904jthinking.EffishMail_vnfbjjvc1q4p6!App";

    TrayIcon effishIcon;
    effishIcon.exe = L"c:\\program files\\windowsapps\\30904jthinking.effishmail_0.2.6.0_x64__vnfbjjvc1q4p6\\effishmail.exe";
    effishIcon.tip = L"";
    EXPECT_TRUE(TrayIconMatchesNotice(effishIcon, effish)) << "#160: localized EffishMail notice matches WindowsApps tray icon via package family";

    TrayIcon otherPublisherIcon;
    otherPublisherIcon.exe = L"c:\\program files\\windowsapps\\other.effishmail_0.2.6.0_x64__aaaaaaaaaaaaa\\effishmail.exe";
    EXPECT_FALSE(TrayIconMatchesNotice(otherPublisherIcon, effish)) << "#160: different MSIX package family does not match";

    Notice hostNotice;
    hostNotice.trayHostKey = L"host-1";
    TrayIcon hostIcon;
    hostIcon.hostKey = L"host-1";
    EXPECT_TRUE(TrayIconMatchesNotice(hostIcon, hostNotice)) << "#160: trayHostKey still matches hosted icon";
}

TEST(MessengersTest, WpnWatcherHelpers)
{
    EXPECT_EQ(kWpnSelfEchoMs, 2000u) << "#397: self-echo guard is 2000 ms";
    EXPECT_TRUE(IsWpnDatabaseFile(L"wpndatabase.db") && IsWpnDatabaseFile(L"WPNDATABASE.DB-WAL") && IsWpnDatabaseFile(L"sub\\wpndatabase.db-journal"))
        << "#246: IsWpnDatabaseFile recognizes WPN SQLite database files";
    EXPECT_TRUE(!IsWpnDatabaseFile(L"wpndatabase.db-shm") && !IsWpnDatabaseFile(L"wpndatabase.db.tmp") && !IsWpnDatabaseFile(L"other.db"))
        << "#246: IsWpnDatabaseFile ignores shm and unrelated files";

    EXPECT_TRUE(WpnFailureBackoffMs(0) == 0 && WpnFailureBackoffMs(1) == 1000 && WpnFailureBackoffMs(2) == 2000 && WpnFailureBackoffMs(7) == 60000 &&
                WpnFailureBackoffMs(50) == 60000)
        << "#295: a failed read waits a second, doubling up to a minute";
    EXPECT_TRUE(ShouldLogWpnFailure(1) && ShouldLogWpnFailure(3) && !ShouldLogWpnFailure(4) && ShouldLogWpnFailure(100)) << "#295: failures logged sparingly";

    EXPECT_EQ(NextWpnWaitMs(1000, true, true, 1200, 500, false), 200u) << "#246: pending debounced dir poll waits until due tick";
    EXPECT_EQ(NextWpnWaitMs(1500, true, true, 1200, 500, false), 0u) << "#246: overdue pending dir poll runs immediately";
    EXPECT_EQ(NextWpnWaitMs(10000, true, false, 0, 9000, false), kWpnIdleFallbackMs - 1000) << "#246: idle watch uses 5m fallback";
    EXPECT_EQ(NextWpnWaitMs(10000, true, false, 0, 9000, true), kWpnRecentFallbackMs - 1000) << "#246: active-toast watch uses 60s fallback";
    EXPECT_EQ(NextWpnWaitMs(10000, false, false, 0, 9000, false), kWpnNoWatchPollMs - 1000) << "#246: inactive watch uses 15s fallback";
}

TEST(MessengersTest, SecondToastDuringSelfEcho)
{
    const ULONGLONG first = 10000, until = first + kWpnSelfEchoMs;
    const auto due = WpnChangeDeadline(first + 1000, until, 0);
    EXPECT_EQ(due, until);
    EXPECT_EQ(NextWpnWaitMs(first + 1000, true, true, due, first, true), 1000u);
    EXPECT_EQ(WpnChangeDeadline(until - 10, until, due), due);
    EXPECT_EQ(WpnChangeDeadline(first + 3000, until, 0), first + 3000 + kWpnDebounceMs);
}

TEST(MessengersTest, WpnToastSignaturePrecheck)
{
    wchar_t tempDir[MAX_PATH] = {};
    ASSERT_GT(GetTempPathW(MAX_PATH, tempDir), 0u);
    const std::wstring dbPath = std::wstring(tempDir) + L"atrium_wpn_sig_" + std::to_wstring(GetCurrentProcessId()) + L".db";
    struct Cleanup {
        std::wstring path;
        explicit Cleanup(std::wstring p) : path(std::move(p)) {}
        Cleanup(const Cleanup&) = delete;
        Cleanup& operator=(const Cleanup&) = delete;
        Cleanup(Cleanup&&) = delete;
        Cleanup& operator=(Cleanup&&) = delete;
        ~Cleanup()
        {
            DeleteFileW(path.c_str());
            DeleteFileW((path + L"-wal").c_str());
            DeleteFileW((path + L"-shm").c_str());
        }
    } cleanup{dbPath};
    DeleteFileW(dbPath.c_str());

    EXPECT_FALSE(ReadWpnToastSignature(L"").has_value());
    EXPECT_FALSE(ReadWpnToastSignature(dbPath).has_value());

    auto execSql = [&](const char* sql) {
        const int needed = WideCharToMultiByte(CP_UTF8, 0, dbPath.data(), int(dbPath.size()), nullptr, 0, nullptr, nullptr);
        ASSERT_GT(needed, 0);
        std::string utf8(size_t(needed), '\0');
        ASSERT_GT(WideCharToMultiByte(CP_UTF8, 0, dbPath.data(), int(dbPath.size()), utf8.data(), needed, nullptr, nullptr), 0);
        sqlite3* db = nullptr;
        ASSERT_EQ(sqlite3_open(utf8.c_str(), &db), SQLITE_OK);
        char* err = nullptr;
        const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
        if (err) {
            ADD_FAILURE() << err;
            sqlite3_free(err);
        }
        EXPECT_EQ(rc, SQLITE_OK);
        sqlite3_close(db);
    };

    execSql(
        "CREATE TABLE NotificationHandler (RecordId INTEGER PRIMARY KEY, PrimaryId TEXT);"
        "CREATE TABLE Notification ([Order] INTEGER PRIMARY KEY, Id INTEGER, HandlerId INTEGER, Type TEXT, Payload BLOB, ArrivalTime INT64, DataVersion INT64);"
        "INSERT INTO NotificationHandler VALUES (1, 'app.a');"
        "INSERT INTO Notification VALUES (1, 101, 1, 'toast', X'3C746F6173742F3E', 1000, 1);");

    const auto sig1 = ReadWpnToastSignature(dbPath);
    if (!sig1.has_value()) {
        ADD_FAILURE() << "expected initial toast signature";
        return;
    }
    EXPECT_EQ(sig1->count, 1);

    // Rewriting NotificationHandler and non-toast rows must not alter the toast signature (#397).
    execSql("DELETE FROM NotificationHandler;"
            "INSERT INTO NotificationHandler VALUES (1, 'app.a'), (2, 'app.b');"
            "INSERT INTO Notification VALUES (2, 102, 2, 'badge', X'3C62616467652F3E', 1001, 1);"
            "INSERT INTO Notification VALUES (3, 103, 2, 'tile', X'3C74696C652F3E', 1002, 1);");
    const auto sigAfterHandlerRewrite = ReadWpnToastSignature(dbPath);
    if (!sigAfterHandlerRewrite.has_value()) {
        ADD_FAILURE() << "expected signature after handler rewrite";
        return;
    }
    EXPECT_EQ(*sigAfterHandlerRewrite, *sig1);

    // Adding a toast row changes the signature.
    execSql("INSERT INTO Notification VALUES (4, 104, 1, 'toast', X'3C746F617374322F3E', 1003, 1);");
    const auto sig2 = ReadWpnToastSignature(dbPath);
    if (!sig2.has_value()) {
        ADD_FAILURE() << "expected signature after toast insert";
        return;
    }
    EXPECT_EQ(sig2->count, 2);
    EXPECT_NE(*sig2, *sig1);

    // Updating a toast payload in place changes the signature even with the same count and Id.
    execSql("UPDATE Notification SET Payload = X'3C746F6173743275702F3E', DataVersion = 2 WHERE Id = 104;");
    const auto sig3 = ReadWpnToastSignature(dbPath);
    if (!sig3.has_value()) {
        ADD_FAILURE() << "expected signature after toast update";
        return;
    }
    EXPECT_EQ(sig3->count, 2);
    EXPECT_NE(*sig3, *sig2);

    // Deleting a toast row changes the signature.
    execSql("DELETE FROM Notification WHERE Id = 104;");
    const auto sig4 = ReadWpnToastSignature(dbPath);
    if (!sig4.has_value()) {
        ADD_FAILURE() << "expected signature after toast delete";
        return;
    }
    EXPECT_EQ(*sig4, *sig1);
}

TEST(MessengersTest, WpnShmStampDetectsWalCommits)
{
    wchar_t tempDir[MAX_PATH] = {};
    ASSERT_GT(GetTempPathW(MAX_PATH, tempDir), 0u);
    const std::wstring dbPath = std::wstring(tempDir) + L"atrium_wpn_shm_" + std::to_wstring(GetCurrentProcessId()) + L".db";
    const std::wstring shmPath = dbPath + L"-shm";
    struct Cleanup {
        std::wstring path;
        explicit Cleanup(std::wstring p) : path(std::move(p)) {}
        Cleanup(const Cleanup&) = delete;
        Cleanup& operator=(const Cleanup&) = delete;
        Cleanup(Cleanup&&) = delete;
        Cleanup& operator=(Cleanup&&) = delete;
        ~Cleanup()
        {
            DeleteFileW(path.c_str());
            DeleteFileW((path + L"-wal").c_str());
            DeleteFileW((path + L"-shm").c_str());
        }
    } cleanup{dbPath};
    DeleteFileW(dbPath.c_str());
    DeleteFileW((dbPath + L"-wal").c_str());
    DeleteFileW(shmPath.c_str());

    EXPECT_FALSE(ReadWpnShmStamp(L"").has_value());
    EXPECT_FALSE(ReadWpnShmStamp(shmPath).has_value());

    const int needed = WideCharToMultiByte(CP_UTF8, 0, dbPath.data(), int(dbPath.size()), nullptr, 0, nullptr, nullptr);
    ASSERT_GT(needed, 0);
    std::string utf8(size_t(needed), '\0');
    ASSERT_GT(WideCharToMultiByte(CP_UTF8, 0, dbPath.data(), int(dbPath.size()), utf8.data(), needed, nullptr, nullptr), 0);

    // Keep one SQLite connection open in WAL mode (like WpnUserService) so -shm persists across commits.
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(utf8.c_str(), &db), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(db, "PRAGMA journal_mode=WAL; CREATE TABLE T (Id INTEGER PRIMARY KEY, V TEXT);", nullptr, nullptr, nullptr), SQLITE_OK);

    const auto stamp1 = ReadWpnShmStamp(shmPath);
    ASSERT_TRUE(stamp1.has_value());
    EXPECT_EQ(ReadWpnShmStamp(shmPath), stamp1);

    ASSERT_EQ(sqlite3_exec(db, "INSERT INTO T VALUES (1, 'toast-1');", nullptr, nullptr, nullptr), SQLITE_OK);
    const auto stamp2 = ReadWpnShmStamp(shmPath);
    ASSERT_TRUE(stamp2.has_value());
    EXPECT_NE(*stamp2, *stamp1);
    sqlite3_close(db);

    // A torn WAL-index header (copy 1 != copy 2) must be ignored rather than treated as a valid stamp.
    const std::wstring tornPath = dbPath + L"-torn";
    HANDLE hf = CreateFileW(tornPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(hf, INVALID_HANDLE_VALUE);
    std::array<uint8_t, 96> torn{};
    torn[0] = 1;
    torn[48] = 2;
    DWORD written = 0;
    WriteFile(hf, torn.data(), DWORD(torn.size()), &written, nullptr);
    CloseHandle(hf);
    EXPECT_FALSE(ReadWpnShmStamp(tornPath).has_value());
    DeleteFileW(tornPath.c_str());
}

TEST(MessengersTest, NoticeSourceGate)
{
    const NoticeSourceSettings dingOnly{.notifyDingTalk = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"dingtalk", Messenger::DingTalk, dingOnly)) << "DingTalk only: flash card enabled";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::DingTalk, dingOnly)) << "DingTalk only: Windows toast requires notifyListener";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::QQ, dingOnly)) << "DingTalk only: QQ toast disabled";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::None, dingOnly)) << "DingTalk only: generic Windows toast disabled";

    const NoticeSourceSettings dingAndQq{.notifyQQ = true, .notifyDingTalk = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"dingtalk", Messenger::DingTalk, dingAndQq)) << "DingTalk + QQ: DingTalk flash card enabled";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::DingTalk, dingAndQq)) << "DingTalk + QQ: QQ never enables DingTalk Windows toasts";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::WeCom, dingAndQq)) << "DingTalk + QQ: QQ never enables WeCom Windows toasts";
    EXPECT_TRUE(NoticeSourceEnabled(L"windows", Messenger::QQ, dingAndQq)) << "DingTalk + QQ: QQ Windows toast enabled";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::None, dingAndQq)) << "DingTalk + QQ: generic Windows toast disabled";

    const NoticeSourceSettings dingAndListener{.notifyListener = true, .notifyDingTalk = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"dingtalk", Messenger::DingTalk, dingAndListener)) << "DingTalk + notifyListener: DingTalk flash card enabled";
    EXPECT_TRUE(NoticeSourceEnabled(L"windows", Messenger::DingTalk, dingAndListener)) << "DingTalk + notifyListener: DingTalk Windows toast enabled";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::WeCom, dingAndListener)) << "DingTalk + notifyListener: WeCom Windows toast requires notifyWeCom";
    EXPECT_FALSE(NoticeSourceEnabled(L"windows", Messenger::QQ, dingAndListener)) << "DingTalk + notifyListener: QQ Windows toast requires notifyQQ";
    EXPECT_TRUE(NoticeSourceEnabled(L"windows", Messenger::None, dingAndListener)) << "DingTalk + notifyListener: generic Other apps enabled";

    const NoticeSourceSettings qqOnly{.notifyQQ = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"windows", Messenger::QQ, qqOnly) && !NoticeSourceEnabled(L"windows", Messenger::WeChat, qqOnly) &&
                !NoticeSourceEnabled(L"windows", Messenger::Feishu, qqOnly) && !NoticeSourceEnabled(L"windows", Messenger::None, qqOnly))
        << "QQ only enables QQ Windows toasts";

    const NoticeSourceSettings wechatOnly{.notifyWeChat = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"wechat", Messenger::WeChat, wechatOnly) && !NoticeSourceEnabled(L"windows", Messenger::WeChat, wechatOnly))
        << "WeChat dedicated source follows notifyWeChat without Windows toast leak";

    const NoticeSourceSettings feishuOnly{.notifyFeishu = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"feishu", Messenger::Feishu, feishuOnly) && !NoticeSourceEnabled(L"windows", Messenger::Feishu, feishuOnly))
        << "Feishu dedicated source follows notifyFeishu without Windows toast leak";

    const NoticeSourceSettings listenerOnly{.notifyListener = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"windows", Messenger::None, listenerOnly) && !NoticeSourceEnabled(L"windows", Messenger::WeChat, listenerOnly) &&
                !NoticeSourceEnabled(L"windows", Messenger::Feishu, listenerOnly) && !NoticeSourceEnabled(L"windows", Messenger::QQ, listenerOnly))
        << "Other apps enables generic Windows toasts without bypassing per-messenger toggles";

    const NoticeSourceSettings barOff{.bar = false, .notifyListener = true, .notifyQQ = true};
    EXPECT_TRUE(NoticeSourceEnabled(L"atrium", Messenger::None, dingOnly) && !NoticeSourceEnabled(L"atrium", Messenger::None, barOff))
        << "atrium notices follow bar visibility";
}

TEST(MessengersTest, WeChatDbHelpers)
{
    EXPECT_EQ(ExtractPathFromWeChatConfig("\xEF\xBB\xBF"
                                          "D:\\Download App\\Tencent\r\n"),
              L"D:\\Download App\\Tencent")
        << "config path with spaces and BOM preserved";
    EXPECT_EQ(ExtractPathFromWeChatConfig(R"({"dataDir":"D:\\Custom Path\\xwechat"})"), L"D:\\Custom Path\\xwechat") << "JSON dataDir unescaped";
    EXPECT_EQ(ExtractPathFromWeChatConfig("D:\\\n"), L"D:\\") << "drive root keeps trailing backslash";
    EXPECT_TRUE(ExtractPathFromWeChatConfig("   \0\r\n").empty()) << "blank config yields empty";

    const std::string goodHex = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    const std::string saltHex = "fedcba9876543210fedcba9876543210";
    const auto cands96 = ExtractHexKeyCandidates("PRAGMA key = \"x'" + goodHex + saltHex + "'\";");
    ASSERT_EQ(cands96.size(), 1u) << "96-hex SQLCipher key+salt extracted";
    EXPECT_TRUE(cands96[0].hasExplicitSalt && cands96[0].key[0] == 0x00 && cands96[0].key[1] == 0x01 && cands96[0].explicitSalt[0] == 0xFE)
        << "96-hex SQLCipher key+salt extracted";
    EXPECT_TRUE(ExtractHexKeyCandidates("x'" + std::string(64, '0') + "'").empty()) << "all-zero key rejected";

    std::array<uint8_t, 32> key{};
    for (size_t i = 0; i < key.size(); ++i)
        key[i] = static_cast<uint8_t>((i * 17 + 5) & 0xFF);

    auto makeEncryptedPage = [&](size_t pgno, const std::vector<uint8_t>& plainPage, uint8_t saltByte, bool corruptHmac) {
        std::vector<uint8_t> out(kWeChatDbPageSize, 0);
        for (size_t i = 0; i < 16; ++i)
            out[pgno == 1 ? i : kWeChatDbPageSize - kWeChatDbReserveSize + i] = static_cast<uint8_t>(saltByte + i);
        for (size_t i = 0; i < 16; ++i)
            out[kWeChatDbPageSize - kWeChatDbReserveSize + i] = static_cast<uint8_t>(0xA0 + i);
        std::vector<uint8_t> iv(out.begin() + (kWeChatDbPageSize - kWeChatDbReserveSize), out.begin() + (kWeChatDbPageSize - kWeChatDbReserveSize + 16));

        BCRYPT_ALG_HANDLE aesAlg = nullptr;
        BCRYPT_KEY_HANDLE aesKey = nullptr;
        BCryptOpenAlgorithmProvider(&aesAlg, BCRYPT_AES_ALGORITHM, nullptr, 0);
        BCryptSetProperty(aesAlg, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)), sizeof(BCRYPT_CHAIN_MODE_CBC),
                          0);
        BCryptGenerateSymmetricKey(aesAlg, &aesKey, nullptr, 0, key.data(), 32, 0);
        const size_t start = pgno == 1 ? 16 : 0;
        const ULONG len = static_cast<ULONG>(kWeChatDbPageSize - kWeChatDbReserveSize - start);
        ULONG written = 0;
        BCryptEncrypt(aesKey, const_cast<PUCHAR>(plainPage.data() + start), len, nullptr, iv.data(), 16, out.data() + start, len, &written, 0);
        BCryptDestroyKey(aesKey);
        BCryptCloseAlgorithmProvider(aesAlg, 0);

        if (pgno == 1) {
            std::array<uint8_t, 16> macSalt{};
            for (size_t i = 0; i < 16; ++i)
                macSalt[i] = static_cast<uint8_t>(out[i] ^ 0x3A);
            std::array<uint8_t, 32> macKey{};
            BCRYPT_ALG_HANDLE hmacAlg = nullptr;
            BCRYPT_HASH_HANDLE hash = nullptr;
            BCryptOpenAlgorithmProvider(&hmacAlg, BCRYPT_SHA512_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG);
            BCryptDeriveKeyPBKDF2(hmacAlg, key.data(), 32, macSalt.data(), 16, 2, macKey.data(), 32, 0);
            BCryptCreateHash(hmacAlg, &hash, nullptr, 0, macKey.data(), 32, 0);
            const uint8_t pgLe[4] = {1, 0, 0, 0};
            BCryptHashData(hash, out.data() + 16, static_cast<ULONG>(kWeChatDbPageSize - kWeChatDbReserveSize), 0);
            BCryptHashData(hash, const_cast<PUCHAR>(pgLe), 4, 0);
            BCryptFinishHash(hash, out.data() + kWeChatDbPageSize - 64, 64, 0);
            BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(hmacAlg, 0);
            if (corruptHmac)
                out[kWeChatDbPageSize - 1] ^= 0xFF;
        }
        return out;
    };

    std::vector<uint8_t> plainPage1(kWeChatDbPageSize, 0);
    std::memcpy(plainPage1.data(), "SQLite format 3\0", 16);
    plainPage1[18] = 2;
    plainPage1[19] = 2;
    plainPage1[31] = 1;
    plainPage1[100] = 0x5A;
    const std::vector<uint8_t> encPage1 = makeEncryptedPage(1, plainPage1, 0x11, false);
    EXPECT_TRUE(VerifySqlCipher4Page1(key.data(), encPage1.data())) << "valid synthetic SQLCipher 4 page 1 verifies";
    std::vector<uint8_t> badPage1 = encPage1;
    badPage1[kWeChatDbPageSize - 1] ^= 0x01;
    EXPECT_FALSE(VerifySqlCipher4Page1(key.data(), badPage1.data())) << "tampered page 1 fails HMAC check";

    std::vector<uint8_t> decrypted;
    ASSERT_TRUE(DecryptSqlCipher4Buffer(encPage1, key.data(), false, decrypted) && decrypted.size() == kWeChatDbPageSize)
        << "SQLCipher 4 buffer decrypts cleanly";
    EXPECT_TRUE(std::memcmp(decrypted.data(), "SQLite format 3\0", 16) == 0 && decrypted[100] == 0x5A) << "SQLCipher 4 buffer decrypts cleanly";

    auto writeBe32 = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
        p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
        p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
        p[3] = static_cast<uint8_t>(v & 0xFF);
    };
    auto finalizeWalChecksums = [&](std::vector<uint8_t>& wal, size_t validFrames, uint32_t magic = 0x377F0682u) {
        writeBe32(wal.data(), magic);
        writeBe32(wal.data() + 4, 3007000u);
        writeBe32(wal.data() + 8, static_cast<uint32_t>(kWeChatDbPageSize));
        const bool bigEndian = (magic == 0x377F0683u);
        uint32_t s0 = 0, s1 = 0;
        UpdateWeChatWalChecksum(wal.data(), 24, bigEndian, s0, s1);
        writeBe32(wal.data() + 24, s0);
        writeBe32(wal.data() + 28, s1);
        constexpr size_t kStride = kWeChatWalFrameHeaderSize + kWeChatDbPageSize;
        for (size_t i = 0; i < validFrames; ++i) {
            uint8_t* fh = wal.data() + kWeChatWalHeaderSize + i * kStride;
            UpdateWeChatWalChecksum(fh, 8, bigEndian, s0, s1);
            UpdateWeChatWalChecksum(fh + kWeChatWalFrameHeaderSize, kWeChatDbPageSize, bigEndian, s0, s1);
            writeBe32(fh + 16, s0);
            writeBe32(fh + 20, s1);
        }
    };

    std::vector<uint8_t> plainPage2(kWeChatDbPageSize, 0);
    plainPage2[0] = 13;
    plainPage2[42] = 0x77;
    const std::vector<uint8_t> encPage2 = makeEncryptedPage(2, plainPage2, 0x22, false);
    std::vector<uint8_t> rawWal(kWeChatWalHeaderSize + 2 * (kWeChatWalFrameHeaderSize + kWeChatDbPageSize), 0);
    for (size_t i = 0; i < 8; ++i)
        rawWal[16 + i] = static_cast<uint8_t>(0x30 + i);
    rawWal[kWeChatWalHeaderSize + 3] = 2;
    rawWal[kWeChatWalHeaderSize + 7] = 2; // commit frame: nTruncate == 2
    std::memcpy(rawWal.data() + kWeChatWalHeaderSize + 8, rawWal.data() + 16, 8);
    std::memcpy(rawWal.data() + kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize, encPage2.data(), kWeChatDbPageSize);
    const size_t f1 = kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize + kWeChatDbPageSize;
    rawWal[f1 + 3] = 2;
    rawWal[f1 + 8] = 0xFF;
    finalizeWalChecksums(rawWal, 1);
    ASSERT_TRUE(MergeEncryptedWalInMemory(decrypted, rawWal, key.data(), false) && decrypted.size() == 2 * kWeChatDbPageSize)
        << "WAL merge applies valid salt frame, skips stale salt, grows pages, and normalizes header 1,1";
    EXPECT_TRUE(decrypted[kWeChatDbPageSize + 42] == 0x77 && decrypted[18] == 1 && decrypted[19] == 1 && decrypted[31] == 2)
        << "WAL merge applies valid salt frame, skips stale salt, grows pages, and normalizes header 1,1";

    // SQLite WAL commit-boundary enforcement on real WAL magic: uncommitted trailing frames are discarded.
    std::vector<uint8_t> txDb = plainPage1;
    std::vector<uint8_t> plainPage2Tx(kWeChatDbPageSize, 0);
    plainPage2Tx[0] = 13;
    plainPage2Tx[50] = 0x33;
    const std::vector<uint8_t> encTx2 = makeEncryptedPage(2, plainPage2Tx, 0x25, false);
    std::vector<uint8_t> plainPage3Uncommitted(kWeChatDbPageSize, 0);
    plainPage3Uncommitted[0] = 13;
    plainPage3Uncommitted[60] = 0x88;
    const std::vector<uint8_t> encTx3 = makeEncryptedPage(3, plainPage3Uncommitted, 0x26, false);
    std::vector<uint8_t> realWal(kWeChatWalHeaderSize + 2 * (kWeChatWalFrameHeaderSize + kWeChatDbPageSize), 0);
    for (size_t i = 0; i < 8; ++i)
        realWal[16 + i] = static_cast<uint8_t>(0x40 + i);
    realWal[kWeChatWalHeaderSize + 3] = 2;
    realWal[kWeChatWalHeaderSize + 7] = 2; // commit frame: nTruncate == 2
    std::memcpy(realWal.data() + kWeChatWalHeaderSize + 8, realWal.data() + 16, 8);
    std::memcpy(realWal.data() + kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize, encTx2.data(), kWeChatDbPageSize);
    const size_t t1 = kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize + kWeChatDbPageSize;
    realWal[t1 + 3] = 3; // nTruncate == 0 (uncommitted)
    std::memcpy(realWal.data() + t1 + 8, realWal.data() + 16, 8);
    std::memcpy(realWal.data() + t1 + kWeChatWalFrameHeaderSize, encTx3.data(), kWeChatDbPageSize);
    finalizeWalChecksums(realWal, 2);
    ASSERT_TRUE(MergeEncryptedWalInMemory(txDb, realWal, key.data(), false) && txDb.size() == 2 * kWeChatDbPageSize)
        << "real-magic WAL commits transaction frame and discards uncommitted tail frame";
    EXPECT_TRUE(txDb[kWeChatDbPageSize + 50] == 0x33 && txDb[31] == 2) << "committed page and nTruncate page count applied";

    // Torn WAL tail after a valid committed transaction preserves committed prefix and discards torn tail.
    {
        std::vector<uint8_t> tornTailWal = realWal;
        tornTailWal[t1 + 20] ^= 0xFF; // corrupt trailing frame checksum only
        std::vector<uint8_t> tornDb = plainPage1;
        ASSERT_TRUE(MergeEncryptedWalInMemory(tornDb, tornTailWal, key.data(), false) && tornDb.size() == 2 * kWeChatDbPageSize)
            << "torn WAL tail preserves prior committed transaction";
        EXPECT_TRUE(tornDb[kWeChatDbPageSize + 50] == 0x33 && tornDb[31] == 2) << "committed prefix applied despite torn tail";
    }

    // Filtered commit (nTruncate != 0 with zero retained pages) followed by a torn frame still applies lastCommittedPages.
    {
        std::vector<uint8_t> skippedCommitPage(kWeChatDbPageSize, 0);
        skippedCommitPage[0] = 0xAA; // filtered out by ValidWalNonZeroBtreePage
        const std::vector<uint8_t> encSkipped = makeEncryptedPage(2, skippedCommitPage, 0x31, false);
        std::vector<uint8_t> truncOnlyWal(kWeChatWalHeaderSize + 2 * (kWeChatWalFrameHeaderSize + kWeChatDbPageSize), 0);
        for (size_t i = 0; i < 8; ++i)
            truncOnlyWal[16 + i] = static_cast<uint8_t>(0x80 + i);
        truncOnlyWal[kWeChatWalHeaderSize + 3] = 2; // pgno == 2
        truncOnlyWal[kWeChatWalHeaderSize + 7] = 1; // commit marker: nTruncate == 1 page
        std::memcpy(truncOnlyWal.data() + kWeChatWalHeaderSize + 8, truncOnlyWal.data() + 16, 8);
        std::memcpy(truncOnlyWal.data() + kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize, encSkipped.data(), kWeChatDbPageSize);
        const size_t tf1 = kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize + kWeChatDbPageSize;
        truncOnlyWal[tf1 + 3] = 2;
        std::memcpy(truncOnlyWal.data() + tf1 + 8, truncOnlyWal.data() + 16, 8);
        std::memcpy(truncOnlyWal.data() + tf1 + kWeChatWalFrameHeaderSize, encTx2.data(), kWeChatDbPageSize);
        finalizeWalChecksums(truncOnlyWal, 2);
        truncOnlyWal[tf1 + 20] ^= 0xFF; // corrupt frame 1 checksum
        std::vector<uint8_t> shrinkDb(2 * kWeChatDbPageSize, 0);
        std::memcpy(shrinkDb.data(), plainPage1.data(), kWeChatDbPageSize);
        ASSERT_TRUE(MergeEncryptedWalInMemory(shrinkDb, truncOnlyWal, key.data(), false))
            << "filtered-page commit followed by torn frame applies lastCommittedPages";
        EXPECT_TRUE(shrinkDb.size() == kWeChatDbPageSize && shrinkDb[31] == 1) << "database truncated to verified commit size";
    }

    // WAL commit boundary with plainHeader48: skipped non-btree commit frame still commits earlier pending frames,
    // and valid 4096-byte page-1 header (0x10 0x00) is accepted.
    std::vector<uint8_t> plain48Db = plainPage1;
    plain48Db[16] = 0x10, plain48Db[17] = 0x00;
    std::vector<uint8_t> skippedCommitPage(kWeChatDbPageSize, 0);
    skippedCommitPage[0] = 0xAA; // non-btree page filtered out by pageValid
    const std::vector<uint8_t> encSkippedCommit = makeEncryptedPage(3, skippedCommitPage, 0x27, true);
    std::vector<uint8_t> p48Page1 = plainPage1;
    p48Page1[16] = 0x10, p48Page1[17] = 0x00, p48Page1[100] = 0x6B;
    const std::vector<uint8_t> encP48Page1 = makeEncryptedPage(1, p48Page1, 0x28, true);
    std::vector<uint8_t> p48Wal(kWeChatWalHeaderSize + 3 * (kWeChatWalFrameHeaderSize + kWeChatDbPageSize), 0);
    for (size_t i = 0; i < 8; ++i)
        p48Wal[16 + i] = static_cast<uint8_t>(0x50 + i);
    // Frame 0: page 2 data (uncommitted yet, nTruncate=0)
    p48Wal[kWeChatWalHeaderSize + 3] = 2;
    std::memcpy(p48Wal.data() + kWeChatWalHeaderSize + 8, p48Wal.data() + 16, 8);
    std::memcpy(p48Wal.data() + kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize, makeEncryptedPage(2, plainPage2Tx, 0x29, true).data(), kWeChatDbPageSize);
    // Frame 1: skipped non-btree page carrying nTruncate == 2 commit marker
    const size_t pf1 = kWeChatWalHeaderSize + (kWeChatWalFrameHeaderSize + kWeChatDbPageSize);
    p48Wal[pf1 + 3] = 3;
    p48Wal[pf1 + 7] = 2;
    std::memcpy(p48Wal.data() + pf1 + 8, p48Wal.data() + 16, 8);
    std::memcpy(p48Wal.data() + pf1 + kWeChatWalFrameHeaderSize, encSkippedCommit.data(), kWeChatDbPageSize);
    // Frame 2: plainHeader48 page 1 with 0x10 0x00 page size and nTruncate == 2 commit marker
    const size_t pf2 = kWeChatWalHeaderSize + 2 * (kWeChatWalFrameHeaderSize + kWeChatDbPageSize);
    p48Wal[pf2 + 3] = 1;
    p48Wal[pf2 + 7] = 2;
    std::memcpy(p48Wal.data() + pf2 + 8, p48Wal.data() + 16, 8);
    std::memcpy(p48Wal.data() + pf2 + kWeChatWalFrameHeaderSize, encP48Page1.data(), kWeChatDbPageSize);
    finalizeWalChecksums(p48Wal, 3, 0x377F0683u);
    ASSERT_TRUE(MergeEncryptedWalInMemory(plain48Db, p48Wal, key.data(), true) && plain48Db.size() == 2 * kWeChatDbPageSize)
        << "plainHeader48 WAL commits prior pending page across skipped commit frame and accepts 4096-byte page 1";
    EXPECT_TRUE(plain48Db[kWeChatDbPageSize + 50] == 0x33 && plain48Db[100] == 0x6B) << "plainHeader48 page 2 and page 1 updates applied";

    // WAL validation rejects invalid header checksum, invalid frame checksum, and out-of-bounds pgno/nTruncate.
    {
        std::vector<uint8_t> badHdrWal = realWal;
        badHdrWal[24] ^= 0x01;
        EXPECT_FALSE(ValidateWeChatWalHeader(badHdrWal.data(), badHdrWal.size()).valid) << "tampered WAL header checksum fails validation";
        std::vector<uint8_t> untouchedDb = plainPage1;
        EXPECT_FALSE(MergeEncryptedWalInMemory(untouchedDb, badHdrWal, key.data(), false)) << "tampered WAL header checksum is rejected";
        EXPECT_EQ(untouchedDb, plainPage1) << "rejected WAL leaves plainDb untouched";

        std::vector<uint8_t> badFrameWal = realWal;
        badFrameWal[kWeChatWalHeaderSize + 16] ^= 0x80;
        untouchedDb = plainPage1;
        EXPECT_FALSE(MergeEncryptedWalInMemory(untouchedDb, badFrameWal, key.data(), false)) << "tampered WAL frame checksum is rejected";
        EXPECT_EQ(untouchedDb, plainPage1) << "rejected frame checksum leaves plainDb untouched";

        std::vector<uint8_t> badPayloadWal = realWal;
        badPayloadWal[kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize + 100] ^= 0xFF;
        untouchedDb = plainPage1;
        EXPECT_FALSE(MergeEncryptedWalInMemory(untouchedDb, badPayloadWal, key.data(), false)) << "tampered WAL frame payload fails cumulative checksum";
        EXPECT_EQ(untouchedDb, plainPage1);

        std::vector<uint8_t> oobPgnoWal(kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize + kWeChatDbPageSize, 0);
        for (size_t i = 0; i < 8; ++i)
            oobPgnoWal[16 + i] = static_cast<uint8_t>(0x60 + i);
        writeBe32(oobPgnoWal.data() + kWeChatWalHeaderSize, kWeChatMaxDbPages + 1);
        writeBe32(oobPgnoWal.data() + kWeChatWalHeaderSize + 4, 2);
        std::memcpy(oobPgnoWal.data() + kWeChatWalHeaderSize + 8, oobPgnoWal.data() + 16, 8);
        std::memcpy(oobPgnoWal.data() + kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize, encTx2.data(), kWeChatDbPageSize);
        finalizeWalChecksums(oobPgnoWal, 1);
        untouchedDb = plainPage1;
        EXPECT_FALSE(MergeEncryptedWalInMemory(untouchedDb, oobPgnoWal, key.data(), false)) << "out-of-bounds pgno rejected without OOM resize";
        EXPECT_EQ(untouchedDb.size(), kWeChatDbPageSize);

        std::vector<uint8_t> oobTruncWal(kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize + kWeChatDbPageSize, 0);
        for (size_t i = 0; i < 8; ++i)
            oobTruncWal[16 + i] = static_cast<uint8_t>(0x70 + i);
        writeBe32(oobTruncWal.data() + kWeChatWalHeaderSize, 2);
        writeBe32(oobTruncWal.data() + kWeChatWalHeaderSize + 4, 2000000u);
        std::memcpy(oobTruncWal.data() + kWeChatWalHeaderSize + 8, oobTruncWal.data() + 16, 8);
        std::memcpy(oobTruncWal.data() + kWeChatWalHeaderSize + kWeChatWalFrameHeaderSize, encTx2.data(), kWeChatDbPageSize);
        finalizeWalChecksums(oobTruncWal, 1);
        untouchedDb = plainPage1;
        EXPECT_FALSE(MergeEncryptedWalInMemory(untouchedDb, oobTruncWal, key.data(), false)) << "out-of-bounds nTruncate rejected without OOM resize";
        EXPECT_EQ(untouchedDb.size(), kWeChatDbPageSize);
    }

    WeChatContactPolicy friendPolicy{L"Alice Remark", false, false};
    WeChatRow rFriend = BuildWeChatDbRow({L"wxid_abc", 2, L"hello\nworld", 100, L"", 1}, &friendPolicy);
    EXPECT_TRUE(rFriend.chat == L"Alice Remark" && rFriend.summary == L"hello world" && rFriend.unread == 2 && !rFriend.muted && !rFriend.official &&
                !rFriend.collapsed)
        << "friend row uses contact display name and flattens newlines";

    WeChatContactPolicy mutedGroup{L"Dev Group", true, false};
    WeChatRow rGroup = BuildWeChatDbRow({L"12345@chatroom", 5, L"ping", 100, L"", 1}, &mutedGroup);
    EXPECT_TRUE(rGroup.chat == L"Dev Group" && rGroup.muted && !rGroup.official) << "muted group marked muted";

    WeChatContactPolicy officialPolicy{L"Some News", false, true};
    WeChatRow rOfficial = BuildWeChatDbRow({L"gh_abcdef", 3, L"article", 100, L"", 49}, &officialPolicy);
    EXPECT_TRUE(rOfficial.official) << "verify_flag/gh_ marked official";

    WeChatRow rPlaceholder = BuildWeChatDbRow({L"@placeholder_foldgroup", 1, L"ignored", 100, L"", 1}, nullptr);
    EXPECT_TRUE(rPlaceholder.collapsed && rPlaceholder.muted) << "@placeholder_ internal session collapsed and muted";

    WeChatRow rSys = BuildWeChatDbRow({L"brandsessionholder", 4, L"", 100, L"", 1}, nullptr);
    EXPECT_TRUE(rSys.official) << "brandsessionholder marked official";
}

TEST(MessengersTest, WeChatForegroundClearsBadgeUnread)
{
    using Row = std::pair<std::wstring, WeChatRow>;
    const std::vector<Row> initialRows{
        {L"a", {L"Alice", L"hi", 3, false, false, false}},   {L"b", {L"Bob", L"ping", 2, false, false, false}},
        {L"m", {L"Muted", L"noise", 4, true, false, false}}, {L"c0", {L"Collapsed", L"fold", 5, false, true, false}},
        {L"o", {L"公众号", L"news", 6, false, false, true}},
    };
    std::map<std::wstring, int> acked;
    EXPECT_EQ(ComputeWeChatBadgeUnread(initialRows, true, false, acked), 5) << "unacknowledged badge counts non-suppressed unread chats";

    // Opening the foreground main window immediately acknowledges cached states and clears to 0.
    std::map<std::wstring, WeChatChatState> cachedStates{{L"a", {3, L"hi"}}, {L"b", {2, L"ping"}}};
    AcknowledgeWeChatUnread(cachedStates, acked);
    EXPECT_EQ(acked.at(L"a"), 3) << "AcknowledgeWeChatUnread records cached unread counts";
    EXPECT_EQ(acked.at(L"b"), 2) << "AcknowledgeWeChatUnread records cached unread counts";

    // Polling while main window is foreground keeps all visible unread chats acknowledged and returns 0.
    EXPECT_EQ(ComputeWeChatBadgeUnread(initialRows, true, true, acked), 0) << "foreground main window clears badge to zero";

    // Switching away without reading A or B keeps the badge at 0.
    EXPECT_EQ(ComputeWeChatBadgeUnread(initialRows, true, false, acked), 0) << "leaving foreground without reading keeps badge at zero";

    // New messages arrive on A (+1) and C (+2) while B stays at 2: badge shows only newly arrived 3.
    const std::vector<Row> nextRows{
        {L"a", {L"Alice", L"new", 4, false, false, false}},
        {L"b", {L"Bob", L"ping", 2, false, false, false}},
        {L"c", {L"Carol", L"hey", 2, false, false, false}},
        {L"m", {L"Muted", L"noise", 5, true, false, false}},
    };
    EXPECT_EQ(ComputeWeChatBadgeUnread(nextRows, true, false, acked), 3) << "only new messages arriving after leaving foreground increment badge";

    // Reading chats elsewhere (B -> 0, A -> 1) lowers/clears their floor so later unreads count again.
    const std::vector<Row> readElsewhere{
        {L"a", {L"Alice", L"partial", 1, false, false, false}},
        {L"b", {L"Bob", L"read", 0, false, false, false}},
        {L"c", {L"Carol", L"hey", 2, false, false, false}},
    };
    EXPECT_EQ(ComputeWeChatBadgeUnread(readElsewhere, true, false, acked), 2) << "partially/fully read chats drop their acknowledged floor";
    const std::vector<Row> afterFloorDrop{
        {L"a", {L"Alice", L"again", 2, false, false, false}},
        {L"b", {L"Bob", L"one", 1, false, false, false}},
        {L"c", {L"Carol", L"hey", 2, false, false, false}},
    };
    EXPECT_EQ(ComputeWeChatBadgeUnread(afterFloorDrop, true, false, acked), 4) << "later messages after floor drop count toward badge";

    // Opening the foreground main window a second time clears the new badge back to 0.
    EXPECT_EQ(ComputeWeChatBadgeUnread(afterFloorDrop, true, true, acked), 0) << "opening main window again clears accumulated badge";
    EXPECT_EQ(ComputeWeChatBadgeUnread(afterFloorDrop, true, false, acked), 0) << "second foreground acknowledgment persists after switching away";
}

TEST(MessengersTest, AllMessengersForegroundClearsBadges)
{
    MessengerBadgeTracker tracker;
    const Messenger all[] = {Messenger::WeChat, Messenger::QQ, Messenger::Feishu, Messenger::WeCom, Messenger::DingTalk};
    for (Messenger m : all)
        EXPECT_EQ(tracker.Count(m), 0) << "initial badge count is 0";

    // Messages arrive for all 5 messengers (both pid-attributed and toast pid==0).
    tracker.OnMessage(Messenger::WeChat, 100);
    tracker.OnMessage(Messenger::QQ, 0);
    tracker.OnMessage(Messenger::QQ, 200);
    tracker.OnMessage(Messenger::Feishu, 300);
    tracker.OnMessage(Messenger::WeCom, 400);
    tracker.OnMessage(Messenger::DingTalk, 500);
    EXPECT_EQ(tracker.Count(Messenger::QQ), 2) << "QQ combines pid and toast badge counts";
    EXPECT_EQ(tracker.Count(Messenger::Feishu), 1) << "Feishu tracks unread count";

    // Opening QQ's main window clears QQ (both its pid and toast entries) while leaving others intact.
    EXPECT_TRUE(tracker.ClearOnForeground(Messenger::QQ, 200)) << "foreground QQ main window clears badge";
    EXPECT_EQ(tracker.Count(Messenger::QQ), 0) << "QQ badge is 0 after opening main window once";
    EXPECT_FALSE(tracker.ClearOnForeground(Messenger::QQ, 200)) << "repeat foreground clear reports no change";
    EXPECT_EQ(tracker.Count(Messenger::WeChat), 1) << "other messengers keep their badges";
    EXPECT_EQ(tracker.Count(Messenger::Feishu), 1) << "other messengers keep their badges";
    EXPECT_EQ(tracker.Count(Messenger::WeCom), 1) << "other messengers keep their badges";
    EXPECT_EQ(tracker.Count(Messenger::DingTalk), 1) << "other messengers keep their badges";

    // A second QQ instance (different PID) is unaffected when pid 200 comes to the foreground.
    tracker.OnMessage(Messenger::QQ, 201);
    EXPECT_TRUE(tracker.ClearOnForeground(Messenger::QQ, 200) == false && tracker.Count(Messenger::QQ) == 1) << "separate instance keeps its own badge";

    // Opening each remaining messenger clears it; new arrivals afterwards increment again from 0.
    for (Messenger m : {Messenger::WeChat, Messenger::Feishu, Messenger::WeCom, Messenger::DingTalk}) {
        EXPECT_TRUE(tracker.ClearOnForeground(m, 0)) << "foreground main window clears messenger badge";
        EXPECT_EQ(tracker.Count(m), 0) << "cleared messenger badge is 0";
        tracker.OnMessage(m, 999);
        EXPECT_EQ(tracker.Count(m), 1) << "new arrival after leaving foreground increments again";
    }
    // Multi-process helper-PID badge fallback: pid 0 / helper PID vs specific instance count query.
    tracker.OnMessage(Messenger::Feishu, 0);
    tracker.OnMessage(Messenger::Feishu, 301);
    EXPECT_EQ(tracker.Count(Messenger::Feishu, 301), 2) << "per-pid query includes pid 0 toast notifications";
    EXPECT_EQ(tracker.Count(Messenger::Feishu, 302), 1) << "unrelated pid query still includes pid 0 toast notifications";
    EXPECT_TRUE(tracker.ClearOnForeground(Messenger::Feishu, 0)) << "clearing with pid 0 removes helper-pid and toast counts together";
    EXPECT_EQ(tracker.Count(Messenger::Feishu), 0) << "Feishu badge is 0 after clearing pid 0";

    // ExactCount and Pids avoid double-counting pid 0 across multi-instance PID queries.
    MessengerBadgeTracker isolatedTracker;
    isolatedTracker.OnMessage(Messenger::WeChat, 0);
    isolatedTracker.OnMessage(Messenger::WeChat, 100);
    isolatedTracker.OnMessage(Messenger::WeChat, 200);
    isolatedTracker.OnMessage(Messenger::WeChat, 200);
    EXPECT_EQ(isolatedTracker.ExactCount(Messenger::WeChat, 0), 1);
    EXPECT_EQ(isolatedTracker.ExactCount(Messenger::WeChat, 100), 1);
    EXPECT_EQ(isolatedTracker.ExactCount(Messenger::WeChat, 200), 2);
    const std::vector<DWORD> pids = isolatedTracker.Pids(Messenger::WeChat);
    EXPECT_EQ(pids, (std::vector<DWORD>{100, 200}));
}

TEST(MessengersTest, WeChatGenericKeyDedupConcurrentUnreadAndSelfSent)
{
    // Generic / colliding AutomationId across distinct chats (#306) must not overwrite states[key] on every poll.
    using Row = std::pair<std::wstring, WeChatRow>;
    std::vector<Row> rawRows{
        {L"session_item", {L"Alice", L"ping", 1, false, false, false, false}},
        {L"session_item", {L"Bob", L"ok", 0, false, false, false, false}},
        {L"session_item", {L"Alice", L"", 0, false, false, false, false}}, // duplicate Alice cell should keep unread=1 & summary="ping"
    };
    NormalizeWeChatRows(rawRows);
    ASSERT_EQ(rawRows.size(), 2u) << "colliding generic keys fall back to chat name and deduplicate";
    EXPECT_EQ(rawRows[0].first, L"Alice");
    EXPECT_EQ(rawRows[0].second.unread, 1);
    EXPECT_EQ(rawRows[0].second.summary, L"ping");
    EXPECT_EQ(rawRows[1].first, L"Bob");

    std::map<std::wstring, WeChatChatState> states;
    EXPECT_TRUE(DiffWeChatRows(rawRows, false, true, states, false).empty());
    // Polling identical rows repeatedly must never re-fire.
    for (int i = 0; i < 3; ++i)
        EXPECT_TRUE(DiffWeChatRows(rawRows, true, true, states, true).empty()) << "stable normalized rows never re-fire";

    // Even a custom shared AutomationId colliding across two different chats disambiguates persistently across polls.
    std::set<std::wstring> persistentCollisions;
    std::vector<Row> collidingCustom{
        {L"qt_row_0", {L"Carol", L"hi", 1, false, false, false, false}},
        {L"qt_row_0", {L"Dave", L"bye", 0, false, false, false, false}},
    };
    NormalizeWeChatRows(collidingCustom, &persistentCollisions);
    ASSERT_EQ(collidingCustom.size(), 2u);
    EXPECT_EQ(collidingCustom[0].first, L"Carol");
    EXPECT_EQ(collidingCustom[1].first, L"Dave");
    // Once Dave scrolls away, Carol keeps her stable "Carol" key instead of snapping back to "qt_row_0".
    std::vector<Row> singleAfterScroll{
        {L"qt_row_0", {L"Carol", L"hi", 1, false, false, false, false}},
    };
    NormalizeWeChatRows(singleAfterScroll, &persistentCollisions);
    ASSERT_EQ(singleAfterScroll.size(), 1u);
    EXPECT_EQ(singleAfterScroll[0].first, L"Carol");

    // Concurrent countRose on one chat prevents openSummaryRose on an open chat (unread==0) during same poll,
    // and DB selfSent rows never trigger alerts.
    std::map<std::wstring, WeChatChatState> diffStates{
        {L"open_chat", {0, L"old text"}},
        {L"other_chat", {0, L"prev"}},
        {L"self_chat", {0, L"their msg"}},
    };
    const std::vector<Row> concurrentRows{
        {L"open_chat", {L"OpenChat", L"phone reply", 0, false, false, false, false}},
        {L"other_chat", {L"OtherChat", L"incoming", 1, false, false, false, false}},
        {L"self_chat", {L"SelfChat", L"sent from phone", 1, false, false, false, true}},
    };
    const std::vector<Notice> events = DiffWeChatRows(concurrentRows, true, true, diffStates, true);
    ASSERT_EQ(events.size(), 1u) << "only real incoming non-selfSent chat fires";
    EXPECT_EQ(events[0].title, L"OtherChat");

    // Unseen unread chat appearing in 4th position (index == 3) does not count as an unread increase
    // and must not suppress an open-chat (unread==0) alert during a flash.
    std::map<std::wstring, WeChatChatState> fourthPosStates{
        {L"open_chat", {0, L"old text"}},
        {L"chat_1", {0, L"a"}},
        {L"chat_2", {0, L"b"}},
    };
    const std::vector<Row> fourthPosRows{
        {L"open_chat", {L"OpenChat", L"new reply", 0, false, false, false, false}},
        {L"chat_1", {L"Chat1", L"a", 0, false, false, false, false}},
        {L"chat_2", {L"Chat2", L"b", 0, false, false, false, false}},
        {L"revealed_old_unread", {L"OldUnread", L"old", 2, false, false, false, false}},
    };
    const std::vector<Notice> fourthPosEvents = DiffWeChatRows(fourthPosRows, true, true, fourthPosStates, true);
    ASSERT_EQ(fourthPosEvents.size(), 1u) << "4th-position unseen unread row must not suppress open-chat alert";
    EXPECT_EQ(fourthPosEvents[0].title, L"OpenChat");

    // Account dir wxid suffix matching for DB selfSent detection.
    EXPECT_TRUE(IsOwnWeChatAccountSender(L"C:\\xwechat_files\\wxid_abc123_1a2b", L"wxid_abc123"));
    EXPECT_TRUE(IsOwnWeChatAccountSender(L"C:\\xwechat_files\\wxid_abc123", L"WXID_ABC123"));
    EXPECT_FALSE(IsOwnWeChatAccountSender(L"C:\\xwechat_files\\wxid_abc123_1a2b", L"wxid_friend99"));
}

TEST(MessengersTest, PerPidBadgeIsolationForMultiInstance)
{
    MessengerBadgeTracker tracker;
    tracker.OnMessage(Messenger::QQ, 101);
    tracker.OnMessage(Messenger::QQ, 101);
    tracker.OnMessage(Messenger::QQ, 202);

    EXPECT_EQ(tracker.ExactCount(Messenger::QQ, 101), 2);
    EXPECT_EQ(tracker.ExactCount(Messenger::QQ, 202), 1);
    EXPECT_EQ(tracker.ExactCount(Messenger::QQ, 0), 0);
    EXPECT_EQ(tracker.Count(Messenger::QQ), 3);

    // Foregrounding PID 101 clears only PID 101's badge; PID 202 keeps its badge.
    tracker.ClearOnForeground(Messenger::QQ, 101);
    EXPECT_EQ(tracker.ExactCount(Messenger::QQ, 101), 0);
    EXPECT_EQ(tracker.ExactCount(Messenger::QQ, 202), 1);
    EXPECT_EQ(tracker.Count(Messenger::QQ), 1);
}

TEST(MessengersTest, MultiInstanceKeysAndDetection)
{
    EXPECT_TRUE(IsMultiInstanceMessenger(L"D:\\Apps\\Weixin\\Weixin.exe"));
    EXPECT_TRUE(IsMultiInstanceMessenger(L"C:\\Program Files\\Tencent\\WeChat\\WeChat.exe"));
    EXPECT_TRUE(IsMultiInstanceMessenger(L"C:\\Program Files\\Tencent\\QQNT\\QQ.exe"));
    EXPECT_TRUE(IsMultiInstanceMessenger(L"C:\\Program Files (x86)\\Tencent\\TIM\\Bin\\TIM.exe"));
    EXPECT_TRUE(IsMultiInstanceMessenger(L"d:\\apps\\weixin\\weixin.exe#pid:4242"));
    EXPECT_TRUE(IsMultiInstanceMessenger(L"tencent.qq_8wekyb3d8bbwe!app"));
    EXPECT_TRUE(IsMultiInstanceMessenger(L"wechat"));
    EXPECT_FALSE(IsMultiInstanceMessenger(L"C:\\Apps\\Feishu\\Feishu.exe"));
    EXPECT_FALSE(IsMultiInstanceMessenger(L"C:\\Apps\\WXWork\\WXWork.exe"));
    EXPECT_FALSE(IsMultiInstanceMessenger(L"C:\\Apps\\QQMusic\\QQMusic.exe"));
    EXPECT_FALSE(IsMultiInstanceMessenger(L"QQMusic"));
    EXPECT_FALSE(IsMultiInstanceMessenger(L""));

    EXPECT_EQ(InstanceTaskKey(L"d:\\apps\\weixin\\weixin.exe", 1001), L"d:\\apps\\weixin\\weixin.exe#pid:1001");
    EXPECT_EQ(InstanceTaskKey(L"d:\\apps\\weixin\\weixin.exe#pid:999", 1001), L"d:\\apps\\weixin\\weixin.exe#pid:1001");
    EXPECT_EQ(InstanceTaskKey(L"d:\\apps\\weixin\\weixin.exe", 0), L"d:\\apps\\weixin\\weixin.exe");
    EXPECT_EQ(InstanceTaskKey(L"c:\\windows\\notepad.exe", 1001), L"c:\\windows\\notepad.exe");

    EXPECT_EQ(BaseTaskKey(L"d:\\apps\\weixin\\weixin.exe#pid:1001"), L"d:\\apps\\weixin\\weixin.exe");
    EXPECT_EQ(BaseTaskKey(L"d:\\apps\\weixin\\weixin.exe#1"), L"d:\\apps\\weixin\\weixin.exe#1");
    EXPECT_EQ(BaseTaskKey(L"d:\\apps\\weixin\\weixin.exe#pid:abc"), L"d:\\apps\\weixin\\weixin.exe#pid:abc");

    EXPECT_EQ(TaskKeyPid(L"d:\\apps\\weixin\\weixin.exe#pid:1001"), 1001u);
    EXPECT_EQ(TaskKeyPid(L"d:\\apps\\weixin\\weixin.exe"), 0u);
    EXPECT_EQ(TaskKeyPid(L"d:\\apps\\weixin\\weixin.exe#pid:0"), 0u);
    EXPECT_EQ(TaskKeyPid(L"d:\\apps\\weixin\\weixin.exe#pid:4294967296"), 0u);
}

TEST(MessengersTest, ChatGptAndAntigravityBadges)
{
    // Non-chat desktop apps must never enter Messenger (which gates launch fallback & synthetic cards).
    EXPECT_EQ(MessengerOfProgram(L"C:\\Program Files\\WindowsApps\\OpenAI.Codex_26.1201.5006.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe"), Messenger::None);
    EXPECT_EQ(MessengerOfProgram(L"C:\\Users\\demo\\AppData\\Local\\Programs\\antigravity\\Antigravity.exe"), Messenger::None);

    // Program & AUMID matching for ChatGPT/Codex and Antigravity.
    EXPECT_EQ(BadgeAppOfProgram(L"C:\\Program Files\\WindowsApps\\OpenAI.Codex_26.1201.5006.0_x64__2p2nqsd0c76g0\\app\\ChatGPT.exe"), BadgeApp::ChatGPT);
    EXPECT_EQ(BadgeAppOfProgram(L"Codex.exe"), BadgeApp::ChatGPT);
    EXPECT_EQ(BadgeAppOfProgram(L"C:\\Users\\demo\\AppData\\Local\\Programs\\antigravity\\Antigravity.exe"), BadgeApp::Antigravity);
    EXPECT_EQ(BadgeAppOfProgram(L"C:\\Users\\demo\\AppData\\Local\\AnthropicClaude\\app-0.9.0\\claude.exe"), BadgeApp::Claude);
    EXPECT_EQ(BadgeAppOfProgram(L"chrome.exe"), BadgeApp::None);
    EXPECT_EQ(BadgeAppOfProgram(L"Weixin.exe"), BadgeApp::None);

    EXPECT_EQ(BadgeAppOfAumid(L"OpenAI.Codex_2p2nqsd0c76g0!App"), BadgeApp::ChatGPT);
    EXPECT_EQ(BadgeAppOfAumid(L"OpenAI.ChatGPT-Desktop_8wekyb3d8bbwe!App"), BadgeApp::ChatGPT);
    EXPECT_EQ(BadgeAppOfAumid(L"com.openai.codex"), BadgeApp::ChatGPT);
    EXPECT_EQ(BadgeAppOfAumid(L"electron.app.Antigravity"), BadgeApp::Antigravity);
    EXPECT_EQ(BadgeAppOfAumid(L"Google.AntigravityIDE"), BadgeApp::Antigravity);
    EXPECT_EQ(BadgeAppOfAumid(L"Claude_pzs8sxrjxfjjc!Claude"), BadgeApp::Claude);
    EXPECT_EQ(BadgeAppOfAumid(L"com.squirrel.claude.claude"), BadgeApp::Claude);
    EXPECT_EQ(BadgeAppOfAumid(L"Anthropic.Claude"), BadgeApp::Claude);

    EXPECT_EQ(BadgeAppOfNotice(L"windows", L"ChatGPT", L"OpenAI.Codex_2p2nqsd0c76g0!App"), BadgeApp::ChatGPT);
    EXPECT_EQ(BadgeAppOfNotice(L"windows", L"Antigravity", L"electron.app.Antigravity"), BadgeApp::Antigravity);
    EXPECT_EQ(BadgeAppOfNotice(L"windows", L"Antigravity IDE", L""), BadgeApp::Antigravity);
    EXPECT_EQ(BadgeAppOfNotice(L"windows", L"Claude", L"Claude_pzs8sxrjxfjjc!Claude"), BadgeApp::Claude);
    EXPECT_EQ(BadgeAppOfNotice(L"windows", L"Claude", L""), BadgeApp::Claude);
    EXPECT_EQ(BadgeAppOfNotice(L"wechat", L"ChatGPT", L""), BadgeApp::None);

    EXPECT_EQ(BadgeAppOfKeyOrPin(L"openai.codex_2p2nqsd0c76g0!app#pid:1234", L"", L"OpenAI.Codex_2p2nqsd0c76g0!App"), BadgeApp::ChatGPT);
    EXPECT_EQ(BadgeAppOfKeyOrPin(L"c:\\users\\demo\\appdata\\local\\programs\\antigravity\\antigravity.exe", L"", L""), BadgeApp::Antigravity);
    EXPECT_EQ(BadgeAppOfKeyOrPin(L"c:\\users\\demo\\appdata\\local\\anthropicclaude\\claude.exe", L"", L""), BadgeApp::Claude);

    // AppBadgeTracker counting, toast/flash deduplication, foreground clear, and cap.
    AppBadgeTracker tracker;
    EXPECT_FALSE(tracker.Any());

    // Toast first, followed by accompanying flash within 5s -> count stays 1.
    EXPECT_TRUE(tracker.OnNotice(BadgeApp::ChatGPT, 1000));
    EXPECT_FALSE(tracker.OnFlash(BadgeApp::ChatGPT, 1800));
    EXPECT_EQ(tracker.Count(BadgeApp::ChatGPT), 1);

    // Flash first (without prior toast), followed by matching toast within 3s -> count goes +1 total.
    EXPECT_TRUE(tracker.OnFlash(BadgeApp::Antigravity, 10000));
    EXPECT_EQ(tracker.Count(BadgeApp::Antigravity), 1);
    EXPECT_FALSE(tracker.OnNotice(BadgeApp::Antigravity, 10500));
    EXPECT_EQ(tracker.Count(BadgeApp::Antigravity), 1);

    // Repeated flash within quiet window ignored (extends burst); subsequent flash after 8s increments.
    EXPECT_FALSE(tracker.OnFlash(BadgeApp::Antigravity, 12000));
    EXPECT_FALSE(tracker.OnFlash(BadgeApp::Antigravity, 19999));
    EXPECT_EQ(tracker.Count(BadgeApp::Antigravity), 1);
    EXPECT_TRUE(tracker.OnFlash(BadgeApp::Antigravity, 28000));
    EXPECT_EQ(tracker.Count(BadgeApp::Antigravity), 2);

    // Bringing Antigravity to foreground clears only Antigravity.
    EXPECT_TRUE(tracker.ClearOnForeground(BadgeApp::Antigravity));
    EXPECT_EQ(tracker.Count(BadgeApp::Antigravity), 0);
    EXPECT_FALSE(tracker.ClearOnForeground(BadgeApp::Antigravity));
    EXPECT_EQ(tracker.Count(BadgeApp::ChatGPT), 1);

    // Subsequent toast after clearing increments cleanly and caps at 999.
    EXPECT_TRUE(tracker.OnNotice(BadgeApp::Antigravity, 29000));
    EXPECT_EQ(tracker.Count(BadgeApp::Antigravity), 1);
    for (int i = 0; i < 1050; ++i)
        tracker.OnNotice(BadgeApp::ChatGPT, 30000ull + ULONGLONG(i) * 100);
    EXPECT_EQ(tracker.Count(BadgeApp::ChatGPT), 999);

    tracker.ClearAll();
    EXPECT_FALSE(tracker.Any());
}

} // namespace
