// Taskbar unread red-badge recognition and deduplicated counting for ChatGPT, Antigravity, and Claude.
// Kept separate from `Messenger` so chat-app launch restrictions and synthetic "New message"
// fallback cards never apply to non-chat desktop apps.
#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace atrium {

enum class BadgeApp { None = -1, ChatGPT, Antigravity, Claude, Count };

inline std::wstring BadgeAppLower(std::wstring_view s)
{
    std::wstring out(s);
    if (!out.empty())
        CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}

inline std::wstring_view StripBadgeKeyPid(std::wstring_view key)
{
    const size_t pidPos = key.rfind(L"#pid:");
    if (pidPos == std::wstring_view::npos)
        return key;
    const std::wstring_view tail = key.substr(pidPos + 5);
    if (!tail.empty() && std::ranges::all_of(tail, [](wchar_t c) { return c >= L'0' && c <= L'9'; }))
        return key.substr(0, pidPos);
    return key;
}

inline BadgeApp BadgeAppOfProgram(std::wstring_view program)
{
    if (program.empty())
        return BadgeApp::None;
    const size_t slash = program.find_last_of(L"\\/");
    const std::wstring file = BadgeAppLower(slash == std::wstring_view::npos ? program : program.substr(slash + 1));
    if (file == L"chatgpt.exe" || file == L"codex.exe")
        return BadgeApp::ChatGPT;
    if (file == L"antigravity.exe")
        return BadgeApp::Antigravity;
    if (file == L"claude.exe")
        return BadgeApp::Claude;
    return BadgeApp::None;
}

inline BadgeApp BadgeAppOfAumid(std::wstring_view aumid)
{
    if (aumid.empty())
        return BadgeApp::None;
    if (const BadgeApp byExe = BadgeAppOfProgram(aumid); byExe != BadgeApp::None)
        return byExe;
    if (aumid.find(L'\\') != std::wstring_view::npos || aumid.find(L'/') != std::wstring_view::npos)
        return BadgeApp::None;
    std::wstring id = BadgeAppLower(aumid);
    if (const size_t bang = id.find(L'!'); bang != std::wstring::npos)
        id.resize(bang);
    const size_t under = id.find(L'_');
    const std::wstring_view stem = under == std::wstring_view::npos ? std::wstring_view(id) : std::wstring_view(id).substr(0, under);
    if (stem == L"chatgpt" || stem == L"openai.chatgpt" || stem == L"openai.chatgpt-desktop" || stem == L"openai.codex" || stem == L"com.openai.codex" ||
        id.starts_with(L"openai.chatgpt") || id.starts_with(L"openai.codex")) {
        return BadgeApp::ChatGPT;
    }
    if (stem == L"antigravity" || stem == L"antigravity ide" || stem == L"electron.app.antigravity" || stem == L"google.antigravity" ||
        stem == L"google.antigravityide" || id.starts_with(L"google.antigravity") || id.ends_with(L".antigravity")) {
        return BadgeApp::Antigravity;
    }
    if (stem == L"claude" || stem == L"anthropic.claude" || stem == L"com.anthropic.claude" || stem == L"com.squirrel.claude.claude" ||
        id.starts_with(L"anthropic.claude") || id.starts_with(L"com.squirrel.claude.") || id.ends_with(L".claude")) {
        return BadgeApp::Claude;
    }
    return BadgeApp::None;
}

inline BadgeApp BadgeAppOfNotice(std::wstring_view source, std::wstring_view app, std::wstring_view appId)
{
    if (source != L"windows")
        return BadgeApp::None;
    if (const BadgeApp byId = BadgeAppOfAumid(appId); byId != BadgeApp::None)
        return byId;
    const std::wstring shown = BadgeAppLower(app);
    if (shown == L"chatgpt" || shown == L"codex")
        return BadgeApp::ChatGPT;
    if (shown == L"antigravity" || shown == L"antigravity ide")
        return BadgeApp::Antigravity;
    if (shown == L"claude")
        return BadgeApp::Claude;
    return BadgeApp::None;
}

inline BadgeApp BadgeAppOfKeyOrPin(std::wstring_view key, std::wstring_view pinPath, std::wstring_view pinAumid)
{
    if (const BadgeApp byPinPath = BadgeAppOfProgram(pinPath); byPinPath != BadgeApp::None)
        return byPinPath;
    if (const BadgeApp byPinAumid = BadgeAppOfAumid(pinAumid); byPinAumid != BadgeApp::None)
        return byPinAumid;
    const std::wstring_view base = StripBadgeKeyPid(key);
    if (const BadgeApp byKeyPath = BadgeAppOfProgram(base); byKeyPath != BadgeApp::None)
        return byKeyPath;
    return BadgeAppOfAumid(base);
}

// Tracks taskbar unread badge counts for non-messenger desktop apps that notify via
// Windows toasts and/or background window/tray flashes. Deduplicates paired toast+flash
// events and clears the badge when the user brings the app's main window to the foreground.
class AppBadgeTracker {
public:
    static constexpr ULONGLONG kFlashToNoticeDedupMs = 3000;
    static constexpr ULONGLONG kNoticeToFlashDedupMs = 5000;
    static constexpr ULONGLONG kFlashQuietMs = 8000;

    bool OnNotice(BadgeApp app, ULONGLONG now)
    {
        if (app == BadgeApp::None)
            return false;
        Entry& e = entries_[size_t(app)];
        if (e.flashPending && now >= e.flashCountedAt && (now - e.flashCountedAt) <= kFlashToNoticeDedupMs) {
            e.flashPending = false;
            e.lastNoticedAt = now;
            return false;
        }
        e.flashPending = false;
        e.lastNoticedAt = now;
        if (e.count < 999) {
            ++e.count;
            return true;
        }
        return false;
    }

    bool OnFlash(BadgeApp app, ULONGLONG now)
    {
        if (app == BadgeApp::None)
            return false;
        Entry& e = entries_[size_t(app)];
        if (e.lastNoticedAt != 0 && now >= e.lastNoticedAt && (now - e.lastNoticedAt) < kNoticeToFlashDedupMs) {
            e.lastFlashAt = now;
            return false;
        }
        const bool begins = e.lastFlashAt == 0 || (now >= e.lastFlashAt && (now - e.lastFlashAt) >= kFlashQuietMs);
        e.lastFlashAt = now;
        if (!begins)
            return false;
        e.flashPending = true;
        e.flashCountedAt = now;
        if (e.count < 999) {
            ++e.count;
            return true;
        }
        return false;
    }

    bool ClearOnForeground(BadgeApp app)
    {
        if (app == BadgeApp::None)
            return false;
        Entry& e = entries_[size_t(app)];
        const bool had = e.count > 0;
        e = {};
        return had;
    }

    void ClearAll() { entries_.fill(Entry{}); }

    int Count(BadgeApp app) const { return app == BadgeApp::None ? 0 : entries_[size_t(app)].count; }

    bool Any() const
    {
        return std::ranges::any_of(entries_, [](const Entry& e) { return e.count > 0; });
    }

private:
    struct Entry {
        int count = 0;
        ULONGLONG lastNoticedAt = 0;
        ULONGLONG lastFlashAt = 0;
        ULONGLONG flashCountedAt = 0;
        bool flashPending = false;
    };
    std::array<Entry, size_t(BadgeApp::Count)> entries_{};
};

} // namespace atrium
