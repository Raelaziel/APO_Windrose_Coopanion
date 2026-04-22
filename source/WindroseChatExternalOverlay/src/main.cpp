#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace {

constexpr wchar_t kClassName[] = L"APO_WindroseChatExternalOverlay";
constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\APO_WindroseChatExternalOverlay";
constexpr int kMaxLines = 8;
constexpr int kMaxInputHistoryLines = 10;
constexpr int kMessageSeconds = 14;
constexpr int kOverlayLiftPx = 100;
constexpr int kScrollStepLines = 5;
constexpr int kFeedPollMs = 750;
constexpr int kClientStatePollMs = 250;
constexpr int kAccessPollMs = 500;
constexpr int kNetworkRetryBackoffMs = 3000;
constexpr int kMessageGapPx = 5;
constexpr int kBubbleAlpha = 153;
constexpr int kInputAlpha = 153;
constexpr int kDividerAlpha = 120;
constexpr int kDividerPaddingPx = 6;
constexpr int kTabHeightPx = 24;
constexpr int kTabGapPx = 6;
constexpr int kTabBarGapPx = 8;
constexpr bool kEnableChatInput = true;
constexpr bool kEnableNearChat = false;

HWND g_overlay = nullptr;
HINSTANCE g_instance = nullptr;
std::filesystem::path g_chat_file;
std::filesystem::path g_client_log_path;
HHOOK g_keyboard_hook = nullptr;
HHOOK g_mouse_hook = nullptr;
HANDLE g_single_instance_mutex = nullptr;
HANDLE g_target_process = nullptr;
DWORD g_target_pid = 0;
std::wstring g_pipe_name = L"\\\\.\\pipe\\APO_WindroseChatInput";
std::wstring g_server_url;
std::wstring g_player_name;
std::wstring g_account_id;
std::wstring g_player_id;
std::wstring g_bl_player_session_id;
std::wstring g_verified_bl_player_session_id;
bool g_http_transport = false;
std::atomic_bool g_chat_ready = false;
std::atomic_bool g_local_client_ready = false;
std::atomic_bool g_join_announcement_pending = false;
std::atomic_bool g_join_announcement_sent = false;
std::atomic_bool g_force_access_refresh = false;
std::uintmax_t g_client_log_offset = 0;

std::mutex g_input_mutex;
std::mutex g_remote_mutex;
bool g_input_active = false;
std::wstring g_input_text;
int g_history_scroll_lines = 0;
bool g_shift_down = false;
bool g_control_down = false;
bool g_alt_down = false;
bool g_caps_lock_on = false;

enum class ChatTab
{
    Global = 0,
    Near = 1,
    Notifications = 2,
    Commands = 3,
};

enum class SendChannel
{
    Global = 0,
    Near = 1,
};

ChatTab g_active_tab = ChatTab::Global;
SendChannel g_send_channel = SendChannel::Global;
bool g_swallow_left_click = false;

struct ChatLine
{
    std::wstring kind = L"global";
    std::wstring speaker;
    std::wstring message;
    std::time_t timestamp{};
};

struct RemoteChatLine
{
    std::uint64_t id{};
    std::time_t timestamp{};
    ChatLine line;
};

struct ClickableTab
{
    ChatTab tab{};
    RECT screen_rect{};
};

struct ClickableMention
{
    std::wstring speaker;
    RECT screen_rect{};
};

struct ClickableSendChannel
{
    SendChannel channel{};
    RECT screen_rect{};
};

struct ChatViewData
{
    std::vector<ChatLine> visible_lines;
    size_t total_lines = 0;
    size_t start_index = 0;
    size_t end_index = 0;
    size_t visible_capacity = 0;
};

std::mutex g_layout_mutex;
std::vector<ClickableTab> g_clickable_tabs;
std::vector<ClickableMention> g_clickable_mentions;
std::vector<ClickableSendChannel> g_clickable_send_channels;
std::optional<ChatTab> g_hovered_tab;
std::optional<SendChannel> g_hovered_send_channel;

bool EvaluateChatReadyChunk(std::wstring_view chunk, bool current_state);

std::vector<RemoteChatLine> g_remote_lines;
std::uint64_t g_last_remote_id = 0;

LRESULT CALLBACK KeyboardProc(int code, WPARAM wparam, LPARAM lparam);
LRESULT CALLBACK MouseProc(int code, WPARAM wparam, LPARAM lparam);
void RemoveMouseHook();
void EnsureKeyboardHookInstalled();
void RemoveKeyboardHook();
void ResetInputState();

std::wstring Utf8ToWide(std::string_view text)
{
    if (text.empty()) {
        return {};
    }

    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    UINT code_page = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (needed <= 0) {
        code_page = CP_ACP;
        flags = 0;
        needed = MultiByteToWideChar(code_page, flags, text.data(), static_cast<int>(text.size()), nullptr, 0);
    }
    if (needed <= 0) {
        return {};
    }

    std::wstring result(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(code_page, flags, text.data(), static_cast<int>(text.size()), result.data(), needed);
    return result;
}

std::string WideToUtf8(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }

    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }

    std::string result(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), needed, nullptr, nullptr);
    return result;
}

std::string TrimLine(std::string line)
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.pop_back();
    }
    return line;
}

std::wstring NormalizeChatKind(std::wstring value, bool speaker_empty)
{
    auto not_space = [](wchar_t c) { return !iswspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
    });
    if (value == L"near" || value == L"notification" || value == L"commands" || value == L"command") {
        if (value == L"commands") {
            return L"command";
        }
        return value;
    }

    if (speaker_empty) {
        return L"notification";
    }

    return L"global";
}

ChatLine ParseChatLine(std::string raw)
{
    constexpr std::string_view prefix = "[Chat] ";
    constexpr std::string_view kind_prefix = "[kind:";

    std::wstring kind = L"global";
    if (raw.rfind(kind_prefix, 0) == 0) {
        const size_t end = raw.find("] ");
        if (end != std::string::npos && end > kind_prefix.size()) {
            kind = Utf8ToWide(raw.substr(kind_prefix.size(), end - kind_prefix.size()));
            raw.erase(0, end + 2);
        }
    }

    if (raw.rfind(prefix, 0) == 0) {
        raw.erase(0, prefix.size());
    }

    std::string speaker;
    std::string message = raw;

    const size_t separator = raw.find(": ");
    if (separator != std::string::npos) {
        speaker = raw.substr(0, separator);
        message = raw.substr(separator + 2);
    }

    return ChatLine{
        NormalizeChatKind(kind, speaker.empty()),
        Utf8ToWide(speaker),
        Utf8ToWide(message),
        0,
    };
}

std::filesystem::path ModuleDir()
{
    wchar_t buffer[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return std::filesystem::path(buffer).parent_path();
}

void Log(std::wstring_view text)
{
    const std::filesystem::path log_path = ModuleDir() / L"WindroseChatOverlayExternal.log";
    FILE* file = nullptr;
    _wfopen_s(&file, log_path.c_str(), L"a+, ccs=UTF-8");
    if (!file) {
        return;
    }
    std::fwprintf(file, L"%ls\n", std::wstring(text).c_str());
    std::fclose(file);
}

std::wstring TrimWide(std::wstring value)
{
    auto not_space = [](wchar_t c) { return !iswspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

std::wstring ToLowerWide(std::wstring value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
    });
    return value;
}

std::wstring ChatTabLabel(ChatTab tab)
{
    switch (tab) {
    case ChatTab::Near: return L"Near";
    case ChatTab::Notifications: return L"Notifications";
    case ChatTab::Commands: return L"Commands";
    default: return L"Global";
    }
}

std::vector<ChatTab> VisibleTabs()
{
    if constexpr (kEnableNearChat) {
        return { ChatTab::Global, ChatTab::Near, ChatTab::Notifications, ChatTab::Commands };
    }
    return { ChatTab::Global, ChatTab::Notifications, ChatTab::Commands };
}

std::wstring SendChannelLabel(SendChannel channel)
{
    switch (channel) {
    case SendChannel::Near: return L"Near";
    case SendChannel::Global:
    default:
        return L"Global";
    }
}

std::wstring FormatCompactTimestamp(std::time_t raw)
{
    if (raw <= 0) {
        return {};
    }

    std::tm local_tm{};
    if (localtime_s(&local_tm, &raw) != 0) {
        return {};
    }

    wchar_t buffer[8]{};
    if (wcsftime(buffer, std::size(buffer), L"%H:%M", &local_tm) == 0) {
        return {};
    }
    return buffer;
}
void ClearTabClickTargets()
{
    std::lock_guard lock(g_layout_mutex);
    g_clickable_tabs.clear();
    g_clickable_mentions.clear();
    g_clickable_send_channels.clear();
    g_hovered_tab.reset();
    g_hovered_send_channel.reset();
}

void SetTabClickTargets(std::vector<ClickableTab> targets)
{
    std::lock_guard lock(g_layout_mutex);
    g_clickable_tabs = std::move(targets);
}

void SetClickableMentions(std::vector<ClickableMention> targets)
{
    std::lock_guard lock(g_layout_mutex);
    g_clickable_mentions = std::move(targets);
}

void SetClickableSendChannels(std::vector<ClickableSendChannel> targets)
{
    std::lock_guard lock(g_layout_mutex);
    g_clickable_send_channels = std::move(targets);
}

bool TryResolveTabClick(const POINT& screen_point, ChatTab& tab)
{
    std::lock_guard lock(g_layout_mutex);
    for (const auto& target : g_clickable_tabs) {
        if (PtInRect(&target.screen_rect, screen_point)) {
            tab = target.tab;
            return true;
        }
    }
    return false;
}

bool TryResolveMentionClick(const POINT& screen_point, std::wstring& speaker)
{
    std::lock_guard lock(g_layout_mutex);
    for (const auto& target : g_clickable_mentions) {
        if (PtInRect(&target.screen_rect, screen_point)) {
            speaker = target.speaker;
            return true;
        }
    }
    return false;
}

bool TryResolveSendChannelClick(const POINT& screen_point, SendChannel& channel)
{
    std::lock_guard lock(g_layout_mutex);
    for (const auto& target : g_clickable_send_channels) {
        if (PtInRect(&target.screen_rect, screen_point)) {
            channel = target.channel;
            return true;
        }
    }
    return false;
}

void UpdateHoveredControls(const POINT& screen_point)
{
    std::optional<ChatTab> hovered_tab;
    std::optional<SendChannel> hovered_send_channel;

    std::lock_guard lock(g_layout_mutex);
    for (const auto& target : g_clickable_tabs) {
        if (PtInRect(&target.screen_rect, screen_point)) {
            hovered_tab = target.tab;
            break;
        }
    }
    for (const auto& target : g_clickable_send_channels) {
        if (PtInRect(&target.screen_rect, screen_point)) {
            hovered_send_channel = target.channel;
            break;
        }
    }

    g_hovered_tab = hovered_tab;
    g_hovered_send_channel = hovered_send_channel;
}

bool IsLineVisibleInTab(const ChatLine& line, ChatTab tab)
{
    const std::wstring kind = NormalizeChatKind(line.kind, line.speaker.empty());
    switch (tab) {
    case ChatTab::Near:
        return kind == L"near";
    case ChatTab::Notifications:
        return kind == L"notification";
    case ChatTab::Commands:
        return kind == L"command";
    case ChatTab::Global:
    default:
        return kind == L"global" || kind == L"notification";
    }
}

ChatTab NextChatTab(ChatTab current, bool backwards)
{
    const auto tabs = VisibleTabs();
    auto it = std::find(tabs.begin(), tabs.end(), current);
    if (it == tabs.end()) {
        return tabs.front();
    }

    const int index = static_cast<int>(std::distance(tabs.begin(), it));
    const int count = static_cast<int>(tabs.size());
    const int next = backwards
        ? (index - 1 + count) % count
        : (index + 1) % count;
    return tabs[static_cast<size_t>(next)];
}

std::wstring DefaultPlayerName()
{
    wchar_t buffer[128]{};
    DWORD size = static_cast<DWORD>(std::size(buffer));
    if (GetUserNameW(buffer, &size) && size > 1) {
        return TrimWide(buffer);
    }
    return L"Player";
}

std::wstring ExtractHexId(std::wstring_view text, size_t start_index)
{
    std::wstring value;
    value.reserve(32);

    for (size_t i = start_index; i < text.size() && value.size() < 32; ++i) {
        const wchar_t c = text[i];
        if (iswxdigit(c)) {
            value.push_back(static_cast<wchar_t>(towupper(c)));
        } else if (!value.empty()) {
            break;
        }
    }

    if (value.size() == 32) {
        return value;
    }
    return {};
}

std::wstring ReadUtf8File(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }

    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return Utf8ToWide(content);
}

std::wstring ExtractJsonStringField(std::wstring_view json, std::wstring_view field_name)
{
    const std::wstring needle = L"\"" + std::wstring(field_name) + L"\"";
    const size_t field_pos = json.find(needle);
    if (field_pos == std::wstring::npos) {
        return {};
    }

    const size_t colon_pos = json.find(L':', field_pos + needle.size());
    if (colon_pos == std::wstring::npos) {
        return {};
    }

    const size_t first_quote = json.find(L'"', colon_pos + 1);
    if (first_quote == std::wstring::npos) {
        return {};
    }

    const size_t second_quote = json.find(L'"', first_quote + 1);
    if (second_quote == std::wstring::npos || second_quote <= first_quote + 1) {
        return {};
    }

    return std::wstring(json.substr(first_quote + 1, second_quote - first_quote - 1));
}

std::filesystem::path FindLatestSaveProfileRoot()
{
    wchar_t buffer[MAX_PATH]{};
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (size == 0 || size >= MAX_PATH) {
        return {};
    }

    const std::filesystem::path save_profiles = std::filesystem::path(buffer) / L"R5" / L"Saved" / L"SaveProfiles";
    if (!std::filesystem::exists(save_profiles)) {
        return {};
    }

    std::filesystem::path best_path;
    std::filesystem::file_time_type best_time{};

    for (const auto& entry : std::filesystem::directory_iterator(save_profiles)) {
        if (!entry.is_directory()) {
            continue;
        }

        const std::wstring name = entry.path().filename().wstring();
        if (name.find(L"_Backups") != std::wstring::npos) {
            continue;
        }

        const auto account_json = entry.path() / L"RocksDB" / L"AccountDescription.json";
        if (!std::filesystem::exists(account_json)) {
            continue;
        }

        std::error_code ec;
        const auto write_time = std::filesystem::last_write_time(account_json, ec);
        if (ec) {
            continue;
        }

        if (best_path.empty() || write_time > best_time) {
            best_path = entry.path();
            best_time = write_time;
        }
    }

    return best_path;
}

std::filesystem::path DefaultClientLogPath()
{
    wchar_t buffer[MAX_PATH]{};
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (size == 0 || size >= MAX_PATH) {
        return {};
    }

    return std::filesystem::path(buffer) / L"R5" / L"Saved" / L"Logs" / L"R5.log";
}

std::wstring DetectAccountId(const std::filesystem::path& profile_root)
{
    const auto json_path = profile_root / L"RocksDB" / L"AccountDescription.json";
    if (!std::filesystem::exists(json_path)) {
        return {};
    }

    return TrimWide(ExtractJsonStringField(ReadUtf8File(json_path), L"AccountId"));
}

std::wstring DetectPlayerIdFromLog()
{
    wchar_t buffer[MAX_PATH]{};
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (size == 0 || size >= MAX_PATH) {
        return {};
    }

    const auto log_path = std::filesystem::path(buffer) / L"R5" / L"Saved" / L"Logs" / L"R5.log";
    const std::wstring log_text = ReadUtf8File(log_path);
    if (log_text.empty()) {
        return {};
    }

    const std::wstring default_player_marker = L"DefaultPlayerId '";
    size_t search_from = 0;
    size_t found_pos = std::wstring::npos;
    while (true) {
        const size_t current = log_text.find(default_player_marker, search_from);
        if (current == std::wstring::npos) {
            break;
        }
        found_pos = current;
        search_from = current + default_player_marker.size();
    }
    if (found_pos != std::wstring::npos) {
        return ExtractHexId(log_text, found_pos + default_player_marker.size());
    }

    const std::wstring player_marker = L"PlayerId ";
    search_from = 0;
    found_pos = std::wstring::npos;
    while (true) {
        const size_t current = log_text.find(player_marker, search_from);
        if (current == std::wstring::npos) {
            break;
        }
        found_pos = current;
        search_from = current + player_marker.size();
    }
    if (found_pos != std::wstring::npos) {
        return ExtractHexId(log_text, found_pos + player_marker.size());
    }

    return {};
}

std::wstring DetectBlPlayerSessionIdFromLog()
{
    wchar_t buffer[MAX_PATH]{};
    const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (size == 0 || size >= MAX_PATH) {
        return {};
    }

    const auto log_path = std::filesystem::path(buffer) / L"R5" / L"Saved" / L"Logs" / L"R5.log";
    const std::wstring log_text = ReadUtf8File(log_path);
    if (log_text.empty()) {
        return {};
    }

    static constexpr std::wstring_view patterns[] = {
        L"BLPlayerSessionId '",
        L"BLPlayerSessionId ",
        L"?BLPlayerSessionId=",
    };

    size_t found_pos = std::wstring::npos;
    size_t found_size = 0;
    for (const auto& pattern : patterns) {
        size_t search_from = 0;
        while (true) {
            const size_t current = log_text.find(pattern, search_from);
            if (current == std::wstring::npos) {
                break;
            }
            found_pos = current + pattern.size();
            found_size = pattern.size();
            search_from = current + pattern.size();
        }
        if (found_pos != std::wstring::npos && found_size == pattern.size()) {
            // keep scanning other patterns too; latest overall occurrence wins below
        }
    }

    size_t latest_absolute = std::wstring::npos;
    size_t latest_start = 0;
    for (const auto& pattern : patterns) {
        size_t search_from = 0;
        while (true) {
            const size_t current = log_text.find(pattern, search_from);
            if (current == std::wstring::npos) {
                break;
            }
            if (latest_absolute == std::wstring::npos || current > latest_absolute) {
                latest_absolute = current;
                latest_start = current + pattern.size();
            }
            search_from = current + pattern.size();
        }
    }

    if (latest_absolute == std::wstring::npos) {
        return {};
    }

    return ExtractHexId(log_text, latest_start);
}

std::filesystem::path DetectPlayerDataDir(const std::filesystem::path& profile_root, std::wstring_view player_id)
{
    const auto players_root = profile_root / L"RocksDB" / L"0.10.0" / L"Players";
    if (!std::filesystem::exists(players_root)) {
        return {};
    }

    if (!player_id.empty()) {
        const auto candidate = players_root / std::wstring(player_id);
        if (std::filesystem::exists(candidate)) {
            return candidate;
        }
    }

    std::filesystem::path best_path;
    std::filesystem::file_time_type best_time{};

    for (const auto& entry : std::filesystem::directory_iterator(players_root)) {
        if (!entry.is_directory()) {
            continue;
        }

        std::error_code ec;
        const auto write_time = std::filesystem::last_write_time(entry.path(), ec);
        if (ec) {
            continue;
        }

        if (best_path.empty() || write_time > best_time) {
            best_path = entry.path();
            best_time = write_time;
        }
    }

    return best_path;
}

bool IsPlausiblePlayerName(const std::wstring& candidate)
{
    const std::wstring value = TrimWide(candidate);
    if (value.size() < 2 || value.size() > 48) {
        return false;
    }

    bool has_letter = false;
    for (const wchar_t c : value) {
        if (c == L'\\' || c == L'/' || c == L'\r' || c == L'\n' || c == L'\t') {
            return false;
        }
        if (iswalpha(c)) {
            has_letter = true;
        }
    }

    return has_letter;
}

std::wstring DetectPlayerName(const std::filesystem::path& player_dir)
{
    if (player_dir.empty() || !std::filesystem::exists(player_dir)) {
        return {};
    }

    std::vector<std::filesystem::directory_entry> candidates;
    for (const auto& entry : std::filesystem::directory_iterator(player_dir)) {
        if (!entry.is_regular_file()) {
            continue;
        }

        const auto extension = ToLowerWide(entry.path().extension().wstring());
        if (extension == L".sst" || extension == L".blob") {
            candidates.push_back(entry);
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const auto& lhs, const auto& rhs) {
        std::error_code lhs_ec;
        std::error_code rhs_ec;
        const auto lhs_time = std::filesystem::last_write_time(lhs.path(), lhs_ec);
        const auto rhs_time = std::filesystem::last_write_time(rhs.path(), rhs_ec);
        if (lhs_ec || rhs_ec) {
            return lhs.path().filename().wstring() > rhs.path().filename().wstring();
        }
        return lhs_time > rhs_time;
    });

    constexpr std::string_view marker = "PlayerName";

    for (const auto& entry : candidates) {
        std::ifstream file(entry.path(), std::ios::binary);
        if (!file) {
            continue;
        }

        std::string raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        size_t search_from = 0;
        while (true) {
            const size_t pos = raw.find(marker, search_from);
            if (pos == std::string::npos) {
                break;
            }

            size_t begin = pos + marker.size();
            while (begin < raw.size() && static_cast<unsigned char>(raw[begin]) < 32) {
                ++begin;
            }

            size_t end = begin;
            while (end < raw.size()) {
                const unsigned char c = static_cast<unsigned char>(raw[end]);
                if (c == 0 || c < 32) {
                    break;
                }
                ++end;
            }

            if (end > begin) {
                const std::wstring candidate = TrimWide(Utf8ToWide(std::string_view(raw.data() + begin, end - begin)));
                if (IsPlausiblePlayerName(candidate)) {
                    return candidate;
                }
            }

            search_from = pos + marker.size();
        }
    }

    return {};
}

void ResolveLocalWindroseIdentity()
{
    const auto profile_root = FindLatestSaveProfileRoot();
    if (profile_root.empty()) {
        return;
    }

    g_account_id = DetectAccountId(profile_root);
    g_player_id = DetectPlayerIdFromLog();
    g_bl_player_session_id = DetectBlPlayerSessionIdFromLog();

    const auto player_dir = DetectPlayerDataDir(profile_root, g_player_id);
    if (g_player_id.empty() && !player_dir.empty()) {
        g_player_id = player_dir.filename().wstring();
    }

    const std::wstring detected_player_name = DetectPlayerName(player_dir);
    if (!detected_player_name.empty()) {
        g_player_name = detected_player_name;
    }
}

std::wstring EffectivePlayerName()
{
    if (!TrimWide(g_player_name).empty()) {
        return TrimWide(g_player_name);
    }
    if (!g_account_id.empty()) {
        return L"Player-" + g_account_id.substr(0, std::min<size_t>(8, g_account_id.size()));
    }
    return DefaultPlayerName();
}

void ResolveClientLogFile()
{
    g_client_log_path = DefaultClientLogPath();
    std::error_code ec;
    if (!g_client_log_path.empty() && std::filesystem::exists(g_client_log_path, ec) && !ec) {
        g_client_log_offset = std::filesystem::file_size(g_client_log_path, ec);
        if (ec) {
            g_client_log_offset = 0;
        }
    } else {
        g_client_log_offset = 0;
    }
}

bool DetectReadyToPlayFromCurrentLog()
{
    if (g_client_log_path.empty()) {
        return false;
    }

    const std::wstring log_text = ReadUtf8File(g_client_log_path);
    if (log_text.empty()) {
        return false;
    }

    return EvaluateChatReadyChunk(log_text, false);
}

void RefreshRuntimeSessionFromChunk(std::wstring_view chunk)
{
    static constexpr std::wstring_view patterns[] = {
        L"BLPlayerSessionId '",
        L"BLPlayerSessionId ",
        L"?BLPlayerSessionId=",
    };

    size_t latest_absolute = std::wstring::npos;
    size_t latest_start = 0;
    for (const auto& pattern : patterns) {
        size_t search_from = 0;
        while (true) {
            const size_t current = chunk.find(pattern, search_from);
            if (current == std::wstring::npos) {
                break;
            }
            if (latest_absolute == std::wstring::npos || current > latest_absolute) {
                latest_absolute = current;
                latest_start = current + pattern.size();
            }
            search_from = current + pattern.size();
        }
    }

    if (latest_absolute != std::wstring::npos) {
        const std::wstring session_id = ExtractHexId(chunk, latest_start);
        if (!session_id.empty() && session_id != g_bl_player_session_id) {
            g_bl_player_session_id = session_id;
            g_verified_bl_player_session_id.clear();
            g_chat_ready = false;
            g_join_announcement_pending = false;
            g_join_announcement_sent = false;
            g_force_access_refresh = true;
            Log(L"HTTP chat BLPlayerSessionId: " + g_bl_player_session_id);
        }
    }
}

bool ContainsPattern(std::wstring_view text, std::wstring_view pattern)
{
    return text.find(pattern) != std::wstring::npos;
}

bool EvaluateChatReadyChunk(std::wstring_view chunk, bool current_state)
{
    static constexpr std::wstring_view ready_patterns[] = {
        L"Client. Change state WaitingForIslandAndLocalAccountId => ReadyToPlay",
        L"UR5DataKeeperForClient::CheckIsReadyToPlay         DataKeeper is ready to play",
        L"Hide loading screen. CurrentReason LoadingScreen.Reason.DataKeeper.ReadyToPlay"
    };

    static constexpr std::wstring_view not_ready_patterns[] = {
        L"Client. Change state ReadyToPlay => VerifyingCoopConnection",
        L"Client. Change state ReadyToPlay => LoadingTransitionMap",
        L"Client. Change state ReadyToPlay => SentFarewell",
        L"ClientLocalAccount. Change state ReadyToPlay => Disconnected",
        L"Client. Change state ReadyToPlay => Disconnected"
    };

    size_t latest_ready = std::wstring::npos;
    size_t latest_not_ready = std::wstring::npos;

    for (const auto& pattern : ready_patterns) {
        size_t pos = chunk.find(pattern);
        while (pos != std::wstring::npos) {
            latest_ready = pos;
            pos = chunk.find(pattern, pos + pattern.size());
        }
    }

    for (const auto& pattern : not_ready_patterns) {
        size_t pos = chunk.find(pattern);
        while (pos != std::wstring::npos) {
            latest_not_ready = pos;
            pos = chunk.find(pattern, pos + pattern.size());
        }
    }

    if (latest_ready == std::wstring::npos && latest_not_ready == std::wstring::npos) {
        return current_state;
    }

    if (latest_ready == std::wstring::npos) {
        return false;
    }

    if (latest_not_ready == std::wstring::npos) {
        return true;
    }

    return latest_ready > latest_not_ready;
}

bool ChunkContainsExplicitDisconnect(std::wstring_view chunk)
{
    static constexpr std::wstring_view disconnect_patterns[] = {
        L"Client. Change state ReadyToPlay => SentFarewell",
        L"ClientLocalAccount. Change state ReadyToPlay => Disconnected",
        L"Client. Change state ReadyToPlay => Disconnected",
        L"Close requested. Disconnect local account.",
        L"Send farewell"
    };

    for (const auto& pattern : disconnect_patterns) {
        if (ContainsPattern(chunk, pattern)) {
            return true;
        }
    }

    return false;
}

void RefreshChatReadyState()
{
    if (g_client_log_path.empty()) {
        return;
    }

    std::error_code ec;
    if (!std::filesystem::exists(g_client_log_path, ec) || ec) {
        return;
    }

    const std::uintmax_t file_size = std::filesystem::file_size(g_client_log_path, ec);
    if (ec) {
        return;
    }

    if (file_size < g_client_log_offset) {
        g_client_log_offset = 0;
        g_chat_ready = false;
        g_local_client_ready = false;
        g_join_announcement_pending = false;
        g_join_announcement_sent = false;
        g_bl_player_session_id.clear();
        g_verified_bl_player_session_id.clear();
        g_force_access_refresh = false;
    }

    if (file_size == g_client_log_offset) {
        return;
    }

    const std::uintmax_t bytes_to_read = file_size - g_client_log_offset;
    std::ifstream file(g_client_log_path, std::ios::binary);
    if (!file) {
        return;
    }

    file.seekg(static_cast<std::streamoff>(g_client_log_offset), std::ios::beg);
    std::string raw(static_cast<size_t>(bytes_to_read), '\0');
    file.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    raw.resize(static_cast<size_t>(file.gcount()));
    g_client_log_offset = file_size;

    if (raw.empty()) {
        return;
    }

    const std::wstring chunk = Utf8ToWide(raw);
    RefreshRuntimeSessionFromChunk(chunk);

    const bool was_ready = g_chat_ready.load();
    const bool was_local_ready = g_local_client_ready.load();
    const bool local_ready = EvaluateChatReadyChunk(chunk, was_local_ready);
    const bool local_ready_became_true = local_ready && !was_local_ready;
    const bool explicit_disconnect = ChunkContainsExplicitDisconnect(chunk);
    g_local_client_ready = local_ready;

    if (g_http_transport) {
        const bool has_runtime_session = !TrimWide(g_bl_player_session_id).empty();
        const bool has_verified_session = local_ready &&
            has_runtime_session &&
            g_bl_player_session_id == g_verified_bl_player_session_id;
        const bool is_ready = has_verified_session;
        if (!local_ready) {
            g_chat_ready = false;
            g_verified_bl_player_session_id.clear();
            g_join_announcement_pending = false;
            g_join_announcement_sent = false;
            g_force_access_refresh = false;
            if (was_ready || explicit_disconnect) {
                Log(L"chat access disabled while client is not ready");
            }
            ResetInputState();
            return;
        }

        if (local_ready_became_true && has_runtime_session) {
            g_force_access_refresh = true;
        }

        g_chat_ready = is_ready;
        if (is_ready) {
            g_force_access_refresh = false;
            if (!was_ready) {
                Log(L"chat access ready from server");
            }
            return;
        }

        if (local_ready_became_true && has_runtime_session) {
            Log(L"chat access pending server verification");
        }
    } else {
        const bool is_ready = local_ready;
        if (is_ready == was_ready) {
            return;
        }

        g_chat_ready = is_ready;
        if (is_ready) {
            g_join_announcement_pending = true;
            Log(L"chat access ready after client login");
            return;
        }

        g_join_announcement_pending = false;
        g_join_announcement_sent = false;
        if (g_http_transport) {
            g_bl_player_session_id.clear();
        }
        Log(L"chat access disabled while client is not ready");
    }
    ResetInputState();
}

bool LoadClientConfigFile(const std::filesystem::path& path)
{
    std::wifstream file(path);
    if (!file) {
        return false;
    }

    std::optional<std::wstring> server_url;
    std::optional<std::wstring> server_ip;
    std::wstring port = L"8765";

    std::wstring line;
    while (std::getline(file, line)) {
        line = TrimWide(line);
        if (line.empty() || line[0] == L';' || line[0] == L'#' || line[0] == L'[') {
            continue;
        }

        const size_t equals = line.find(L'=');
        if (equals == std::wstring::npos) {
            continue;
        }

        const std::wstring key = ToLowerWide(TrimWide(line.substr(0, equals)));
        const std::wstring value = TrimWide(line.substr(equals + 1));
        if (value.empty()) {
            continue;
        }

        if (key == L"serverurl" || key == L"server_url" || key == L"bridgeurl" || key == L"bridge_url") {
            server_url = value;
        } else if (key == L"serverip" || key == L"server_ip" || key == L"host") {
            server_ip = value;
        } else if (key == L"port" || key == L"chatport" || key == L"chat_port") {
            port = value;
        } else if (key == L"playername" || key == L"player_name" || key == L"name") {
            g_player_name = value;
        }
    }

    if (server_url && !server_url->empty()) {
        g_server_url = *server_url;
    } else if (server_ip && !server_ip->empty()) {
        g_server_url = L"http://" + *server_ip + L":" + port;
    }

    return !g_server_url.empty();
}

void ParseHttpCommandLine()
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return;
    }

    for (int i = 1; i + 1 < argc; ++i) {
        if (_wcsicmp(argv[i], L"--server-url") == 0 || _wcsicmp(argv[i], L"--bridge") == 0) {
            g_server_url = TrimWide(argv[i + 1]);
        } else if (_wcsicmp(argv[i], L"--player-name") == 0) {
            g_player_name = TrimWide(argv[i + 1]);
        }
    }

    LocalFree(argv);
}

void ResolveHttpTransportConfig()
{
    g_player_name.clear();
    g_account_id.clear();
    g_player_id.clear();
    g_bl_player_session_id.clear();

    ResolveLocalWindroseIdentity();

    const std::filesystem::path dir = ModuleDir();
    LoadClientConfigFile(dir / L"WRChat_Client.ini") ||
        LoadClientConfigFile(dir / L"WRCompanion_Config.ini");

    ParseHttpCommandLine();
    g_player_name = EffectivePlayerName();
    g_http_transport = !g_server_url.empty();
    if (g_http_transport) {
        g_local_client_ready = DetectReadyToPlayFromCurrentLog();
        g_chat_ready = false;
        g_verified_bl_player_session_id.clear();
        g_join_announcement_pending = false;
        g_join_announcement_sent = false;
        g_force_access_refresh = g_local_client_ready.load() && !TrimWide(g_bl_player_session_id).empty();
    }
    if (g_http_transport) {
        Log(L"HTTP chat transport enabled: " + g_server_url);
        Log(L"HTTP chat speaker: " + g_player_name);
        if (!g_account_id.empty()) {
            Log(L"HTTP chat AccountId: " + g_account_id);
        }
        if (!g_player_id.empty()) {
            Log(L"HTTP chat PlayerId: " + g_player_id);
        }
        if (!g_bl_player_session_id.empty()) {
            Log(L"HTTP chat BLPlayerSessionId: " + g_bl_player_session_id);
        }
    }
}

std::wstring UrlEncode(std::wstring_view text)
{
    static constexpr wchar_t hex[] = L"0123456789ABCDEF";
    const std::string utf8 = WideToUtf8(text);

    std::wstring out;
    for (const unsigned char c : utf8) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<wchar_t>(c));
        } else if (c == ' ') {
            out += L"%20";
        } else {
            out.push_back(L'%');
            out.push_back(hex[(c >> 4) & 0x0F]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

bool SplitBaseUrl(const std::wstring& url, INTERNET_PORT& port, std::wstring& host, std::wstring& base_path)
{
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);

    wchar_t host_buffer[256]{};
    wchar_t path_buffer[512]{};
    components.lpszHostName = host_buffer;
    components.dwHostNameLength = static_cast<DWORD>(std::size(host_buffer));
    components.lpszUrlPath = path_buffer;
    components.dwUrlPathLength = static_cast<DWORD>(std::size(path_buffer));

    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components)) {
        return false;
    }

    host.assign(components.lpszHostName, components.dwHostNameLength);
    base_path.assign(components.lpszUrlPath, components.dwUrlPathLength);
    if (base_path.empty()) {
        base_path = L"/";
    }
    port = components.nPort;
    return components.nScheme == INTERNET_SCHEME_HTTP;
}

bool HttpGet(const std::wstring& path, std::wstring& response_text)
{
    if (!g_http_transport) {
        return false;
    }

    INTERNET_PORT port = 0;
    std::wstring host;
    std::wstring base_path;
    if (!SplitBaseUrl(g_server_url, port, host, base_path)) {
        response_text = L"invalid server URL";
        return false;
    }

    std::wstring request_path = base_path;
    if (!request_path.empty() && request_path.back() == L'/') {
        request_path.pop_back();
    }
    request_path += path;

    HINTERNET session = WinHttpOpen(L"WindroseChatOverlay/0.4", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        return false;
    }

    WinHttpSetTimeouts(session, 100, 200, 200, 200);

    HINTERNET connection = WinHttpConnect(session, host.c_str(), port, 0);
    if (!connection) {
        WinHttpCloseHandle(session);
        return false;
    }

    HINTERNET request = WinHttpOpenRequest(connection, L"GET", request_path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!request) {
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return false;
    }

    bool ok = false;
    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        if (!WinHttpQueryHeaders(request,
                                 WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX,
                                 &status_code,
                                 &status_size,
                                 WINHTTP_NO_HEADER_INDEX)) {
            status_code = 0;
        }
        std::string body;
        for (;;) {
            DWORD available = 0;
            if (!WinHttpQueryDataAvailable(request, &available)) {
                break;
            }
            if (available == 0) {
                ok = (status_code >= 200 && status_code < 300);
                break;
            }

            std::vector<char> buffer(static_cast<size_t>(available));
            DWORD downloaded = 0;
            if (!WinHttpReadData(request, buffer.data(), available, &downloaded)) {
                break;
            }
            body.append(buffer.data(), buffer.data() + downloaded);
        }
        response_text = Utf8ToWide(body);
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return ok;
}

enum class AccessQueryResult
{
    Unavailable = 0,
    NotReady = 1,
    Ready = 2,
};

AccessQueryResult QueryServerChatAccess()
{
    if (!g_http_transport || g_account_id.empty() || g_bl_player_session_id.empty()) {
        return AccessQueryResult::Unavailable;
    }

    std::wstring response;
    std::wstring path = L"/v1/chat/access?accountId=" + UrlEncode(g_account_id);
    if (!g_player_id.empty()) {
        path += L"&playerId=" + UrlEncode(g_player_id);
    }
    path += L"&sessionId=" + UrlEncode(g_bl_player_session_id);

    if (!HttpGet(path, response)) {
        return AccessQueryResult::Unavailable;
    }

    if (response.find(L"\"ready\":true") != std::wstring::npos) {
        return AccessQueryResult::Ready;
    }

    return AccessQueryResult::NotReady;
}

AccessQueryResult RefreshServerChatAccessState()
{
    if (!g_http_transport) {
        return AccessQueryResult::Unavailable;
    }

    if (!g_local_client_ready.load()) {
        return AccessQueryResult::NotReady;
    }

    if (g_account_id.empty() || TrimWide(g_bl_player_session_id).empty()) {
        return AccessQueryResult::Unavailable;
    }

    if (!g_force_access_refresh.load() &&
        g_chat_ready.load() &&
        g_verified_bl_player_session_id == g_bl_player_session_id) {
        return AccessQueryResult::Ready;
    }

    const auto result = QueryServerChatAccess();
    if (result == AccessQueryResult::Ready) {
        g_verified_bl_player_session_id = g_bl_player_session_id;
        g_chat_ready = true;
        g_force_access_refresh = false;
        Log(L"chat access ready from server");
    } else if (result == AccessQueryResult::NotReady) {
        g_chat_ready = false;
    }

    return result;
}

std::wstring UnescapeField(std::wstring_view value)
{
    std::wstring out;
    out.reserve(value.size());

    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == L'\\' && i + 1 < value.size()) {
            const wchar_t next = value[++i];
            if (next == L't') {
                out.push_back(L'\t');
            } else if (next == L'n' || next == L'r') {
                out.push_back(L' ');
            } else {
                out.push_back(next);
            }
        } else {
            out.push_back(value[i]);
        }
    }

    return out;
}

ChatViewData BuildChatView(bool include_history, int scroll_lines, ChatTab active_tab)
{
    ChatViewData view{};
    view.visible_capacity = include_history ? static_cast<size_t>(kMaxInputHistoryLines) : static_cast<size_t>(kMaxLines);

    if (g_http_transport) {
        const std::time_t now = std::time(nullptr);
        std::vector<ChatLine> lines;

        {
            std::lock_guard lock(g_remote_mutex);
            for (const auto& entry : g_remote_lines) {
        if ((include_history || now - entry.timestamp <= kMessageSeconds) && IsLineVisibleInTab(entry.line, active_tab)) {
            lines.push_back(entry.line);
        }
            }
        }

        view.total_lines = lines.size();
        if (lines.size() > view.visible_capacity) {
            const size_t max_scroll = lines.size() - view.visible_capacity;
            const size_t scroll = std::min(max_scroll, static_cast<size_t>(std::max(0, scroll_lines)));
            const size_t end_index = lines.size() - scroll;
            const size_t start_index = end_index - view.visible_capacity;
            view.start_index = start_index;
            view.end_index = end_index;
            view.visible_lines = std::vector<ChatLine>(lines.begin() + static_cast<std::ptrdiff_t>(start_index),
                                                       lines.begin() + static_cast<std::ptrdiff_t>(end_index));
            return view;
        }

        view.start_index = 0;
        view.end_index = lines.size();
        view.visible_lines = std::move(lines);
        return view;
    }

    std::ifstream file(g_chat_file, std::ios::binary);
    if (!file) {
        return view;
    }

    const std::time_t now = std::time(nullptr);
    std::vector<ChatLine> lines;
    std::string raw;

    while (std::getline(file, raw)) {
        raw = TrimLine(std::move(raw));
        if (raw.empty()) {
            continue;
        }

        std::string text = raw;
        std::time_t timestamp = now;

        const size_t tab = raw.find('\t');
        if (tab != std::string::npos) {
            try {
                timestamp = static_cast<std::time_t>(std::stoll(raw.substr(0, tab)));
                text = raw.substr(tab + 1);
            } catch (...) {
                text = raw.substr(tab + 1);
            }
        }

        ChatLine parsed = ParseChatLine(std::move(text));
        parsed.timestamp = timestamp;
        if ((include_history || now - timestamp <= kMessageSeconds) && IsLineVisibleInTab(parsed, active_tab)) {
            lines.push_back(std::move(parsed));
        }
    }

    view.total_lines = lines.size();
    if (lines.size() > view.visible_capacity) {
        const size_t max_scroll = lines.size() - view.visible_capacity;
        const size_t scroll = std::min(max_scroll, static_cast<size_t>(std::max(0, scroll_lines)));
        const size_t end_index = lines.size() - scroll;
        const size_t start_index = end_index - view.visible_capacity;
        view.start_index = start_index;
        view.end_index = end_index;
        view.visible_lines = std::vector<ChatLine>(lines.begin() + static_cast<std::ptrdiff_t>(start_index),
                                                   lines.begin() + static_cast<std::ptrdiff_t>(end_index));
        return view;
    }

    view.start_index = 0;
    view.end_index = lines.size();
    view.visible_lines = std::move(lines);
    return view;
}

bool FetchRemoteChatFeed()
{
    if (!g_http_transport || g_account_id.empty() || g_bl_player_session_id.empty()) {
        return false;
    }

    std::wstring response;
    std::wstring path = L"/v1/chat/feed?since=" + std::to_wstring(g_last_remote_id);
    path += L"&accountId=" + UrlEncode(g_account_id);
    path += L"&sessionId=" + UrlEncode(g_bl_player_session_id);
    if (!HttpGet(path, response)) {
        if (response.find(L"invalid session") != std::wstring::npos) {
            g_verified_bl_player_session_id.clear();
            g_chat_ready = false;
            g_force_access_refresh = g_local_client_ready.load() && !TrimWide(g_bl_player_session_id).empty();
            Log(L"chat access blocked by server");
        }
        return false;
    }

    std::wstringstream stream(response);
    std::wstring line;
    std::vector<RemoteChatLine> received;

    while (std::getline(stream, line)) {
        line = TrimWide(line);
        if (line.empty()) {
            continue;
        }

        std::vector<std::wstring> parts;
        size_t cursor = 0;
        while (cursor <= line.size()) {
            const size_t tab = line.find(L'\t', cursor);
            if (tab == std::wstring::npos) {
                parts.push_back(line.substr(cursor));
                break;
            }
            parts.push_back(line.substr(cursor, tab - cursor));
            cursor = tab + 1;
        }

        if (parts.size() < 4) {
            continue;
        }

        try {
            RemoteChatLine entry{};
            entry.id = std::stoull(parts[0]);
            entry.timestamp = static_cast<std::time_t>(std::stoll(parts[1]));
            entry.line.speaker = UnescapeField(parts[2]);
            entry.line.message = UnescapeField(parts[3]);
            entry.line.timestamp = entry.timestamp;
            if (parts.size() >= 5) {
                entry.line.kind = NormalizeChatKind(UnescapeField(parts[4]), entry.line.speaker.empty());
            } else {
                entry.line.kind = NormalizeChatKind({}, entry.line.speaker.empty());
            }
            received.push_back(std::move(entry));
        } catch (...) {
        }
    }

    if (received.empty()) {
        return true;
    }

    std::lock_guard lock(g_remote_mutex);
    for (const auto& entry : received) {
        if (entry.id <= g_last_remote_id) {
            continue;
        }
        g_last_remote_id = entry.id;
        g_remote_lines.push_back(entry);
    }

    while (g_remote_lines.size() > 200) {
        g_remote_lines.erase(g_remote_lines.begin());
    }

    return true;
}

void BuildKeyboardState(BYTE keyboard_state[256], DWORD vk_code)
{
    std::fill(keyboard_state, keyboard_state + 256, static_cast<BYTE>(0));

    auto set_pressed = [&](int vk, bool pressed) {
        if (pressed) {
            keyboard_state[vk] |= 0x80;
        }
    };

    set_pressed(VK_SHIFT, g_shift_down);
    set_pressed(VK_LSHIFT, g_shift_down);
    set_pressed(VK_RSHIFT, g_shift_down);
    set_pressed(VK_CONTROL, g_control_down);
    set_pressed(VK_LCONTROL, g_control_down);
    set_pressed(VK_RCONTROL, g_control_down);
    set_pressed(VK_MENU, g_alt_down);
    set_pressed(VK_LMENU, g_alt_down);
    set_pressed(VK_RMENU, g_alt_down);

    if (vk_code < 256) {
        keyboard_state[vk_code] |= 0x80;
    }

    if (g_caps_lock_on) {
        keyboard_state[VK_CAPITAL] |= 0x01;
    }
}

bool IsShiftKey(DWORD vk_code)
{
    return vk_code == VK_SHIFT || vk_code == VK_LSHIFT || vk_code == VK_RSHIFT;
}

bool IsControlKey(DWORD vk_code)
{
    return vk_code == VK_CONTROL || vk_code == VK_LCONTROL || vk_code == VK_RCONTROL;
}

bool IsAltKey(DWORD vk_code)
{
    return vk_code == VK_MENU || vk_code == VK_LMENU || vk_code == VK_RMENU;
}

void UpdateModifierState(DWORD vk_code, bool is_down)
{
    if (IsShiftKey(vk_code)) {
        g_shift_down = is_down;
        return;
    }

    if (IsControlKey(vk_code)) {
        g_control_down = is_down;
        return;
    }

    if (IsAltKey(vk_code)) {
        g_alt_down = is_down;
        return;
    }

    if (vk_code == VK_CAPITAL && is_down) {
        g_caps_lock_on = !g_caps_lock_on;
    }
}

bool SendOutgoingMessage(const std::wstring& text, bool system_message = false)
{
    std::string utf8 = WideToUtf8(text);
    if (utf8.empty()) {
        return false;
    }

    while (!utf8.empty() && (utf8.back() == '\r' || utf8.back() == '\n' || utf8.back() == '\t')) {
        utf8.pop_back();
    }

    if (utf8.empty()) {
        return false;
    }

    if (g_http_transport) {
        if (g_account_id.empty() || g_bl_player_session_id.empty()) {
            Log(L"HTTP chat send blocked: missing active session");
            return false;
        }
        std::wstring response;
        std::wstring path = L"/v1/chat/send?message=" + UrlEncode(text);
        if (!system_message) {
            path += L"&speaker=" + UrlEncode(EffectivePlayerName());
            if constexpr (kEnableNearChat) {
                if (g_send_channel == SendChannel::Near) {
                    path += L"&channel=near";
                }
            }
        } else {
            path += L"&system=1";
        }
        if (!g_account_id.empty()) {
            path += L"&accountId=" + UrlEncode(g_account_id);
        }
        if (!g_player_id.empty()) {
            path += L"&playerId=" + UrlEncode(g_player_id);
        }
        path += L"&sessionId=" + UrlEncode(g_bl_player_session_id);
        const bool ok = HttpGet(path, response);
        if (!ok) {
            if (response.find(L"invalid session") != std::wstring::npos) {
                g_verified_bl_player_session_id.clear();
                g_chat_ready = false;
                g_force_access_refresh = g_local_client_ready.load() && !TrimWide(g_bl_player_session_id).empty();
                Log(L"chat access blocked by server");
            }
            Log(L"HTTP chat send failed: " + response);
            return false;
        }
        FetchRemoteChatFeed();
        return true;
    }

    if (!WaitNamedPipeW(g_pipe_name.c_str(), 200)) {
        Log(L"chat input pipe is not available");
        return false;
    }

    HANDLE pipe = CreateFileW(
        g_pipe_name.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    if (pipe == INVALID_HANDLE_VALUE) {
        Log(L"failed to open chat input pipe");
        return false;
    }

    DWORD bytes_written = 0;
    const BOOL ok = WriteFile(
        pipe,
        utf8.data(),
        static_cast<DWORD>(utf8.size()),
        &bytes_written,
        nullptr);

    CloseHandle(pipe);
    return ok && bytes_written == utf8.size();
}

void AppendMentionToInput(std::wstring_view speaker)
{
    const std::wstring trimmed = TrimWide(std::wstring(speaker));
    if (trimmed.empty()) {
        return;
    }

    std::lock_guard lock(g_input_mutex);
    if (!g_input_active) {
        return;
    }

    std::wstring mention = L"@" + trimmed;
    if (!g_input_text.empty() && !iswspace(g_input_text.back())) {
        g_input_text.push_back(L' ');
    }
    if (g_input_text.find(mention) == std::wstring::npos) {
        g_input_text += mention;
        g_input_text.push_back(L' ');
    }
}

bool ProcessPathEndsWith(HWND hwnd, std::wstring_view suffix)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) {
        return false;
    }

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        return false;
    }

    wchar_t path[MAX_PATH]{};
    DWORD size = MAX_PATH;
    bool result = false;
    if (QueryFullProcessImageNameW(process, 0, path, &size)) {
        std::wstring value(path, size);
        std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        std::wstring wanted(suffix);
        std::transform(wanted.begin(), wanted.end(), wanted.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        result = value.ends_with(wanted);
    }

    CloseHandle(process);
    return result;
}

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM param)
{
    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }

    if (ProcessPathEndsWith(hwnd, L"Windrose-Win64-Shipping.exe")) {
        *reinterpret_cast<HWND*>(param) = hwnd;
        return FALSE;
    }

    return TRUE;
}

HWND FindGameWindow()
{
    HWND hwnd = nullptr;
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&hwnd));
    return hwnd;
}

bool ParseTargetPid()
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return false;
    }

    bool parsed = false;
    for (int i = 1; i + 1 < argc; ++i) {
        if (_wcsicmp(argv[i], L"--pid") == 0) {
            wchar_t* end = nullptr;
            unsigned long value = wcstoul(argv[i + 1], &end, 10);
            if (end && *end == L'\0' && value > 0) {
                g_target_pid = static_cast<DWORD>(value);
                parsed = true;
            }
            break;
        }
    }

    LocalFree(argv);
    return parsed;
}

bool ParsePipeName()
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return false;
    }

    bool parsed = false;
    for (int i = 1; i + 1 < argc; ++i) {
        if (_wcsicmp(argv[i], L"--pipe") == 0) {
            g_pipe_name = argv[i + 1];
            parsed = true;
            break;
        }
    }

    LocalFree(argv);
    return parsed;
}

bool AttachTargetProcess(DWORD pid)
{
    if (g_target_process) {
        CloseHandle(g_target_process);
        g_target_process = nullptr;
    }

    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        return false;
    }

    g_target_process = process;
    g_target_pid = pid;
    return true;
}

bool AttachTargetProcessFromWindow(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) {
        return false;
    }

    return AttachTargetProcess(pid);
}

bool IsTargetProcessAlive()
{
    if (!g_target_process) {
        return false;
    }

    return WaitForSingleObject(g_target_process, 0) == WAIT_TIMEOUT;
}

void EnsureMouseHookInstalled()
{
    if (g_mouse_hook || !g_instance) {
        return;
    }

    g_mouse_hook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, g_instance, 0);
    if (!g_mouse_hook) {
        Log(L"failed to install mouse hook");
    }
}

void EnsureKeyboardHookInstalled()
{
    if (g_keyboard_hook || !kEnableChatInput) {
        return;
    }

    g_keyboard_hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, g_instance, 0);
    if (!g_keyboard_hook) {
        Log(L"failed to install keyboard hook");
    }
}

void RemoveKeyboardHook()
{
    if (!g_keyboard_hook) {
        return;
    }

    UnhookWindowsHookEx(g_keyboard_hook);
    g_keyboard_hook = nullptr;
}

void RemoveMouseHook()
{
    if (!g_mouse_hook) {
        return;
    }

    UnhookWindowsHookEx(g_mouse_hook);
    g_mouse_hook = nullptr;
}

void ResetInputState()
{
    std::lock_guard lock(g_input_mutex);
    g_input_active = false;
    g_input_text.clear();
    g_history_scroll_lines = 0;
    g_shift_down = false;
    g_control_down = false;
    g_alt_down = false;
    RemoveMouseHook();
}

void FillRectAlpha(uint32_t* pixels, int stride, const RECT& rect, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    for (int y = rect.top; y < rect.bottom; ++y) {
        for (int x = rect.left; x < rect.right; ++x) {
            pixels[y * stride + x] =
                (static_cast<uint32_t>(a) << 24) |
                (static_cast<uint32_t>(r) << 16) |
                (static_cast<uint32_t>(g) << 8) |
                static_cast<uint32_t>(b);
        }
    }
}

void FillRoundRectAlpha(uint32_t* pixels, int stride, const RECT& rect, int radius, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    const int radius_sq = radius * radius;
    for (int y = rect.top; y < rect.bottom; ++y) {
        for (int x = rect.left; x < rect.right; ++x) {
            int dx = 0;
            int dy = 0;

            if (x < rect.left + radius) {
                dx = rect.left + radius - x;
            } else if (x >= rect.right - radius) {
                dx = x - (rect.right - radius - 1);
            }

            if (y < rect.top + radius) {
                dy = rect.top + radius - y;
            } else if (y >= rect.bottom - radius) {
                dy = y - (rect.bottom - radius - 1);
            }

            if (dx > 0 && dy > 0 && dx * dx + dy * dy > radius_sq) {
                continue;
            }

            pixels[y * stride + x] =
                (static_cast<uint32_t>(a) << 24) |
                (static_cast<uint32_t>(r) << 16) |
                (static_cast<uint32_t>(g) << 8) |
                static_cast<uint32_t>(b);
        }
    }
}

void RepairTextAlpha(uint32_t* pixels, int count)
{
    for (int i = 0; i < count; ++i) {
        const uint32_t rgb = pixels[i] & 0x00ffffffu;
        const uint8_t alpha = static_cast<uint8_t>(pixels[i] >> 24);
        if (rgb != 0 && alpha == 0) {
            pixels[i] |= 0xff000000u;
        }
    }
}

RECT MeasureWrappedTextRect(HDC dc, const std::wstring& text, int width)
{
    RECT rc{ 0, 0, width, 0 };
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    return rc;
}

int MeasureSingleLineTextWidth(HDC dc, const std::wstring& text)
{
    if (text.empty()) {
        return 0;
    }

    SIZE size{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    return static_cast<int>(size.cx);
}

int MeasureSingleLineTextHeight(HDC dc)
{
    TEXTMETRICW metrics{};
    if (GetTextMetricsW(dc, &metrics)) {
        return static_cast<int>(metrics.tmHeight + metrics.tmExternalLeading);
    }
    return 18;
}

struct ChatLineMetrics
{
    int background_width{};
    int text_height{};
    int timestamp_width{};
};

ChatLineMetrics MeasureChatLine(HDC dc, const ChatLine& line, int box_width)
{
    constexpr int horizontal_padding = 24;
    constexpr int min_background_width = 160;
    constexpr int min_message_width = 112;
    constexpr int speaker_gap = 6;
    constexpr int width_safety_padding = 20;
    constexpr int timestamp_gap = 10;
    constexpr int timestamp_badge_padding = 12;
    const int single_line_height = MeasureSingleLineTextHeight(dc);
    const std::wstring timestamp = FormatCompactTimestamp(line.timestamp);
    const int timestamp_width = MeasureSingleLineTextWidth(dc, timestamp);
    const int timestamp_reserved = timestamp.empty() ? 0 : (timestamp_width + timestamp_badge_padding + timestamp_gap);

    if (line.speaker.empty()) {
        const int single_line_width = MeasureSingleLineTextWidth(dc, line.message);
        const int available_width = std::max(min_message_width, box_width - horizontal_padding - width_safety_padding - timestamp_reserved);
        const RECT measured = MeasureWrappedTextRect(dc, line.message, available_width);
        const int text_height = std::max(18, static_cast<int>(measured.bottom - measured.top));
        const bool wrapped = text_height > single_line_height + 2;
        const int background_width = wrapped
            ? box_width
            : std::clamp(single_line_width + horizontal_padding + width_safety_padding + timestamp_reserved, min_background_width, box_width);
        return { background_width, text_height, timestamp_width };
    }

    const std::wstring speaker = line.speaker + L":";
    const int speaker_width = MeasureSingleLineTextWidth(dc, speaker);
    const int message_width = MeasureSingleLineTextWidth(dc, line.message);
    const int available_message_width = std::max(min_message_width, box_width - horizontal_padding - speaker_width - speaker_gap - width_safety_padding - timestamp_reserved);
    const RECT measured_message = MeasureWrappedTextRect(dc, line.message, available_message_width);
    const int text_height = std::max(18, static_cast<int>(measured_message.bottom - measured_message.top));
    const bool wrapped = text_height > single_line_height + 2;

    int background_width = box_width;
    if (!wrapped) {
        background_width = std::clamp(
            speaker_width + speaker_gap + message_width + horizontal_padding + width_safety_padding + timestamp_reserved,
            min_background_width,
            box_width);
    }

    return { background_width, text_height, timestamp_width };
}

std::wstring ChatPlainText(const ChatLine& line)
{
    if (!line.speaker.empty()) {
        return line.speaker + L": " + line.message;
    }
    return line.message;
}

void DrawTextShadowed(HDC dc, const std::wstring& text, RECT rect, COLORREF color, UINT format)
{
    RECT shadow = rect;
    OffsetRect(&shadow, 1, 1);
    SetTextColor(dc, RGB(0, 0, 0));
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &shadow, format);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, format);
}

void DrawTextPlain(HDC dc, const std::wstring& text, RECT rect, COLORREF color, UINT format)
{
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, format);
}

void DrawChatLine(HDC dc, uint32_t* pixels, int pixel_stride, HFONT timestamp_font, const ChatLine& line, RECT rect)
{
    constexpr UINT format = DT_WORDBREAK | DT_NOPREFIX;
    constexpr COLORREF gold = RGB(224, 184, 88);
    constexpr COLORREF white = RGB(238, 238, 232);
    constexpr COLORREF command_text = RGB(202, 224, 236);
    constexpr COLORREF notification_text = RGB(222, 228, 214);
    constexpr COLORREF timestamp_text = RGB(180, 173, 163);
    constexpr int timestamp_gap = 10;
    constexpr int timestamp_badge_padding_x = 6;
    constexpr int timestamp_badge_padding_y = 2;
    constexpr uint8_t timestamp_badge_alpha = 34;

    RECT content_rect = rect;
    const std::wstring timestamp = FormatCompactTimestamp(line.timestamp);
    if (!timestamp.empty() && timestamp_font && pixels) {
        HGDIOBJ old_timestamp_font = SelectObject(dc, timestamp_font);
        SIZE timestamp_size{};
        GetTextExtentPoint32W(dc, timestamp.c_str(), static_cast<int>(timestamp.size()), &timestamp_size);
        const int badge_height = std::max(14, static_cast<int>(timestamp_size.cy) + (timestamp_badge_padding_y * 2));
        RECT badge_rect{
            rect.left,
            rect.top + static_cast<LONG>(std::max(0, (static_cast<int>(rect.bottom - rect.top) - badge_height) / 2)),
            std::min(rect.right, rect.left + static_cast<int>(timestamp_size.cx) + (timestamp_badge_padding_x * 2)),
            0
        };
        badge_rect.bottom = badge_rect.top + badge_height;
        FillRoundRectAlpha(pixels, pixel_stride, badge_rect, 4, 255, 255, 255, timestamp_badge_alpha);

        RECT timestamp_rect{
            badge_rect.left + timestamp_badge_padding_x,
            badge_rect.top,
            badge_rect.right - timestamp_badge_padding_x,
            badge_rect.bottom
        };
        DrawTextPlain(dc, timestamp, timestamp_rect, timestamp_text, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        content_rect.left = std::min(rect.right, badge_rect.right + timestamp_gap);
        SelectObject(dc, old_timestamp_font);
    }

    const std::wstring kind = NormalizeChatKind(line.kind, line.speaker.empty());
    const COLORREF line_color =
        kind == L"command" ? command_text :
        (kind == L"notification" ? notification_text : white);

    if (line.speaker.empty()) {
        DrawTextShadowed(dc, line.message, content_rect, line_color, format);
        return;
    }

    const std::wstring speaker = line.speaker + L":";
    SIZE speaker_size{};
    GetTextExtentPoint32W(dc, speaker.c_str(), static_cast<int>(speaker.size()), &speaker_size);

    RECT speaker_rect = content_rect;
    speaker_rect.right = std::min(content_rect.right, content_rect.left + speaker_size.cx + 4);
    DrawTextShadowed(dc, speaker, speaker_rect, gold, DT_SINGLELINE | DT_NOPREFIX);

    RECT message_rect = content_rect;
    message_rect.left = speaker_rect.right + 4;
    DrawTextShadowed(dc, line.message, message_rect, line_color, format);
}

void DrawOverlayBitmap(HWND game_window, const ChatViewData& view, ChatTab active_tab)
{
    const auto& lines = view.visible_lines;
    RECT game_rect{};
    if (!GetWindowRect(game_window, &game_rect)) {
        ClearTabClickTargets();
        return;
    }

    std::wstring input_copy;
    bool input_active = false;
    SendChannel send_channel = SendChannel::Global;
    std::optional<ChatTab> hovered_tab;
    std::optional<SendChannel> hovered_send_channel;
    {
        std::lock_guard input_lock(g_input_mutex);
        input_active = g_input_active;
        input_copy = g_input_text;
        send_channel = g_send_channel;
    }
    {
        std::lock_guard layout_lock(g_layout_mutex);
        hovered_tab = g_hovered_tab;
        hovered_send_channel = g_hovered_send_channel;
    }

    if (lines.empty() && !input_active) {
        ClearTabClickTargets();
        ShowWindow(g_overlay, SW_HIDE);
        return;
    }

    const int game_width = std::max(1, static_cast<int>(game_rect.right - game_rect.left));
    const int game_height = std::max(1, static_cast<int>(game_rect.bottom - game_rect.top));

    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (!screen_dc || !mem_dc) {
        ClearTabClickTargets();
        if (mem_dc) {
            DeleteDC(mem_dc);
        }
        if (screen_dc) {
            ReleaseDC(nullptr, screen_dc);
        }
        return;
    }

    HFONT font = CreateFontW(
        -16,
        0,
        0,
        0,
        FW_NORMAL,
        FALSE,
        FALSE,
        FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");
    HFONT small_font = CreateFontW(
        -12,
        0,
        0,
        0,
        FW_NORMAL,
        FALSE,
        FALSE,
        FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");
    HGDIOBJ old_font = SelectObject(mem_dc, font);
    SetBkMode(mem_dc, TRANSPARENT);

    const int box_left = 48;
    const int box_width = std::min(560, std::max(260, game_width - 96));
    const int text_width = box_width - 16;
    const int scroll_track_width = 6;
    const int scroll_gap_px = 10;
    const int send_button_height = 22;
    const int send_button_gap = 4;
    const int input_height = input_active ? 34 : 0;
    const int bubble_vertical_padding = 8;
    const int tab_height = kTabHeightPx;

    int total_height = 0;
    std::vector<ChatLineMetrics> metrics;
    metrics.reserve(lines.size());
    total_height += tab_height + kTabBarGapPx;

    for (size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        const ChatLineMetrics line_metrics = MeasureChatLine(mem_dc, line, text_width);
        metrics.push_back(line_metrics);
        total_height += line_metrics.text_height + bubble_vertical_padding;
        if (i + 1 < lines.size()) {
            total_height += kMessageGapPx;
        }
    }

    if (input_active) {
        total_height += input_height;
        if (!lines.empty()) {
            total_height += (kDividerPaddingPx * 2) + 1;
        }
    }

    const int lines_bottom = input_active ? (game_height - 290 - kOverlayLiftPx) : (game_height - 260 - kOverlayLiftPx);
    const int tab_top = std::max(72, lines_bottom - total_height);
    int y = tab_top + tab_height + kTabBarGapPx;

    struct PreparedLine
    {
        size_t index{};
        RECT background{};
        RECT text{};
    };

    struct PreparedTab
    {
        ChatTab tab{};
        RECT background{};
        RECT text{};
        bool active = false;
    };

    struct PreparedSendChannel
    {
        SendChannel channel{};
        RECT background{};
        RECT text{};
        bool active = false;
    };

    std::vector<PreparedLine> prepared_lines;
    prepared_lines.reserve(lines.size());
    std::vector<PreparedTab> prepared_tabs;
    prepared_tabs.reserve(VisibleTabs().size());
    std::vector<PreparedSendChannel> prepared_send_channels;

    RECT overlay_bounds{ LONG_MAX, LONG_MAX, 0, 0 };
    RECT divider_rect{};
    RECT scroll_track_rect{};
    RECT scroll_thumb_rect{};
    auto include_rect = [&](const RECT& rect) {
        overlay_bounds.left = std::min(overlay_bounds.left, rect.left);
        overlay_bounds.top = std::min(overlay_bounds.top, rect.top);
        overlay_bounds.right = std::max(overlay_bounds.right, rect.right);
        overlay_bounds.bottom = std::max(overlay_bounds.bottom, rect.bottom);
    };

    int tab_x = box_left;
    for (const ChatTab tab : VisibleTabs()) {
        const std::wstring label = ChatTabLabel(tab);
        const int label_width = MeasureSingleLineTextWidth(mem_dc, label);
        const int tab_width = std::clamp(label_width + 24, 84, 164);
        RECT tab_bg{ tab_x, tab_top, tab_x + tab_width, tab_top + tab_height };
        RECT tab_text{ tab_bg.left + 10, tab_bg.top + 4, tab_bg.right - 10, tab_bg.bottom - 4 };
        prepared_tabs.push_back({ tab, tab_bg, tab_text, tab == active_tab });
        include_rect(tab_bg);
        tab_x += tab_width + kTabGapPx;
    }

    for (size_t i = 0; i < lines.size(); ++i) {
        const int text_height = metrics[i].text_height;
        const int bubble_height = text_height + bubble_vertical_padding;
        const int line_width = metrics[i].background_width;
        RECT bg{ box_left, y, box_left + line_width, y + bubble_height };
        if (bg.bottom >= game_height - 76) {
            break;
        }

        RECT text_rc{ box_left + 8, y + 4, box_left + line_width - 8, y + text_height + 5 };
        prepared_lines.push_back({ i, bg, text_rc });
        include_rect(bg);
        y += bubble_height + kMessageGapPx;
    }

    RECT input_bg{};
    RECT input_rc{};
    if (input_active) {
        input_bg = RECT{ box_left, game_height - 264 - kOverlayLiftPx, box_left + box_width, game_height - 230 - kOverlayLiftPx };
        include_rect(input_bg);

        int buttons_total_width = 0;
        if constexpr (kEnableNearChat) {
            const int global_button_width = std::clamp(MeasureSingleLineTextWidth(mem_dc, SendChannelLabel(SendChannel::Global)) + 18, 58, 86);
            const int near_button_width = std::clamp(MeasureSingleLineTextWidth(mem_dc, SendChannelLabel(SendChannel::Near)) + 18, 52, 72);
            buttons_total_width = global_button_width + send_button_gap + near_button_width;
            const int button_top = input_bg.top + std::max(2, (input_height - send_button_height) / 2);
            const int near_left = input_bg.right - 8 - near_button_width;
            const int global_left = near_left - send_button_gap - global_button_width;

            RECT global_button_bg{ global_left, button_top, global_left + global_button_width, button_top + send_button_height };
            RECT global_button_text{ global_button_bg.left + 8, global_button_bg.top + 3, global_button_bg.right - 8, global_button_bg.bottom - 3 };
            RECT near_button_bg{ near_left, button_top, near_left + near_button_width, button_top + send_button_height };
            RECT near_button_text{ near_button_bg.left + 8, near_button_bg.top + 3, near_button_bg.right - 8, near_button_bg.bottom - 3 };

            prepared_send_channels.push_back({ SendChannel::Global, global_button_bg, global_button_text, send_channel == SendChannel::Global });
            prepared_send_channels.push_back({ SendChannel::Near, near_button_bg, near_button_text, send_channel == SendChannel::Near });
            include_rect(global_button_bg);
            include_rect(near_button_bg);
        }

        input_rc = RECT{ box_left + 8, input_bg.top + 6, input_bg.right - buttons_total_width - (buttons_total_width > 0 ? 20 : 8), input_bg.bottom - 4 };

        if (!prepared_lines.empty()) {
            const int divider_y = input_bg.top - kDividerPaddingPx - 1;
            divider_rect = RECT{ box_left + 4, divider_y, box_left + box_width - 4, divider_y + 1 };
            include_rect(divider_rect);
        }
    }

    if (view.total_lines > lines.size() && !lines.empty()) {
        const int messages_top = tab_top + tab_height + kTabBarGapPx;
        const int messages_bottom = input_active
            ? std::max(messages_top + 24, static_cast<int>(input_bg.top) - (kDividerPaddingPx + 4))
            : lines_bottom;
        const int track_height = std::max(24, messages_bottom - messages_top);
        scroll_track_rect = RECT{
            box_left + box_width + scroll_gap_px,
            messages_top,
            box_left + box_width + scroll_gap_px + scroll_track_width,
            messages_top + track_height
        };

        const double visible_ratio = std::clamp(
            static_cast<double>(lines.size()) / static_cast<double>(std::max<size_t>(1, view.total_lines)),
            0.0,
            1.0);
        const int thumb_height = std::max(24, static_cast<int>(static_cast<double>(track_height) * visible_ratio));
        const size_t max_start = view.total_lines > lines.size() ? (view.total_lines - lines.size()) : 0;
        int thumb_offset = 0;
        if (max_start > 0 && track_height > thumb_height) {
            thumb_offset = static_cast<int>(
                (static_cast<double>(track_height - thumb_height) * static_cast<double>(view.start_index)) /
                static_cast<double>(max_start));
        }

        scroll_thumb_rect = RECT{
            scroll_track_rect.left,
            scroll_track_rect.top + thumb_offset,
            scroll_track_rect.right,
            scroll_track_rect.top + thumb_offset + thumb_height
        };
        include_rect(scroll_track_rect);
        include_rect(scroll_thumb_rect);
    }

    if (overlay_bounds.left == LONG_MAX) {
        ClearTabClickTargets();
        SelectObject(mem_dc, old_font);
        DeleteObject(font);
        DeleteObject(small_font);
        DeleteDC(mem_dc);
        ReleaseDC(nullptr, screen_dc);
        ShowWindow(g_overlay, SW_HIDE);
        return;
    }

    overlay_bounds.left = std::max(0L, overlay_bounds.left - 8);
    overlay_bounds.top = std::max(0L, overlay_bounds.top - 8);
    overlay_bounds.right = std::min(static_cast<LONG>(game_width), overlay_bounds.right + 8);
    overlay_bounds.bottom = std::min(static_cast<LONG>(game_height), overlay_bounds.bottom + 8);

    const int overlay_width = std::max(1, static_cast<int>(overlay_bounds.right - overlay_bounds.left));
    const int overlay_height = std::max(1, static_cast<int>(overlay_bounds.bottom - overlay_bounds.top));

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = overlay_width;
    bi.bmiHeader.biHeight = -overlay_height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        ClearTabClickTargets();
        if (bitmap) {
            DeleteObject(bitmap);
        }
        SelectObject(mem_dc, old_font);
        DeleteObject(font);
        DeleteObject(small_font);
        DeleteDC(mem_dc);
        ReleaseDC(nullptr, screen_dc);
        return;
    }

    HGDIOBJ old_bitmap = SelectObject(mem_dc, bitmap);
    auto* pixels = static_cast<uint32_t*>(bits);
    std::fill(pixels, pixels + static_cast<size_t>(overlay_width) * static_cast<size_t>(overlay_height), 0u);

    auto to_local = [&](RECT rect) {
        OffsetRect(&rect, -overlay_bounds.left, -overlay_bounds.top);
        return rect;
    };

    for (const auto& prepared : prepared_tabs) {
        const RECT local_bg = to_local(prepared.background);
        const RECT local_text = to_local(prepared.text);
        const bool hovered = hovered_tab.has_value() && hovered_tab.value() == prepared.tab;
        const int alpha = prepared.active ? 196 : (hovered ? 140 : 104);
        FillRoundRectAlpha(pixels, overlay_width, local_bg, 5, 0, 0, 0, static_cast<uint8_t>(alpha));
        DrawTextShadowed(
            mem_dc,
            ChatTabLabel(prepared.tab),
            local_text,
            prepared.active ? RGB(238, 238, 232) : RGB(206, 206, 202),
            DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    for (const auto& prepared : prepared_lines) {
        const RECT local_bg = to_local(prepared.background);
        const RECT local_text = to_local(prepared.text);
        const auto& line = lines[prepared.index];
        const std::wstring kind = NormalizeChatKind(line.kind, line.speaker.empty());
        const uint8_t bubble_alpha =
            kind == L"command" ? static_cast<uint8_t>(176) :
            (kind == L"notification" ? static_cast<uint8_t>(164) : static_cast<uint8_t>(kBubbleAlpha));
        FillRoundRectAlpha(pixels, overlay_width, local_bg, 5, 0, 0, 0, bubble_alpha);
        if (kind == L"command") {
            RECT accent = local_bg;
            accent.right = std::min(local_bg.right, local_bg.left + 3);
            FillRoundRectAlpha(pixels, overlay_width, accent, 2, 114, 168, 196, 220);
        }
        DrawChatLine(mem_dc, pixels, overlay_width, small_font, line, local_text);
    }

    if (scroll_track_rect.bottom > scroll_track_rect.top) {
        const RECT local_track = to_local(scroll_track_rect);
        const RECT local_thumb = to_local(scroll_thumb_rect);
        FillRoundRectAlpha(pixels, overlay_width, local_track, 3, 255, 255, 255, 45);
        FillRoundRectAlpha(pixels, overlay_width, local_thumb, 3, 255, 255, 255, 150);
    }

    if (divider_rect.bottom > divider_rect.top) {
        const RECT local_divider = to_local(divider_rect);
        FillRoundRectAlpha(pixels, overlay_width, local_divider, 1, 255, 255, 255, kDividerAlpha);
    }

    if (input_active) {
        const RECT local_bg = to_local(input_bg);
        const RECT local_input = to_local(input_rc);
        FillRoundRectAlpha(pixels, overlay_width, local_bg, 5, 0, 0, 0, kInputAlpha);

        for (const auto& prepared : prepared_send_channels) {
            const RECT local_button_bg = to_local(prepared.background);
            const RECT local_button_text = to_local(prepared.text);
            const bool hovered = hovered_send_channel.has_value() && hovered_send_channel.value() == prepared.channel;
            const int alpha = prepared.active ? 196 : (hovered ? 140 : 104);
            FillRoundRectAlpha(pixels, overlay_width, local_button_bg, 4, 0, 0, 0, static_cast<uint8_t>(alpha));
            DrawTextShadowed(
                mem_dc,
                SendChannelLabel(prepared.channel),
                local_button_text,
                prepared.active ? RGB(238, 238, 232) : RGB(206, 206, 202),
                DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        }

        std::wstring prompt = L"<" + EffectivePlayerName() + L">: " + input_copy;
        if ((GetTickCount64() / 500) % 2 == 0) {
            prompt += L"_";
        }
        DrawTextShadowed(mem_dc, prompt, local_input, RGB(238, 238, 232), DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    RepairTextAlpha(pixels, overlay_width * overlay_height);

    POINT src{ 0, 0 };
    POINT dst{ game_rect.left + overlay_bounds.left, game_rect.top + overlay_bounds.top };
    SIZE size{ overlay_width, overlay_height };
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    SetWindowPos(
        g_overlay,
        HWND_TOPMOST,
        dst.x,
        dst.y,
        overlay_width,
        overlay_height,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateLayeredWindow(g_overlay, screen_dc, &dst, &size, mem_dc, &src, 0, &blend, ULW_ALPHA);

    std::vector<ClickableTab> click_targets;
    click_targets.reserve(prepared_tabs.size());
    for (const auto& prepared : prepared_tabs) {
        RECT screen_rect = prepared.background;
        OffsetRect(&screen_rect, game_rect.left, game_rect.top);
        click_targets.push_back({ prepared.tab, screen_rect });
    }
    SetTabClickTargets(std::move(click_targets));

    std::vector<ClickableMention> mention_targets;
    mention_targets.reserve(prepared_lines.size());
    for (const auto& prepared : prepared_lines) {
        const auto& line = lines[prepared.index];
        if (line.speaker.empty()) {
            continue;
        }
        RECT screen_rect = prepared.background;
        OffsetRect(&screen_rect, game_rect.left, game_rect.top);
        mention_targets.push_back({ line.speaker, screen_rect });
    }
    SetClickableMentions(std::move(mention_targets));

    std::vector<ClickableSendChannel> send_channel_targets;
    send_channel_targets.reserve(prepared_send_channels.size());
    for (const auto& prepared : prepared_send_channels) {
        RECT screen_rect = prepared.background;
        OffsetRect(&screen_rect, game_rect.left, game_rect.top);
        send_channel_targets.push_back({ prepared.channel, screen_rect });
    }
    SetClickableSendChannels(std::move(send_channel_targets));

    SelectObject(mem_dc, old_bitmap);
    DeleteObject(bitmap);
    SelectObject(mem_dc, old_font);
    DeleteObject(font);
    DeleteObject(small_font);
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK KeyboardProc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code < 0) {
        return CallNextHookEx(g_keyboard_hook, code, wparam, lparam);
    }

    const bool is_keydown = wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN;
    const bool is_keyup = wparam == WM_KEYUP || wparam == WM_SYSKEYUP;
    if (!is_keydown && !is_keyup) {
        return CallNextHookEx(g_keyboard_hook, code, wparam, lparam);
    }

    auto* info = reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam);
    if (!info) {
        return CallNextHookEx(g_keyboard_hook, code, wparam, lparam);
    }

    HWND game = FindGameWindow();
    HWND foreground = GetForegroundWindow();
    const bool game_foreground = game != nullptr && foreground == game;

    {
        std::lock_guard lock(g_input_mutex);

        if (!g_input_active) {
            if (game_foreground && is_keydown && info->vkCode == VK_RETURN && g_chat_ready.load()) {
                g_input_active = true;
                g_input_text.clear();
                g_history_scroll_lines = 0;
                g_shift_down = false;
                g_control_down = false;
                g_alt_down = false;
                g_caps_lock_on = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
                EnsureMouseHookInstalled();
                return 1;
            }
            return CallNextHookEx(g_keyboard_hook, code, wparam, lparam);
        }

        if (IsShiftKey(info->vkCode) || IsControlKey(info->vkCode) || IsAltKey(info->vkCode) || info->vkCode == VK_CAPITAL) {
            UpdateModifierState(info->vkCode, is_keydown);
            return 1;
        }

        if (is_keyup) {
            return 1;
        }

        if (info->vkCode == VK_ESCAPE) {
            g_input_active = false;
            g_input_text.clear();
            g_history_scroll_lines = 0;
            g_shift_down = false;
            g_control_down = false;
            g_alt_down = false;
            RemoveMouseHook();
            return 1;
        }

        if (!game_foreground) {
            return CallNextHookEx(g_keyboard_hook, code, wparam, lparam);
        }

        if (info->vkCode == VK_RETURN) {
            const std::wstring outgoing = g_input_text;
            if (SendOutgoingMessage(outgoing)) {
                g_input_active = false;
                g_input_text.clear();
                g_history_scroll_lines = 0;
                g_shift_down = false;
                g_control_down = false;
                g_alt_down = false;
                RemoveMouseHook();
            }
            return 1;
        }

        if (info->vkCode == VK_PRIOR || info->vkCode == VK_UP) {
            g_history_scroll_lines += kScrollStepLines;
            return 1;
        }

        if (info->vkCode == VK_NEXT || info->vkCode == VK_DOWN) {
            g_history_scroll_lines = std::max(0, g_history_scroll_lines - kScrollStepLines);
            return 1;
        }

        if (info->vkCode == VK_HOME) {
            g_history_scroll_lines = 1000000;
            return 1;
        }

        if (info->vkCode == VK_END) {
            g_history_scroll_lines = 0;
            return 1;
        }

        if (info->vkCode == VK_BACK) {
            if (!g_input_text.empty()) {
                g_input_text.pop_back();
            }
            return 1;
        }

        if (info->vkCode == VK_TAB) {
            g_active_tab = NextChatTab(g_active_tab, g_shift_down);
            g_history_scroll_lines = 0;
            return 1;
        }

        BYTE keyboard_state[256]{};
        BuildKeyboardState(keyboard_state, info->vkCode);

        wchar_t buffer[8]{};
        const int result = ToUnicode(
            info->vkCode,
            info->scanCode,
            keyboard_state,
            buffer,
            static_cast<int>(std::size(buffer)),
            0);

        if (result > 0) {
            for (int i = 0; i < result && g_input_text.size() < 180; ++i) {
                if (buffer[i] >= L' ') {
                    g_input_text.push_back(buffer[i]);
                }
            }
        }

        return 1;
    }
}

LRESULT CALLBACK MouseProc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code < 0) {
        return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    HWND game = FindGameWindow();
    HWND foreground = GetForegroundWindow();
    const bool game_foreground = game != nullptr && foreground == game;
    if (!game_foreground) {
        return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    auto* info = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
    if (!info) {
        return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    bool input_active = false;
    {
        std::lock_guard lock(g_input_mutex);
        input_active = g_input_active;
    }

    if (!input_active) {
        return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    if (wparam == WM_MOUSEMOVE) {
        UpdateHoveredControls(info->pt);
        return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    if (wparam == WM_LBUTTONDOWN) {
        ChatTab clicked_tab = ChatTab::Global;
        {
            std::lock_guard lock(g_input_mutex);
            clicked_tab = g_active_tab;
        }
        if (TryResolveTabClick(info->pt, clicked_tab)) {
            {
                std::lock_guard lock(g_input_mutex);
                g_active_tab = clicked_tab;
                g_history_scroll_lines = 0;
            }
            g_swallow_left_click = true;
            return 1;
        }

        SendChannel clicked_channel = SendChannel::Global;
        {
            std::lock_guard lock(g_input_mutex);
            clicked_channel = g_send_channel;
        }
        if (TryResolveSendChannelClick(info->pt, clicked_channel)) {
            {
                std::lock_guard lock(g_input_mutex);
                g_send_channel = clicked_channel;
            }
            g_swallow_left_click = true;
            return 1;
        }

        std::wstring clicked_speaker;
        if (TryResolveMentionClick(info->pt, clicked_speaker)) {
            g_swallow_left_click = true;
            AppendMentionToInput(clicked_speaker);
            return 1;
        }
        return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    if (wparam == WM_LBUTTONUP) {
        if (g_swallow_left_click) {
            g_swallow_left_click = false;
            return 1;
        }
        return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    if (wparam == WM_MOUSEWHEEL) {
        const short delta = GET_WHEEL_DELTA_WPARAM(info->mouseData);
        std::lock_guard lock(g_input_mutex);
        if (delta > 0) {
            g_history_scroll_lines += kScrollStepLines;
        } else if (delta < 0) {
            g_history_scroll_lines = std::max(0, g_history_scroll_lines - kScrollStepLines);
        }
        return 1;
    }

    return CallNextHookEx(g_mouse_hook, code, wparam, lparam);
}

bool CreateOverlayWindow(HINSTANCE instance)
{
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kClassName;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));

    RegisterClassExW(&wc);

    g_overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kClassName,
        L"APO Windrose Chat Overlay",
        WS_POPUP,
        0,
        0,
        1,
        1,
        nullptr,
        nullptr,
        instance,
        nullptr);

    return g_overlay != nullptr;
}

void ResolveChatFile()
{
    std::filesystem::path base = ModuleDir();
    std::filesystem::path beside = base / L"ue4ss" / L"Mods" / L"WindroseChat" / L"chat_overlay.txt";
    if (std::filesystem::exists(beside)) {
        g_chat_file = beside;
        return;
    }

    g_chat_file = L"E:\\SteamLibrary\\steamapps\\common\\Windrose\\R5\\Binaries\\Win64\\ue4ss\\Mods\\WindroseChat\\chat_overlay.txt";
}

} // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int)
{
    g_instance = instance;
    g_single_instance_mutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (g_single_instance_mutex) {
            CloseHandle(g_single_instance_mutex);
            g_single_instance_mutex = nullptr;
        }
        return 0;
    }

    ResolveHttpTransportConfig();
    ResolveChatFile();
    ResolveClientLogFile();
    ParsePipeName();
    Log(L"APO Windrose external chat overlay started");
    if (g_http_transport) {
        Log(L"chat bridge: HTTP " + g_server_url);
    } else {
        Log(L"chat bridge: " + g_chat_file.wstring());
        Log(L"chat input pipe: " + g_pipe_name);
    }

    if (ParseTargetPid()) {
        if (AttachTargetProcess(g_target_pid)) {
            Log(L"tracking game pid: " + std::to_wstring(g_target_pid));
        } else {
            Log(L"failed to open game pid: " + std::to_wstring(g_target_pid));
        }
    }

    if (!CreateOverlayWindow(instance)) {
        Log(L"failed to create overlay window");
        if (g_target_process) {
            CloseHandle(g_target_process);
            g_target_process = nullptr;
        }
        if (g_single_instance_mutex) {
            CloseHandle(g_single_instance_mutex);
            g_single_instance_mutex = nullptr;
        }
        return 1;
    }

    ShowWindow(g_overlay, SW_SHOWNOACTIVATE);

    MSG msg{};
    auto last_draw = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    auto last_local_state_poll = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    auto last_access_poll = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    auto last_feed_poll = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    auto access_poll_interval = std::chrono::milliseconds(kAccessPollMs);
    auto feed_poll_interval = std::chrono::milliseconds(kFeedPollMs);

    while (true) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                RemoveKeyboardHook();
                RemoveMouseHook();
                if (g_single_instance_mutex) {
                    CloseHandle(g_single_instance_mutex);
                    g_single_instance_mutex = nullptr;
                }
                if (g_target_process) {
                    CloseHandle(g_target_process);
                    g_target_process = nullptr;
                }
                return 0;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        auto now = std::chrono::steady_clock::now();
        if (now - last_local_state_poll >= std::chrono::milliseconds(kClientStatePollMs)) {
            last_local_state_poll = now;
            RefreshChatReadyState();
        }

        if (kEnableChatInput) {
            bool input_active = false;
            {
                std::lock_guard lock(g_input_mutex);
                input_active = g_input_active;
            }

            const bool need_keyboard_hook = g_chat_ready.load() || input_active;
            if (need_keyboard_hook) {
                EnsureKeyboardHookInstalled();
            } else {
                RemoveKeyboardHook();
            }
        }

        if (g_http_transport &&
            !g_chat_ready.load() &&
            g_local_client_ready.load() &&
            (g_force_access_refresh.load() || now - last_access_poll >= access_poll_interval)) {
            last_access_poll = now;
            const auto access_result = RefreshServerChatAccessState();
            if (access_result == AccessQueryResult::Unavailable) {
                access_poll_interval = std::chrono::milliseconds(kNetworkRetryBackoffMs);
            } else {
                access_poll_interval = std::chrono::milliseconds(kAccessPollMs);
            }
        }
        if (g_http_transport && g_chat_ready.load() && now - last_feed_poll >= feed_poll_interval) {
            last_feed_poll = now;
            if (!FetchRemoteChatFeed()) {
                feed_poll_interval = std::chrono::milliseconds(kNetworkRetryBackoffMs);
            } else {
                feed_poll_interval = std::chrono::milliseconds(kFeedPollMs);
            }
        }

        if (!g_http_transport && g_chat_ready.load() && g_join_announcement_pending.load() && !g_join_announcement_sent.load()) {
            const std::wstring welcome = L"<" + EffectivePlayerName() + L"> just connected! Welcome!";
            if (SendOutgoingMessage(welcome, true)) {
                g_join_announcement_pending = false;
                g_join_announcement_sent = true;
                FetchRemoteChatFeed();
                Log(L"sent join announcement");
            }
        }

        if (now - last_draw >= std::chrono::milliseconds(100)) {
            last_draw = now;
            HWND game = FindGameWindow();
            if (!g_target_process && game) {
                if (AttachTargetProcessFromWindow(game)) {
                    Log(L"attached to game process from window, pid: " + std::to_wstring(g_target_pid));
                }
            }

            if (g_target_process && !IsTargetProcessAlive()) {
                Log(L"game process exited, closing overlay");
                PostQuitMessage(0);
                continue;
            }

            if (game) {
                const bool game_foreground = GetForegroundWindow() == game;
                bool input_active = false;
                int history_scroll_lines = 0;
                ChatTab active_tab = ChatTab::Global;
                {
                    std::lock_guard lock(g_input_mutex);
                    if constexpr (!kEnableNearChat) {
                        if (g_active_tab == ChatTab::Near) {
                            g_active_tab = ChatTab::Global;
                        }
                        if (g_send_channel == SendChannel::Near) {
                            g_send_channel = SendChannel::Global;
                        }
                    }
                    if (!game_foreground && g_input_active) {
                        g_input_active = false;
                        g_input_text.clear();
                        g_history_scroll_lines = 0;
                        g_shift_down = false;
                        g_control_down = false;
                        g_alt_down = false;
                        RemoveMouseHook();
                    }
                    input_active = g_input_active;
                    history_scroll_lines = g_history_scroll_lines;
                    active_tab = g_active_tab;
                }
                DrawOverlayBitmap(game, BuildChatView(input_active, history_scroll_lines, active_tab), active_tab);
            } else {
                ClearTabClickTargets();
                ShowWindow(g_overlay, SW_HIDE);
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
