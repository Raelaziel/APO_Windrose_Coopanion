#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace APO::WindroseChatServerCpp
{
    namespace fs = std::filesystem;

    using Clock = std::chrono::system_clock;
    using SteadyClock = std::chrono::steady_clock;
    constexpr bool kEnableNearChat = false;

    namespace RC::Unreal
    {
        class UObject;
        class UClass;
        class UFunction;
        class AActor;

        struct FVector
        {
            double X{};
            double Y{};
            double Z{};
        };
    }

    using UnrealObject = RC::Unreal::UObject;
    using UnrealClass = RC::Unreal::UClass;
    using UnrealFunction = RC::Unreal::UFunction;
    using UnrealActor = RC::Unreal::AActor;
    using UnrealVector = RC::Unreal::FVector;

    struct UnrealFString
    {
        wchar_t* data{};
        std::int32_t count{};
        std::int32_t capacity{};
    };

    struct UnrealFGuid
    {
        std::uint32_t A{};
        std::uint32_t B{};
        std::uint32_t C{};
        std::uint32_t D{};
    };

    struct ClientTravelParams
    {
        UnrealFString URL{};
        std::uint8_t TravelType{};
        bool bSeamless{};
        UnrealFGuid MapPackageGuid{};
    };

    using FindAllOfFn = void(__cdecl*)(const wchar_t*, std::vector<UnrealObject*>&);
    using StaticFindObjectInternalSlowFn = UnrealObject* (__cdecl*)(UnrealClass*, UnrealObject*, const wchar_t*, bool);
    using UObjectProcessEventFn = void(__cdecl*)(UnrealObject*, UnrealFunction*, void*);
    using UObjectGetNameFn = std::wstring(__cdecl*)(UnrealObject*);
    using UObjectGetValuePtrByPropertyNameInChainFn = void* (__cdecl*)(UnrealObject*, const wchar_t*);
    using AActorK2_GetActorLocationFn = UnrealVector(__cdecl*)(UnrealActor*);

    struct GetR5PlayerCharacterParams
    {
        UnrealObject* return_value{};
    };

    struct ChatMessage
    {
        std::uint64_t id{};
        Clock::time_point created_at{Clock::now()};
        std::string kind;
        std::string speaker;
        std::string account_id;
        std::string player_id;
        std::string recipient_account_id;
        std::string recipient_session_id;
        std::string message;
    };

    enum class AdminRole
    {
        Player = 0,
        Moderator = 1,
        Admin = 2,
    };

    struct PlayerRuntime
    {
        std::string account_id;
        std::string player_id;
        std::string session_id;
        std::string name;
        std::string controller_name;
        std::string player_state_name;
        std::string character_name;
        Clock::time_point connected_at{Clock::now()};
        Clock::time_point ready_at{};
        Clock::time_point last_seen{Clock::now()};
        bool ready = false;
    };

    struct LivePlayerSnapshot
    {
        std::string account_id;
        std::string player_id;
        std::string session_id;
        std::string name;
        std::string controller_name;
        std::string character_name;
        UnrealVector location{};
        Clock::time_point sampled_at{Clock::now()};
    };

    struct KnownPlayerRecord
    {
        std::string account_id;
        std::string name;
        std::string player_id;
        std::string last_session_id;
        std::time_t first_seen_unix{};
        std::time_t last_seen_unix{};
        std::uint64_t seen_count = 0;
    };

    struct RateLimitState
    {
        SteadyClock::time_point chat_window_started{};
        std::size_t chat_messages_in_window = 0;
        SteadyClock::time_point last_chat_message{};
        SteadyClock::time_point last_command{};
    };

    auto list_online_players() -> std::vector<PlayerRuntime>;

    auto add_message(std::string speaker, std::string message, std::string account_id, std::string player_id, bool allow_empty_speaker, std::string kind = "global", std::string recipient_account_id = {}, std::string recipient_session_id = {}) -> ChatMessage;
    auto normalize_text(std::string value, std::size_t max_bytes) -> std::string;

    std::mutex g_log_mutex;
    std::mutex g_chat_mutex;
    std::mutex g_access_mutex;
    std::mutex g_acl_mutex;
    std::mutex g_known_players_mutex;
    std::mutex g_rate_limit_mutex;
    std::mutex g_runtime_mutex;
    std::vector<ChatMessage> g_messages;
    std::uint64_t g_next_message_id = 1;
    std::unordered_set<std::string> g_ready_accounts;
    std::unordered_map<std::string, std::string> g_account_names;
    std::unordered_map<std::string, std::string> g_account_sessions;
    std::unordered_map<std::string, std::string> g_account_players;
    std::unordered_map<std::string, PlayerRuntime> g_players;
    std::unordered_map<std::string, KnownPlayerRecord> g_known_players;
    std::unordered_map<std::string, RateLimitState> g_rate_limits;
    std::unordered_map<std::string, LivePlayerSnapshot> g_live_player_snapshots;
    std::unordered_set<std::string> g_admin_accounts;
    std::unordered_set<std::string> g_moderator_accounts;
    std::unordered_set<std::string> g_muted_accounts;
    std::unordered_set<std::string> g_banned_accounts;
    std::unordered_set<std::string> g_whitelist_accounts;
    fs::path g_server_log_path;
    std::uintmax_t g_server_log_offset = 0;
    Clock::time_point g_last_runtime_snapshot_refresh{};

    HMODULE g_module{};
    SOCKET g_listen_socket = INVALID_SOCKET;
    std::thread g_http_thread;
    std::atomic_bool g_http_running{};
    std::atomic_bool g_http_started{};

    unsigned short g_port = 8765;
    std::size_t g_max_messages = 200;
    double g_near_radius_cm = 3000.0;
    std::size_t g_chat_rate_limit_count = 10;
    std::uint32_t g_chat_rate_limit_window_ms = 8000;
    std::uint32_t g_chat_min_interval_ms = 500;
    std::uint32_t g_command_min_interval_ms = 300;

    constexpr std::size_t MAX_MESSAGE_BYTES = 280;
    constexpr std::size_t MAX_SPEAKER_BYTES = 48;
    constexpr std::size_t MAX_ID_BYTES = 48;
    constexpr wchar_t MOD_VERSION[] = L"0.1.0-server-http";
    constexpr auto RUNTIME_SNAPSHOT_REFRESH_INTERVAL = std::chrono::milliseconds{400};

    FindAllOfFn g_find_all_of{};
    StaticFindObjectInternalSlowFn g_static_find_object{};
    UObjectProcessEventFn g_process_event{};
    UObjectGetNameFn g_get_name{};
    UObjectGetValuePtrByPropertyNameInChainFn g_get_value_ptr_by_property_name_in_chain{};
    AActorK2_GetActorLocationFn g_k2_get_actor_location{};
    UnrealFunction* g_get_r5_player_character_fn{};
    UnrealFunction* g_client_travel_fn{};
    std::atomic_bool g_runtime_exports_logged{};

    using StringViewType = std::wstring_view;
    struct OpaqueLua;

    class CppUserModBaseABI
    {
    public:
        virtual ~CppUserModBaseABI() = default;

        virtual auto on_update() -> void {}
        virtual auto on_unreal_init() -> void {}
        virtual auto on_ui_init() -> void {}
        virtual auto on_program_start() -> void {}

        virtual auto on_lua_start(StringViewType, OpaqueLua&, OpaqueLua&, OpaqueLua&, std::vector<OpaqueLua*>&) -> void {}
        virtual auto on_lua_start(OpaqueLua&, OpaqueLua&, OpaqueLua&, std::vector<OpaqueLua*>&) -> void {}
        virtual auto on_lua_stop(StringViewType, OpaqueLua&, OpaqueLua&, OpaqueLua&, std::vector<OpaqueLua*>&) -> void {}
        virtual auto on_lua_stop(OpaqueLua&, OpaqueLua&, OpaqueLua&, std::vector<OpaqueLua*>&) -> void {}

        virtual auto on_dll_load(StringViewType) -> void {}
        virtual auto render_tab() -> void {}

        virtual auto on_lua_start(StringViewType, OpaqueLua&, OpaqueLua&, OpaqueLua&, OpaqueLua*) -> void {}
        virtual auto on_lua_start(OpaqueLua&, OpaqueLua&, OpaqueLua&, OpaqueLua*) -> void {}
        virtual auto on_lua_stop(StringViewType, OpaqueLua&, OpaqueLua&, OpaqueLua&, OpaqueLua*) -> void {}
        virtual auto on_lua_stop(OpaqueLua&, OpaqueLua&, OpaqueLua&, OpaqueLua*) -> void {}

        virtual auto on_cpp_mods_loaded() -> void {}
    };

    auto module_path() -> fs::path
    {
        wchar_t buffer[MAX_PATH]{};
        const auto size = GetModuleFileNameW(g_module, buffer, MAX_PATH);
        if (size == 0 || size >= MAX_PATH)
        {
            return fs::current_path() / L"main.dll";
        }
        return fs::path{buffer};
    }

    auto mod_root_path() -> fs::path
    {
        const auto dll_path = module_path();
        const auto dll_dir = dll_path.parent_path();
        if (dll_dir.filename() == L"dlls")
        {
            return dll_dir.parent_path();
        }
        return dll_dir;
    }

    auto log_path() -> fs::path
    {
        return module_path().parent_path() / L"WindroseChatServerCpp.log";
    }

    auto chat_log_path() -> fs::path
    {
        return mod_root_path() / L"WindroseChatServer.log";
    }

    auto config_path() -> fs::path
    {
        return mod_root_path() / L"WRChat_Server.ini";
    }

    auto admins_path() -> fs::path
    {
        return mod_root_path() / L"WRChat_Admins.json";
    }

    auto bans_path() -> fs::path
    {
        return mod_root_path() / L"WRChat_Bans.json";
    }

    auto mutes_path() -> fs::path
    {
        return mod_root_path() / L"WRChat_Mutes.json";
    }

    auto whitelist_path() -> fs::path
    {
        return mod_root_path() / L"WRChat_Whitelist.json";
    }

    auto admin_log_path() -> fs::path
    {
        return mod_root_path() / L"WindroseChatAdmin.log";
    }

    auto players_path() -> fs::path
    {
        return mod_root_path() / L"WRChat_Players.json";
    }

    auto game_root_path() -> fs::path
    {
        auto path = module_path().parent_path();
        for (int i = 0; i < 6 && !path.empty(); ++i)
        {
            path = path.parent_path();
        }
        return path;
    }

    auto default_server_log_path() -> fs::path
    {
        return game_root_path() / L"Saved" / L"Logs" / L"R5.log";
    }

    auto trim(std::string value) -> std::string
    {
        auto not_space = [](unsigned char c) { return !std::isspace(c); };
        value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
        value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
        return value;
    }

    auto normalize_hex_id(std::string value) -> std::string
    {
        value = normalize_text(std::move(value), MAX_ID_BYTES);
        if (value.size() != 32)
        {
            return value;
        }

        for (char& ch : value)
        {
            const unsigned char current = static_cast<unsigned char>(ch);
            if (!std::isxdigit(current))
            {
                return value;
            }
            ch = static_cast<char>(std::toupper(current));
        }

        return value;
    }

    auto to_lower(std::string value) -> std::string
    {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return value;
    }

    auto normalize_chat_kind(std::string value) -> std::string
    {
        value = to_lower(normalize_text(std::move(value), 16));
        if (value == "notification" || value == "command" || value == "near")
        {
            return value;
        }
        return "global";
    }

    auto write_debug_console(std::wstring_view message) -> void
    {
        HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!handle || handle == INVALID_HANDLE_VALUE)
        {
            return;
        }

        DWORD mode{};
        if (!GetConsoleMode(handle, &mode))
        {
            return;
        }

        CONSOLE_SCREEN_BUFFER_INFO info{};
        const bool has_info = GetConsoleScreenBufferInfo(handle, &info);
        SetConsoleTextAttribute(handle, FOREGROUND_BLUE | FOREGROUND_GREEN | FOREGROUND_INTENSITY);

        std::wstring line = L"[WindroseChatServerCpp] ";
        line.append(message);
        line.push_back(L'\n');

        DWORD written{};
        WriteConsoleW(handle, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);

        if (has_info)
        {
            SetConsoleTextAttribute(handle, info.wAttributes);
        }
    }

    auto append_log(std::wstring_view message) -> void
    {
        std::scoped_lock lock{g_log_mutex};

        std::wofstream file{log_path(), std::ios::app};
        if (file)
        {
            file << L"[WindroseChatServerCpp] " << message << L"\n";
        }

        write_debug_console(message);
    }

    auto utf8_to_wstring(std::string_view value) -> std::wstring
    {
        if (value.empty())
        {
            return {};
        }

        int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
        UINT code_page = CP_UTF8;
        DWORD flags = MB_ERR_INVALID_CHARS;
        if (needed <= 0)
        {
            code_page = CP_ACP;
            flags = 0;
            needed = MultiByteToWideChar(code_page, flags, value.data(), static_cast<int>(value.size()), nullptr, 0);
        }
        if (needed <= 0)
        {
            return {};
        }

        std::wstring out(static_cast<std::size_t>(needed), L'\0');
        MultiByteToWideChar(code_page, flags, value.data(), static_cast<int>(value.size()), out.data(), needed);
        return out;
    }

    auto wstring_to_utf8(std::wstring_view value) -> std::string
    {
        if (value.empty())
        {
            return {};
        }

        const int needed = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
        if (needed <= 0)
        {
            return {};
        }

        std::string out(static_cast<std::size_t>(needed), '\0');
        WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed, nullptr, nullptr);
        return out;
    }

    auto json_escape(std::string_view value) -> std::string
    {
        std::string out;
        out.reserve(value.size() + 8);
        for (const unsigned char ch : value)
        {
            switch (ch)
            {
            case '\\': out += "\\\\"; break;
            case '\"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                out.push_back(static_cast<char>(ch));
                break;
            }
        }
        return out;
    }

    auto json_unescape(std::string_view value) -> std::string
    {
        std::string out;
        out.reserve(value.size());
        for (std::size_t i = 0; i < value.size(); ++i)
        {
            if (value[i] == '\\' && i + 1 < value.size())
            {
                const char next = value[++i];
                switch (next)
                {
                case '\\': out.push_back('\\'); break;
                case '"': out.push_back('"'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(next); break;
                }
            }
            else
            {
                out.push_back(value[i]);
            }
        }
        return out;
    }

    auto static_find_function(const wchar_t* path) -> UnrealFunction*
    {
        if (!g_static_find_object)
        {
            return nullptr;
        }

        return reinterpret_cast<UnrealFunction*>(g_static_find_object(nullptr, nullptr, path, false));
    }

    auto resolve_runtime_exports() -> bool
    {
        auto* ue4ss = GetModuleHandleW(L"UE4SS.dll");
        if (!ue4ss)
        {
            if (!g_runtime_exports_logged.exchange(true))
            {
                append_log(L"UE4SS.dll module handle not found");
            }
            return false;
        }

        g_find_all_of = reinterpret_cast<FindAllOfFn>(GetProcAddress(
                ue4ss,
                "?FindAllOf@UObjectGlobals@Unreal@RC@@YAXPEB_WAEAV?$vector@PEAVUObject@Unreal@RC@@V?$allocator@PEAVUObject@Unreal@RC@@@std@@@std@@@Z"));
        g_static_find_object = reinterpret_cast<StaticFindObjectInternalSlowFn>(GetProcAddress(
                ue4ss,
                "?StaticFindObject_InternalSlow@UObjectGlobals@Unreal@RC@@YAPEAVUObject@23@PEAVUClass@23@PEAV423@PEB_W_N@Z"));
        g_process_event = reinterpret_cast<UObjectProcessEventFn>(GetProcAddress(
                ue4ss,
                "?ProcessEvent@UObject@Unreal@RC@@QEAAXPEAVUFunction@23@PEAX@Z"));
        g_get_name = reinterpret_cast<UObjectGetNameFn>(GetProcAddress(
                ue4ss,
                "?GetName@UObject@Unreal@RC@@QEBA?AV?$basic_string@_WU?$char_traits@_W@std@@V?$allocator@_W@2@@std@@XZ"));
        g_get_value_ptr_by_property_name_in_chain = reinterpret_cast<UObjectGetValuePtrByPropertyNameInChainFn>(GetProcAddress(
                ue4ss,
                "?GetValuePtrByPropertyNameInChain@UObject@Unreal@RC@@QEAAPEAXPEB_W@Z"));
        g_k2_get_actor_location = reinterpret_cast<AActorK2_GetActorLocationFn>(GetProcAddress(
                ue4ss,
                "?K2_GetActorLocation@AActor@Unreal@RC@@QEAA?AUFVector@23@XZ"));

        if (!g_get_r5_player_character_fn && g_static_find_object)
        {
            g_get_r5_player_character_fn = static_find_function(L"/Script/R5.R5PlayerController:GetR5PlayerCharacter");
        }
        if (!g_client_travel_fn && g_static_find_object)
        {
            g_client_travel_fn = static_find_function(L"/Script/Engine.PlayerController:ClientTravel");
        }

        if (!g_runtime_exports_logged.exchange(true))
        {
            append_log(L"runtime exports FindAllOf=" + std::wstring{g_find_all_of ? L"ok" : L"missing"} +
                       L" StaticFindObject=" + (g_static_find_object ? L"ok" : L"missing") +
                       L" ProcessEvent=" + (g_process_event ? L"ok" : L"missing") +
                       L" GetName=" + (g_get_name ? L"ok" : L"missing") +
                       L" GetValuePtrByPropertyNameInChain=" + (g_get_value_ptr_by_property_name_in_chain ? L"ok" : L"missing") +
                       L" K2_GetActorLocation=" + (g_k2_get_actor_location ? L"ok" : L"missing") +
                       L" GetR5PlayerCharacter=" + (g_get_r5_player_character_fn ? L"ok" : L"missing") +
                       L" ClientTravel=" + (g_client_travel_fn ? L"ok" : L"missing"));
        }

        const bool base_ready = g_find_all_of && g_static_find_object && g_process_event && g_get_name && g_k2_get_actor_location;
        if constexpr (kEnableNearChat)
        {
            return base_ready && g_get_r5_player_character_fn;
        }
        return base_ready;
    }

    auto process_event_seh(UnrealObject* object, UnrealFunction* function, void* params) -> bool
    {
        if (!object || !function || !g_process_event)
        {
            return false;
        }

        __try
        {
            g_process_event(object, function, params);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    auto try_get_object_name(UnrealObject* object) -> std::optional<std::string>
    {
        if (!object || !g_get_name)
        {
            return std::nullopt;
        }

        std::wstring name = g_get_name(object);
        std::string utf8 = normalize_text(wstring_to_utf8(name), 128);
        if (!utf8.empty())
        {
            return utf8;
        }
        return std::nullopt;
    }

    auto try_get_actor_location(UnrealObject* object, UnrealVector& location) -> bool
    {
        if (!object || !g_k2_get_actor_location)
        {
            return false;
        }

        __try
        {
            location = g_k2_get_actor_location(reinterpret_cast<UnrealActor*>(object));
            return std::isfinite(location.X) && std::isfinite(location.Y) && std::isfinite(location.Z);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    auto class_name_from_instance_name(std::string_view instance_name) -> std::string
    {
        const std::size_t last_underscore = instance_name.rfind('_');
        if (last_underscore == std::string::npos || last_underscore + 1 >= instance_name.size())
        {
            return normalize_text(std::string(instance_name), 96);
        }

        const std::string_view numeric_suffix = instance_name.substr(last_underscore + 1);
        if (!std::all_of(numeric_suffix.begin(), numeric_suffix.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; }))
        {
            return normalize_text(std::string(instance_name), 96);
        }

        return normalize_text(std::string(instance_name.substr(0, last_underscore)), 96);
    }

    auto load_config() -> void
    {
        g_port = 8765;
        g_max_messages = 200;
        g_near_radius_cm = 3000.0;
        g_chat_rate_limit_count = 10;
        g_chat_rate_limit_window_ms = 8000;
        g_chat_min_interval_ms = 500;
        g_command_min_interval_ms = 300;
        g_server_log_path.clear();

        std::ifstream file{config_path()};
        if (!file)
        {
            g_server_log_path = default_server_log_path();
            return;
        }

        std::string line;
        while (std::getline(file, line))
        {
            line = trim(line);
            if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[')
            {
                continue;
            }

            const auto equals = line.find('=');
            if (equals == std::string::npos)
            {
                continue;
            }

            const std::string key = to_lower(trim(line.substr(0, equals)));
            const std::string value = trim(line.substr(equals + 1));
            if (value.empty())
            {
                continue;
            }

            if (key == "port" || key == "chatport" || key == "chat_port")
            {
                g_port = static_cast<unsigned short>(std::stoi(value));
            }
            else if (key == "maxmessages" || key == "max_messages")
            {
                g_max_messages = std::max<std::size_t>(10, static_cast<std::size_t>(std::stoul(value)));
            }
            else if (key == "serverlogpath" || key == "server_log_path")
            {
                g_server_log_path = utf8_to_wstring(value);
            }
            else if (key == "nearradius" || key == "near_radius" || key == "near_radius_cm")
            {
                g_near_radius_cm = std::max(100.0, std::stod(value));
            }
            else if (key == "chatratelimitcount" || key == "chat_rate_limit_count")
            {
                g_chat_rate_limit_count = std::max<std::size_t>(1, static_cast<std::size_t>(std::stoul(value)));
            }
            else if (key == "chatratelimitwindowms" || key == "chat_rate_limit_window_ms")
            {
                g_chat_rate_limit_window_ms = std::max<std::uint32_t>(1000u, static_cast<std::uint32_t>(std::stoul(value)));
            }
            else if (key == "chatminintervalms" || key == "chat_min_interval_ms")
            {
                g_chat_min_interval_ms = static_cast<std::uint32_t>(std::stoul(value));
            }
            else if (key == "commandminintervalms" || key == "command_min_interval_ms")
            {
                g_command_min_interval_ms = static_cast<std::uint32_t>(std::stoul(value));
            }
        }

        if (g_server_log_path.empty())
        {
            g_server_log_path = default_server_log_path();
        }
    }

    auto extract_id_after_pattern(std::string_view line, std::string_view pattern) -> std::string
    {
        const std::size_t start = line.find(pattern);
        if (start == std::string::npos)
        {
            return {};
        }

        std::string id;
        id.reserve(32);
        for (std::size_t i = start + pattern.size(); i < line.size() && id.size() < 32; ++i)
        {
            const unsigned char ch = static_cast<unsigned char>(line[i]);
            if (std::isxdigit(ch))
            {
                id.push_back(static_cast<char>(std::toupper(ch)));
            }
            else if (!id.empty())
            {
                break;
            }
        }

        return id.size() == 32 ? id : std::string{};
    }

    auto extract_account_id(std::string_view line) -> std::string
    {
        constexpr std::string_view patterns[] = {
            "AccountId '",
            "AccountId ",
        };

        for (const auto pattern : patterns)
        {
            const std::size_t start = line.find(pattern);
            if (start == std::string::npos)
            {
                continue;
            }

            std::string id;
            id.reserve(32);
            for (std::size_t i = start + pattern.size(); i < line.size() && id.size() < 32; ++i)
            {
                const unsigned char ch = static_cast<unsigned char>(line[i]);
                if (std::isxdigit(ch))
                {
                    id.push_back(static_cast<char>(std::toupper(ch)));
                }
                else if (!id.empty())
                {
                    break;
                }
            }

            if (id.size() == 32)
            {
                return id;
            }
        }

        return {};
    }

    auto extract_player_id(std::string_view line) -> std::string
    {
        constexpr std::string_view patterns[] = {
            "DefaultPlayerId '",
            "CurrentPlayerId ",
            "PlayerId ",
        };

        for (const auto pattern : patterns)
        {
            if (const std::string id = extract_id_after_pattern(line, pattern); !id.empty())
            {
                return id;
            }
        }

        return {};
    }

    auto extract_account_name(std::string_view line) -> std::string
    {
        constexpr std::string_view patterns[] = {
            "AccountName '",
            "Name '",
        };

        for (const auto pattern : patterns)
        {
            const std::size_t start = line.find(pattern);
            if (start == std::string::npos)
            {
                continue;
            }

            const std::size_t value_start = start + pattern.size();
            const std::size_t value_end = line.find('\'', value_start);
            if (value_end == std::string::npos || value_end <= value_start)
            {
                continue;
            }

            std::string value{line.substr(value_start, value_end - value_start)};
            value = trim(value);
            if (value.size() > MAX_SPEAKER_BYTES)
            {
                value.resize(MAX_SPEAKER_BYTES);
                value = trim(value);
            }
            return value;
        }

        return {};
    }

    auto extract_session_id(std::string_view line) -> std::string
    {
        constexpr std::string_view patterns[] = {
            "BLPlayerSessionId '",
            "BLPlayerSessionId ",
            "?BLPlayerSessionId=",
            "Address R5:",
            "NetAddress 'R5:",
            "RemoteAddr: R5:",
        };

        for (const auto pattern : patterns)
        {
            const std::size_t start = line.find(pattern);
            if (start == std::string::npos)
            {
                continue;
            }

            std::string id;
            id.reserve(32);
            for (std::size_t i = start + pattern.size(); i < line.size() && id.size() < 32; ++i)
            {
                const unsigned char ch = static_cast<unsigned char>(line[i]);
                if (std::isxdigit(ch))
                {
                    id.push_back(static_cast<char>(std::toupper(ch)));
                }
                else if (!id.empty())
                {
                    break;
                }
            }

            if (id.size() == 32)
            {
                return id;
            }
        }

        return {};
    }

    auto extract_named_object(std::string_view line, std::string_view pattern) -> std::string
    {
        const std::size_t start = line.find(pattern);
        if (start == std::string::npos)
        {
            return {};
        }

        std::size_t cursor = start + pattern.size();
        while (cursor < line.size() && (line[cursor] == '\'' || line[cursor] == '"' || std::isspace(static_cast<unsigned char>(line[cursor]))))
        {
            ++cursor;
        }

        std::string value;
        value.reserve(96);
        while (cursor < line.size())
        {
            const unsigned char ch = static_cast<unsigned char>(line[cursor]);
            if (std::isalnum(ch) || ch == '_')
            {
                value.push_back(static_cast<char>(ch));
                ++cursor;
                continue;
            }

            if (!value.empty())
            {
                break;
            }

            ++cursor;
        }

        value = normalize_text(std::move(value), 96);
        if (value == "nullptr")
        {
            return {};
        }
        return value;
    }

    auto extract_controller_name(std::string_view line) -> std::string
    {
        return extract_named_object(line, "PlayerController ");
    }

    auto extract_player_state_name(std::string_view line) -> std::string
    {
        return extract_named_object(line, "PlayerState ");
    }

    auto extract_character_name(std::string_view line) -> std::string
    {
        return extract_named_object(line, "Character ");
    }

    auto extract_json_string_array(std::string_view json, std::string_view key) -> std::unordered_set<std::string>
    {
        std::unordered_set<std::string> values;
        const std::string needle = "\"" + std::string(key) + "\"";
        const std::size_t key_pos = json.find(needle);
        if (key_pos == std::string::npos)
        {
            return values;
        }

        const std::size_t open_pos = json.find('[', key_pos + needle.size());
        if (open_pos == std::string::npos)
        {
            return values;
        }

        const std::size_t close_pos = json.find(']', open_pos + 1);
        if (close_pos == std::string::npos || close_pos <= open_pos)
        {
            return values;
        }

        const std::string_view body = json.substr(open_pos + 1, close_pos - open_pos - 1);
        std::size_t cursor = 0;
        while (cursor < body.size())
        {
            const std::size_t quote_start = body.find('"', cursor);
            if (quote_start == std::string::npos)
            {
                break;
            }
            const std::size_t quote_end = body.find('"', quote_start + 1);
            if (quote_end == std::string::npos)
            {
                break;
            }

            std::string value{body.substr(quote_start + 1, quote_end - quote_start - 1)};
            value = normalize_text(std::move(value), MAX_ID_BYTES);
            if (!value.empty())
            {
                values.insert(value);
            }
            cursor = quote_end + 1;
        }

        return values;
    }

    auto load_json_file(const fs::path& path) -> std::string
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            return {};
        }

        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    auto extract_json_string_field(std::string_view json, std::string_view key) -> std::string
    {
        const std::string needle = "\"" + std::string(key) + "\"";
        const std::size_t key_pos = json.find(needle);
        if (key_pos == std::string::npos)
        {
            return {};
        }

        const std::size_t colon_pos = json.find(':', key_pos + needle.size());
        if (colon_pos == std::string::npos)
        {
            return {};
        }

        const std::size_t first_quote = json.find('"', colon_pos + 1);
        if (first_quote == std::string::npos)
        {
            return {};
        }

        std::string raw;
        bool escaped = false;
        for (std::size_t i = first_quote + 1; i < json.size(); ++i)
        {
            const char ch = json[i];
            if (escaped)
            {
                raw.push_back(ch);
                escaped = false;
                continue;
            }
            if (ch == '\\')
            {
                raw.push_back(ch);
                escaped = true;
                continue;
            }
            if (ch == '"')
            {
                return json_unescape(raw);
            }
            raw.push_back(ch);
        }

        return {};
    }

    auto extract_json_uint64_field(std::string_view json, std::string_view key) -> std::uint64_t
    {
        const std::string needle = "\"" + std::string(key) + "\"";
        const std::size_t key_pos = json.find(needle);
        if (key_pos == std::string::npos)
        {
            return 0;
        }

        const std::size_t colon_pos = json.find(':', key_pos + needle.size());
        if (colon_pos == std::string::npos)
        {
            return 0;
        }

        std::size_t begin = colon_pos + 1;
        while (begin < json.size() && std::isspace(static_cast<unsigned char>(json[begin])))
        {
            ++begin;
        }

        std::size_t end = begin;
        while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end])))
        {
            ++end;
        }

        if (end <= begin)
        {
            return 0;
        }

        try
        {
            return static_cast<std::uint64_t>(std::stoull(std::string(json.substr(begin, end - begin))));
        }
        catch (...)
        {
            return 0;
        }
    }

    auto save_named_array_json(const fs::path& path, std::string_view key, const std::unordered_set<std::string>& values) -> void
    {
        std::vector<std::string> ordered(values.begin(), values.end());
        std::sort(ordered.begin(), ordered.end());

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            return;
        }

        file << "{\n";
        file << "  \"_comment\": \"Use Windrose AccountId values here, not SteamID and not player name.\",\n";
        file << "  \"_accountId_format\": \"32 uppercase hex characters, for example C15B5A2947B18BCAED06C3A316BE21B4\",\n";
        file << "  \"_where_to_find_it\": \"Server logs contain lines with Name and AccountId. Example: Name 'Joker Cer'. AccountId 'C15B5A2947B18BCAED06C3A316BE21B4'.\",\n";
        file << "  \"" << key << "\": [";
        if (!ordered.empty())
        {
            file << "\n";
            for (std::size_t i = 0; i < ordered.size(); ++i)
            {
                file << "    \"" << ordered[i] << "\"";
                if (i + 1 < ordered.size())
                {
                    file << ",";
                }
                file << "\n";
            }
            file << "  ";
        }
        file << "]\n}\n";
    }

    auto save_admins_json() -> void
    {
        std::scoped_lock lock{g_acl_mutex};
        std::vector<std::string> admins(g_admin_accounts.begin(), g_admin_accounts.end());
        std::vector<std::string> moderators(g_moderator_accounts.begin(), g_moderator_accounts.end());
        std::sort(admins.begin(), admins.end());
        std::sort(moderators.begin(), moderators.end());

        std::ofstream file(admins_path(), std::ios::binary | std::ios::trunc);
        if (!file)
        {
            return;
        }

        auto write_array = [&](std::string_view key, const std::vector<std::string>& values, bool trailing_comma)
        {
            file << "  \"" << key << "\": [";
            if (!values.empty())
            {
                file << "\n";
                for (std::size_t i = 0; i < values.size(); ++i)
                {
                    file << "    \"" << values[i] << "\"";
                    if (i + 1 < values.size())
                    {
                        file << ",";
                    }
                    file << "\n";
                }
                file << "  ";
            }
            file << "]";
            if (trailing_comma)
            {
                file << ",";
            }
            file << "\n";
        };

        file << "{\n";
        file << "  \"_comment\": \"Use Windrose AccountId values here, not SteamID and not player name.\",\n";
        file << "  \"_roles\": \"admins > moderators > players\",\n";
        file << "  \"_accountId_format\": \"32 uppercase hex characters, for example C15B5A2947B18BCAED06C3A316BE21B4\",\n";
        file << "  \"_where_to_find_it\": \"Server logs contain lines with Name and AccountId. Example: Name 'Joker Cer'. AccountId 'C15B5A2947B18BCAED06C3A316BE21B4'.\",\n";
        write_array("admins", admins, true);
        write_array("moderators", moderators, false);
        file << "}\n";
    }

    auto load_known_players_file() -> void
    {
        const std::string json = load_json_file(players_path());
        if (json.empty())
        {
            return;
        }

        const std::string needle = "\"players\"";
        const std::size_t key_pos = json.find(needle);
        if (key_pos == std::string::npos)
        {
            return;
        }

        const std::size_t open_pos = json.find('[', key_pos + needle.size());
        const std::size_t close_pos = json.find(']', open_pos == std::string::npos ? key_pos : open_pos + 1);
        if (open_pos == std::string::npos || close_pos == std::string::npos || close_pos <= open_pos)
        {
            return;
        }

        std::unordered_map<std::string, KnownPlayerRecord> loaded;
        std::string_view body{json.data() + open_pos + 1, close_pos - open_pos - 1};
        std::size_t cursor = 0;

        while (cursor < body.size())
        {
            const std::size_t object_start = body.find('{', cursor);
            if (object_start == std::string::npos)
            {
                break;
            }

            int depth = 0;
            bool in_string = false;
            bool escaped = false;
            std::size_t object_end = std::string::npos;
            for (std::size_t i = object_start; i < body.size(); ++i)
            {
                const char ch = body[i];
                if (in_string)
                {
                    if (escaped)
                    {
                        escaped = false;
                    }
                    else if (ch == '\\')
                    {
                        escaped = true;
                    }
                    else if (ch == '"')
                    {
                        in_string = false;
                    }
                    continue;
                }

                if (ch == '"')
                {
                    in_string = true;
                    continue;
                }
                if (ch == '{')
                {
                    ++depth;
                    continue;
                }
                if (ch == '}')
                {
                    --depth;
                    if (depth == 0)
                    {
                        object_end = i;
                        break;
                    }
                }
            }

            if (object_end == std::string::npos || object_end <= object_start)
            {
                break;
            }

            std::string_view object = body.substr(object_start, object_end - object_start + 1);
            KnownPlayerRecord record;
            record.account_id = normalize_hex_id(extract_json_string_field(object, "accountId"));
            if (!record.account_id.empty())
            {
                record.name = normalize_text(extract_json_string_field(object, "name"), MAX_SPEAKER_BYTES);
                record.player_id = normalize_hex_id(extract_json_string_field(object, "playerId"));
                record.last_session_id = normalize_hex_id(extract_json_string_field(object, "lastSessionId"));
                record.first_seen_unix = static_cast<std::time_t>(extract_json_uint64_field(object, "firstSeenUnix"));
                record.last_seen_unix = static_cast<std::time_t>(extract_json_uint64_field(object, "lastSeenUnix"));
                record.seen_count = extract_json_uint64_field(object, "seenCount");
                loaded[record.account_id] = std::move(record);
            }

            cursor = object_end + 1;
        }

        std::scoped_lock lock{g_known_players_mutex};
        g_known_players = std::move(loaded);
    }

    auto save_known_players_file() -> void
    {
        std::vector<KnownPlayerRecord> ordered;
        {
            std::scoped_lock lock{g_known_players_mutex};
            ordered.reserve(g_known_players.size());
            for (const auto& [_, record] : g_known_players)
            {
                ordered.push_back(record);
            }
        }

        std::sort(ordered.begin(), ordered.end(), [](const KnownPlayerRecord& lhs, const KnownPlayerRecord& rhs) {
            return lhs.account_id < rhs.account_id;
        });

        std::ofstream file(players_path(), std::ios::binary | std::ios::trunc);
        if (!file)
        {
            return;
        }

        file << "{\n";
        file << "  \"_comment\": \"Auto-generated known players list. Use Windrose AccountId values here, not SteamID.\",\n";
        file << "  \"_accountId_format\": \"32 uppercase hex characters, for example C15B5A2947B18BCAED06C3A316BE21B4\",\n";
        file << "  \"_source\": \"Built from dedicated server logs and live chat sessions.\",\n";
        file << "  \"players\": [";
        if (!ordered.empty())
        {
            file << "\n";
            for (std::size_t i = 0; i < ordered.size(); ++i)
            {
                const auto& record = ordered[i];
                file << "    {\n";
                file << "      \"accountId\": \"" << json_escape(record.account_id) << "\",\n";
                file << "      \"name\": \"" << json_escape(record.name) << "\",\n";
                file << "      \"playerId\": \"" << json_escape(record.player_id) << "\",\n";
                file << "      \"lastSessionId\": \"" << json_escape(record.last_session_id) << "\",\n";
                file << "      \"firstSeenUnix\": " << static_cast<std::uint64_t>(record.first_seen_unix) << ",\n";
                file << "      \"lastSeenUnix\": " << static_cast<std::uint64_t>(record.last_seen_unix) << ",\n";
                file << "      \"seenCount\": " << record.seen_count << "\n";
                file << "    }";
                if (i + 1 < ordered.size())
                {
                    file << ",";
                }
                file << "\n";
            }
            file << "  ";
        }
        file << "]\n}\n";
    }

    auto ensure_default_players_file() -> void
    {
        if (!fs::exists(players_path()))
        {
            save_known_players_file();
        }
    }

    auto upsert_known_player(const std::string& account_id, const std::string& account_name, const std::string& player_id, const std::string& session_id, Clock::time_point now) -> void
    {
        if (account_id.empty())
        {
            return;
        }

        bool changed = false;
        {
            std::scoped_lock lock{g_known_players_mutex};
            auto& record = g_known_players[account_id];
            if (record.account_id.empty())
            {
                record.account_id = account_id;
                record.first_seen_unix = Clock::to_time_t(now);
                record.last_seen_unix = record.first_seen_unix;
                record.seen_count = 1;
                changed = true;
            }

            if (!account_name.empty() && record.name != account_name)
            {
                record.name = normalize_text(account_name, MAX_SPEAKER_BYTES);
                changed = true;
            }

            if (!player_id.empty() && record.player_id != player_id)
            {
                record.player_id = normalize_hex_id(player_id);
                changed = true;
            }

            if (!session_id.empty() && record.last_session_id != session_id)
            {
                if (!record.last_session_id.empty())
                {
                    ++record.seen_count;
                }
                record.last_session_id = normalize_hex_id(session_id);
                record.last_seen_unix = Clock::to_time_t(now);
                changed = true;
            }

            if (record.last_seen_unix == 0)
            {
                record.last_seen_unix = Clock::to_time_t(now);
                changed = true;
            }
        }

        if (changed)
        {
            save_known_players_file();
        }
    }

    auto ensure_default_json_files() -> void
    {
        if (!fs::exists(admins_path()))
        {
            save_admins_json();
        }
        if (!fs::exists(bans_path()))
        {
            save_named_array_json(bans_path(), "accounts", g_banned_accounts);
        }
        if (!fs::exists(mutes_path()))
        {
            save_named_array_json(mutes_path(), "accounts", g_muted_accounts);
        }
        if (!fs::exists(whitelist_path()))
        {
            save_named_array_json(whitelist_path(), "accounts", g_whitelist_accounts);
        }
        ensure_default_players_file();
    }

    auto load_acl_files() -> void
    {
        std::unordered_set<std::string> admins;
        std::unordered_set<std::string> moderators;
        std::unordered_set<std::string> bans;
        std::unordered_set<std::string> mutes;
        std::unordered_set<std::string> whitelist;

        const std::string admins_json = load_json_file(admins_path());
        if (!admins_json.empty())
        {
            admins = extract_json_string_array(admins_json, "admins");
            moderators = extract_json_string_array(admins_json, "moderators");
            const auto legacy_owners = extract_json_string_array(admins_json, "owners");
            admins.insert(legacy_owners.begin(), legacy_owners.end());
        }

        const std::string bans_json = load_json_file(bans_path());
        if (!bans_json.empty())
        {
            bans = extract_json_string_array(bans_json, "accounts");
        }

        const std::string mutes_json = load_json_file(mutes_path());
        if (!mutes_json.empty())
        {
            mutes = extract_json_string_array(mutes_json, "accounts");
        }

        const std::string whitelist_json = load_json_file(whitelist_path());
        if (!whitelist_json.empty())
        {
            whitelist = extract_json_string_array(whitelist_json, "accounts");
        }

        {
            std::scoped_lock lock{g_acl_mutex};
            g_admin_accounts = std::move(admins);
            g_moderator_accounts = std::move(moderators);
            g_banned_accounts = std::move(bans);
            g_muted_accounts = std::move(mutes);
            g_whitelist_accounts = std::move(whitelist);
        }

        ensure_default_json_files();
    }

    auto save_account_set_file(const fs::path& path, const std::unordered_set<std::string>& values) -> void
    {
        save_named_array_json(path, "accounts", values);
    }

    auto set_muted_account(const std::string& account_id, bool enabled) -> bool
    {
        std::unordered_set<std::string> snapshot;
        bool changed = false;
        {
            std::scoped_lock lock{g_acl_mutex};
            if (enabled)
            {
                changed = g_muted_accounts.insert(account_id).second;
            }
            else
            {
                changed = g_muted_accounts.erase(account_id) > 0;
            }
            snapshot = g_muted_accounts;
        }

        if (changed)
        {
            save_account_set_file(mutes_path(), snapshot);
        }
        return changed;
    }

    auto set_banned_account(const std::string& account_id, bool enabled) -> bool
    {
        std::unordered_set<std::string> snapshot;
        bool changed = false;
        {
            std::scoped_lock lock{g_acl_mutex};
            if (enabled)
            {
                changed = g_banned_accounts.insert(account_id).second;
            }
            else
            {
                changed = g_banned_accounts.erase(account_id) > 0;
            }
            snapshot = g_banned_accounts;
        }

        if (changed)
        {
            save_account_set_file(bans_path(), snapshot);
        }
        return changed;
    }

    auto set_whitelisted_account(const std::string& account_id, bool enabled) -> bool
    {
        std::unordered_set<std::string> snapshot;
        bool changed = false;
        {
            std::scoped_lock lock{g_acl_mutex};
            if (enabled)
            {
                changed = g_whitelist_accounts.insert(account_id).second;
            }
            else
            {
                changed = g_whitelist_accounts.erase(account_id) > 0;
            }
            snapshot = g_whitelist_accounts;
        }

        if (changed)
        {
            save_account_set_file(whitelist_path(), snapshot);
        }
        return changed;
    }

    auto snapshot_whitelist_accounts() -> std::vector<std::string>
    {
        std::vector<std::string> snapshot;
        {
            std::scoped_lock lock{g_acl_mutex};
            snapshot.assign(g_whitelist_accounts.begin(), g_whitelist_accounts.end());
        }
        std::sort(snapshot.begin(), snapshot.end());
        return snapshot;
    }

    auto snapshot_admin_accounts() -> std::vector<std::string>
    {
        std::vector<std::string> snapshot;
        {
            std::scoped_lock lock{g_acl_mutex};
            snapshot.assign(g_admin_accounts.begin(), g_admin_accounts.end());
        }
        std::sort(snapshot.begin(), snapshot.end());
        return snapshot;
    }

    auto snapshot_moderator_accounts() -> std::vector<std::string>
    {
        std::vector<std::string> snapshot;
        {
            std::scoped_lock lock{g_acl_mutex};
            snapshot.assign(g_moderator_accounts.begin(), g_moderator_accounts.end());
        }
        std::sort(snapshot.begin(), snapshot.end());
        return snapshot;
    }

    auto snapshot_banned_accounts() -> std::vector<std::string>
    {
        std::vector<std::string> snapshot;
        {
            std::scoped_lock lock{g_acl_mutex};
            snapshot.assign(g_banned_accounts.begin(), g_banned_accounts.end());
        }
        std::sort(snapshot.begin(), snapshot.end());
        return snapshot;
    }

    auto snapshot_muted_accounts() -> std::vector<std::string>
    {
        std::vector<std::string> snapshot;
        {
            std::scoped_lock lock{g_acl_mutex};
            snapshot.assign(g_muted_accounts.begin(), g_muted_accounts.end());
        }
        std::sort(snapshot.begin(), snapshot.end());
        return snapshot;
    }

    auto role_for_account(const std::string& account_id) -> AdminRole
    {
        std::scoped_lock lock{g_acl_mutex};
        if (g_admin_accounts.contains(account_id))
        {
            return AdminRole::Admin;
        }
        if (g_moderator_accounts.contains(account_id))
        {
            return AdminRole::Moderator;
        }
        return AdminRole::Player;
    }

    auto role_name(AdminRole role) -> std::string_view
    {
        switch (role)
        {
        case AdminRole::Admin: return "admin";
        case AdminRole::Moderator: return "moderator";
        default: return "player";
        }
    }

    auto is_whitelist_enabled() -> bool
    {
        std::scoped_lock lock{g_acl_mutex};
        return !g_whitelist_accounts.empty();
    }

    auto is_account_allowed_by_acl(const std::string& account_id) -> bool
    {
        std::scoped_lock lock{g_acl_mutex};
        if (account_id.empty())
        {
            return false;
        }
        if (g_banned_accounts.contains(account_id))
        {
            return false;
        }
        const bool whitelist_enabled = !g_whitelist_accounts.empty();
        if (whitelist_enabled && !g_whitelist_accounts.contains(account_id))
        {
            return false;
        }
        return true;
    }

    auto is_account_muted(const std::string& account_id) -> bool
    {
        std::scoped_lock lock{g_acl_mutex};
        return !account_id.empty() && g_muted_accounts.contains(account_id);
    }

    auto append_admin_log(std::string_view actor_name, std::string_view actor_account_id, std::string_view action, std::string_view target, std::string_view details) -> void
    {
        std::ofstream file(admin_log_path(), std::ios::app | std::ios::binary);
        if (!file)
        {
            return;
        }

        const std::time_t raw = Clock::to_time_t(Clock::now());
        file << raw
             << "\tactor=" << actor_name
             << "\tacc=" << actor_account_id
             << "\taction=" << action
             << "\ttarget=" << target
             << "\tdetails=" << details
             << "\n";
    }

    auto emit_system_account_message(const std::string& account_id, const std::string& fallback_name, const std::string& suffix) -> void
    {
        std::string resolved_name = fallback_name;
        {
            std::scoped_lock lock{g_access_mutex};
            if (resolved_name.empty())
            {
                const auto it = g_account_names.find(account_id);
                if (it != g_account_names.end())
                {
                    resolved_name = it->second;
                }
            }
        }

        resolved_name = normalize_text(std::move(resolved_name), MAX_SPEAKER_BYTES);
        if (resolved_name.empty())
        {
            resolved_name = "Player";
        }

        add_message({}, resolved_name + suffix, account_id, {}, true, "notification");
    }

    auto update_account_access_from_line(const std::string& line) -> void
    {
        const std::string account_id = extract_account_id(line);
        if (account_id.empty())
        {
            return;
        }

        const std::string account_name = extract_account_name(line);
        const std::string session_id = extract_session_id(line);
        const std::string player_id = extract_player_id(line);
        const std::string controller_name = extract_controller_name(line);
        const std::string player_state_name = extract_player_state_name(line);
        const std::string character_name = extract_character_name(line);
        const auto now = Clock::now();

        upsert_known_player(account_id, account_name, player_id, session_id, now);

        const bool ready =
            line.find("Client id ReadyToPlay. AccountId") != std::string::npos ||
            line.find("Change state WaitingForClientIsReady => ReadyToPlay") != std::string::npos;

        const bool disconnected =
            line.find("Disconnect AccountId") != std::string::npos ||
            line.find("Account disconnected. AccountId") != std::string::npos ||
            line.find("Account farewell received. AccountId") != std::string::npos ||
            line.find("Reason 'BL disconnected'") != std::string::npos;

        if (!ready && !disconnected)
        {
            if (!account_name.empty() || !session_id.empty() || !player_id.empty() || !controller_name.empty() || !player_state_name.empty() || !character_name.empty())
            {
                std::scoped_lock lock{g_access_mutex};
                if (!account_name.empty())
                {
                    g_account_names[account_id] = account_name;
                }
                if (!session_id.empty())
                {
                    g_account_sessions[account_id] = session_id;
                }
                if (!player_id.empty())
                {
                    g_account_players[account_id] = player_id;
                }

                auto& player = g_players[account_id];
                if (player.account_id.empty())
                {
                    player.account_id = account_id;
                    player.connected_at = now;
                }
                else if (!session_id.empty() && session_id != player.session_id)
                {
                    player.connected_at = now;
                }
                player.last_seen = now;
                if (!account_name.empty())
                {
                    player.name = account_name;
                }
                if (!session_id.empty())
                {
                    player.session_id = session_id;
                }
                if (!player_id.empty())
                {
                    player.player_id = player_id;
                }
                if (!controller_name.empty())
                {
                    player.controller_name = controller_name;
                }
                if (!player_state_name.empty())
                {
                    player.player_state_name = player_state_name;
                }
                if (!character_name.empty())
                {
                    player.character_name = character_name;
                }
            }
            return;
        }

        bool became_ready = false;
        bool became_disconnected = false;
        std::string event_name;
        {
            std::scoped_lock lock{g_access_mutex};
            if (!account_name.empty())
            {
                g_account_names[account_id] = account_name;
            }
            if (!session_id.empty())
            {
                g_account_sessions[account_id] = session_id;
            }
            if (!player_id.empty())
            {
                g_account_players[account_id] = player_id;
            }

            auto& player = g_players[account_id];
            if (player.account_id.empty())
            {
                player.account_id = account_id;
                player.connected_at = now;
            }
            else if (!session_id.empty() && session_id != player.session_id)
            {
                player.connected_at = now;
            }
            player.last_seen = now;
            if (!account_name.empty())
            {
                player.name = account_name;
            }
            if (!session_id.empty())
            {
                player.session_id = session_id;
            }
            if (!player_id.empty())
            {
                player.player_id = player_id;
            }
            if (!controller_name.empty())
            {
                player.controller_name = controller_name;
            }
            if (!player_state_name.empty())
            {
                player.player_state_name = player_state_name;
            }
            if (!character_name.empty())
            {
                player.character_name = character_name;
            }

            if (ready)
            {
                const auto [_, inserted] = g_ready_accounts.insert(account_id);
                became_ready = inserted;
                player.ready = true;
                if (player.ready_at.time_since_epoch().count() == 0 || inserted)
                {
                    player.ready_at = now;
                }
                if (became_ready)
                {
                    const auto name_it = g_account_names.find(account_id);
                    if (name_it != g_account_names.end() && !name_it->second.empty())
                    {
                        event_name = name_it->second;
                    }
                }
            }

            if (disconnected)
            {
                became_disconnected = g_ready_accounts.erase(account_id) > 0;
                g_account_sessions.erase(account_id);
                player.ready = false;
                player.session_id.clear();
                if (became_disconnected && event_name.empty())
                {
                    const auto name_it = g_account_names.find(account_id);
                    if (name_it != g_account_names.end() && !name_it->second.empty())
                    {
                        event_name = name_it->second;
                    }
                }
            }
        }

        if (disconnected)
        {
            std::scoped_lock rate_lock{g_rate_limit_mutex};
            g_rate_limits.erase(account_id);
        }

        if (became_ready)
        {
            emit_system_account_message(account_id, event_name, " joined the server");
        }

        if (became_disconnected)
        {
            emit_system_account_message(account_id, event_name, " left the server");
        }
    }

    auto refresh_access_state() -> void
    {
        if (g_server_log_path.empty())
        {
            g_server_log_path = default_server_log_path();
        }

        std::error_code ec;
        if (!fs::exists(g_server_log_path, ec) || ec)
        {
            return;
        }

        const std::uintmax_t file_size = fs::file_size(g_server_log_path, ec);
        if (ec)
        {
            return;
        }

        if (file_size < g_server_log_offset)
        {
            std::scoped_lock lock{g_access_mutex};
            g_ready_accounts.clear();
            g_account_names.clear();
            g_account_sessions.clear();
            g_account_players.clear();
            g_players.clear();
            g_server_log_offset = 0;
        }

        if (file_size == g_server_log_offset)
        {
            return;
        }

        std::ifstream file{g_server_log_path, std::ios::binary};
        if (!file)
        {
            return;
        }

        file.seekg(static_cast<std::streamoff>(g_server_log_offset), std::ios::beg);
        std::string chunk(static_cast<std::size_t>(file_size - g_server_log_offset), '\0');
        file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        chunk.resize(static_cast<std::size_t>(file.gcount()));
        g_server_log_offset = file_size;

        std::istringstream lines{chunk};
        std::string line;
        while (std::getline(lines, line))
        {
            update_account_access_from_line(line);
        }
    }

    auto is_account_ready(const std::string& account_id) -> bool
    {
        if (account_id.empty())
        {
            return false;
        }

        refresh_access_state();
        std::scoped_lock lock{g_access_mutex};
        return g_ready_accounts.contains(account_id);
    }

    auto is_account_session_ready(const std::string& account_id, const std::string& session_id) -> bool
    {
        if (account_id.empty() || session_id.empty())
        {
            return false;
        }

        refresh_access_state();
        std::scoped_lock lock{g_access_mutex};
        if (!g_ready_accounts.contains(account_id))
        {
            return false;
        }
        if (!is_account_allowed_by_acl(account_id))
        {
            return false;
        }

        const auto it = g_account_sessions.find(account_id);
        if (it == g_account_sessions.end())
        {
            return false;
        }

        return it->second == session_id;
    }

    auto find_instances_of_class(std::unordered_map<std::string, std::vector<UnrealObject*>>& cache, const std::string& class_name) -> const std::vector<UnrealObject*>&
    {
        auto [it, inserted] = cache.try_emplace(class_name);
        if (!inserted)
        {
            return it->second;
        }

        if (class_name.empty() || !g_find_all_of)
        {
            return it->second;
        }

        const std::wstring wide_class_name = utf8_to_wstring(class_name);
        g_find_all_of(wide_class_name.c_str(), it->second);

        return it->second;
    }

    auto resolve_named_object_instance(std::unordered_map<std::string, std::vector<UnrealObject*>>& cache, const std::string& class_name, const std::string& instance_name) -> UnrealObject*
    {
        if (class_name.empty() || instance_name.empty())
        {
            return nullptr;
        }

        const auto& objects = find_instances_of_class(cache, class_name);
        for (UnrealObject* object : objects)
        {
            const auto object_name = try_get_object_name(object);
            if (object_name.has_value() && *object_name == instance_name)
            {
                return object;
            }
        }

        return nullptr;
    }

    auto resolve_player_character_object(const PlayerRuntime& player, std::unordered_map<std::string, std::vector<UnrealObject*>>& cache) -> UnrealObject*
    {
        if (!player.controller_name.empty() && g_get_r5_player_character_fn)
        {
            const std::string controller_class_name = class_name_from_instance_name(player.controller_name);
            if (UnrealObject* controller = resolve_named_object_instance(cache, controller_class_name, player.controller_name))
            {
                GetR5PlayerCharacterParams params{};
                if (process_event_seh(controller, g_get_r5_player_character_fn, &params) && params.return_value)
                {
                    return params.return_value;
                }
            }
        }

        if (!player.character_name.empty())
        {
            const std::string character_class_name = class_name_from_instance_name(player.character_name);
            if (UnrealObject* character = resolve_named_object_instance(cache, character_class_name, player.character_name))
            {
                return character;
            }
        }

        return nullptr;
    }

    auto resolve_player_controller_object(const PlayerRuntime& player, std::unordered_map<std::string, std::vector<UnrealObject*>>& cache) -> UnrealObject*
    {
        if (player.controller_name.empty())
        {
            return nullptr;
        }

        const std::string controller_class_name = class_name_from_instance_name(player.controller_name);
        return resolve_named_object_instance(cache, controller_class_name, player.controller_name);
    }

    auto update_runtime_player_snapshots_impl() -> void
    {
        const auto now = Clock::now();
        if (g_last_runtime_snapshot_refresh.time_since_epoch().count() != 0 &&
            now - g_last_runtime_snapshot_refresh < RUNTIME_SNAPSHOT_REFRESH_INTERVAL)
        {
            return;
        }
        g_last_runtime_snapshot_refresh = now;

        refresh_access_state();

        if (!resolve_runtime_exports())
        {
            return;
        }

        const auto players = list_online_players();
        if (players.empty())
        {
            std::scoped_lock lock{g_runtime_mutex};
            g_live_player_snapshots.clear();
            return;
        }

        std::unordered_map<std::string, std::vector<UnrealObject*>> class_cache;
        std::unordered_map<std::string, LivePlayerSnapshot> next_snapshots;
        next_snapshots.reserve(players.size());

        for (const auto& player : players)
        {
            UnrealObject* character = resolve_player_character_object(player, class_cache);
            if (!character)
            {
                continue;
            }

            UnrealVector location{};
            if (!try_get_actor_location(character, location))
            {
                continue;
            }

            LivePlayerSnapshot snapshot;
            snapshot.account_id = player.account_id;
            snapshot.player_id = player.player_id;
            snapshot.session_id = player.session_id;
            snapshot.name = player.name;
            snapshot.controller_name = player.controller_name;
            snapshot.character_name = player.character_name;
            snapshot.location = location;
            snapshot.sampled_at = now;
            next_snapshots[player.account_id] = std::move(snapshot);
        }

        std::scoped_lock lock{g_runtime_mutex};
        g_live_player_snapshots = std::move(next_snapshots);
    }

    auto handle_runtime_snapshot_exception() -> void
    {
        append_log(L"runtime snapshot update crashed; clearing live near cache");
        std::scoped_lock lock{g_runtime_mutex};
        g_live_player_snapshots.clear();
    }

    auto update_runtime_player_snapshots() -> void
    {
        __try
        {
            update_runtime_player_snapshots_impl();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            handle_runtime_snapshot_exception();
        }
    }

    auto snapshot_live_players() -> std::vector<LivePlayerSnapshot>
    {
        std::vector<LivePlayerSnapshot> snapshots;
        std::scoped_lock lock{g_runtime_mutex};
        snapshots.reserve(g_live_player_snapshots.size());
        for (const auto& [_, snapshot] : g_live_player_snapshots)
        {
            snapshots.push_back(snapshot);
        }
        return snapshots;
    }

    auto near_distance_squared(const LivePlayerSnapshot& lhs, const LivePlayerSnapshot& rhs) -> double
    {
        const double dx = lhs.location.X - rhs.location.X;
        const double dy = lhs.location.Y - rhs.location.Y;
        const double dz = lhs.location.Z - rhs.location.Z;
        return dx * dx + dy * dy + dz * dz;
    }

    auto url_decode(std::string_view value) -> std::string
    {
        std::string out;
        out.reserve(value.size());

        for (std::size_t i = 0; i < value.size(); ++i)
        {
            if (value[i] == '+')
            {
                out.push_back(' ');
                continue;
            }

            if (value[i] == '%' && i + 2 < value.size())
            {
                char* end = nullptr;
                const long decoded = std::strtol(std::string(value.substr(i + 1, 2)).c_str(), &end, 16);
                if (end && *end == '\0')
                {
                    out.push_back(static_cast<char>(decoded));
                    i += 2;
                    continue;
                }
            }

            out.push_back(value[i]);
        }

        return out;
    }

    auto parse_query(std::string_view query) -> std::unordered_map<std::string, std::string>
    {
        std::unordered_map<std::string, std::string> values;
        std::size_t cursor = 0;

        while (cursor < query.size())
        {
            const std::size_t next = query.find('&', cursor);
            const std::string_view pair = next == std::string::npos ? query.substr(cursor) : query.substr(cursor, next - cursor);
            const std::size_t equals = pair.find('=');

            if (equals == std::string::npos)
            {
                values.emplace(url_decode(pair), std::string{});
            }
            else
            {
                values.emplace(url_decode(pair.substr(0, equals)), url_decode(pair.substr(equals + 1)));
            }

            if (next == std::string::npos)
            {
                break;
            }
            cursor = next + 1;
        }

        return values;
    }

    auto normalize_text(std::string value, std::size_t max_bytes) -> std::string
    {
        for (char& ch : value)
        {
            if (ch == '\r' || ch == '\n' || ch == '\t')
            {
                ch = ' ';
            }
        }

        value = trim(value);

        std::string out;
        out.reserve(std::min(value.size(), max_bytes));
        bool previous_space = false;

        for (const char ch : value)
        {
            const bool is_space = ch == ' ';
            if (is_space)
            {
                if (previous_space)
                {
                    continue;
                }
                previous_space = true;
            }
            else
            {
                previous_space = false;
            }

            out.push_back(ch);
            if (out.size() >= max_bytes)
            {
                break;
            }
        }

        return trim(out);
    }

    auto escape_field(std::string_view value) -> std::string
    {
        std::string out;
        out.reserve(value.size());
        for (const char ch : value)
        {
            switch (ch)
            {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\n': out += "\\n"; break;
            default: out.push_back(ch); break;
            }
        }
        return out;
    }

    auto append_chat_log(const ChatMessage& msg) -> void
    {
        std::ofstream file{chat_log_path(), std::ios::app | std::ios::binary};
        if (!file)
        {
            return;
        }

        const std::time_t raw = Clock::to_time_t(msg.created_at);
        file << raw << '\t';
        if (!msg.kind.empty())
        {
            file << "[kind:" << msg.kind << "] ";
        }
        if (!msg.account_id.empty() || !msg.player_id.empty())
        {
            file << '[';
            if (!msg.account_id.empty())
            {
                file << "acc:" << msg.account_id;
            }
            if (!msg.account_id.empty() && !msg.player_id.empty())
            {
                file << ' ';
            }
            if (!msg.player_id.empty())
            {
                file << "pid:" << msg.player_id;
            }
            file << "] ";
        }
        if (!msg.recipient_account_id.empty())
        {
            file << "[to:acc:" << msg.recipient_account_id;
            if (!msg.recipient_session_id.empty())
            {
                file << " sid:" << msg.recipient_session_id;
            }
            file << "] ";
        }
        if (msg.speaker.empty())
        {
            file << msg.message << "\n";
        }
        else
        {
            file << "[Chat] " << msg.speaker << ": " << msg.message << "\n";
        }
    }

    auto add_message(std::string speaker, std::string message, std::string account_id, std::string player_id, bool allow_empty_speaker, std::string kind, std::string recipient_account_id, std::string recipient_session_id) -> ChatMessage
    {
        ChatMessage added;
        added.created_at = Clock::now();
        added.kind = normalize_chat_kind(std::move(kind));
        added.speaker = normalize_text(std::move(speaker), MAX_SPEAKER_BYTES);
        added.account_id = normalize_text(std::move(account_id), MAX_ID_BYTES);
        added.player_id = normalize_text(std::move(player_id), MAX_ID_BYTES);
        added.recipient_account_id = normalize_text(std::move(recipient_account_id), MAX_ID_BYTES);
        added.recipient_session_id = normalize_text(std::move(recipient_session_id), MAX_ID_BYTES);
        added.message = normalize_text(std::move(message), MAX_MESSAGE_BYTES);
        if (added.speaker.empty() && !allow_empty_speaker)
        {
            added.speaker = "Player";
        }

        {
            std::scoped_lock lock{g_chat_mutex};
            added.id = g_next_message_id++;
            g_messages.push_back(added);
            while (g_messages.size() > g_max_messages)
            {
                g_messages.erase(g_messages.begin());
            }
        }

        append_chat_log(added);
        std::wstring debug_line = L"chat";
        if (!added.kind.empty())
        {
            debug_line += L" [kind:" + utf8_to_wstring(added.kind) + L"]";
        }
        if (!added.speaker.empty())
        {
            debug_line += L" " + utf8_to_wstring(added.speaker);
        }
        if (!added.account_id.empty() || !added.player_id.empty())
        {
            debug_line += L" [";
            if (!added.account_id.empty())
            {
                debug_line += L"acc:" + utf8_to_wstring(added.account_id);
            }
            if (!added.account_id.empty() && !added.player_id.empty())
            {
                debug_line += L" ";
            }
            if (!added.player_id.empty())
            {
                debug_line += L"pid:" + utf8_to_wstring(added.player_id);
            }
            debug_line += L"]";
        }
        if (!added.recipient_account_id.empty())
        {
            debug_line += L" [to:";
            debug_line += L"acc:" + utf8_to_wstring(added.recipient_account_id);
            if (!added.recipient_session_id.empty())
            {
                debug_line += L" sid:" + utf8_to_wstring(added.recipient_session_id);
            }
            debug_line += L"]";
        }
        debug_line += L": " + utf8_to_wstring(added.message);
        append_log(debug_line);
        return added;
    }

    auto feed_since(std::uint64_t since, std::string_view account_id, std::string_view session_id) -> std::string
    {
        std::ostringstream out;
        std::scoped_lock lock{g_chat_mutex};

        for (const auto& msg : g_messages)
        {
            if (msg.id <= since)
            {
                continue;
            }

            if (!msg.recipient_account_id.empty())
            {
                if (msg.recipient_account_id != account_id)
                {
                    continue;
                }
                if (!msg.recipient_session_id.empty() && msg.recipient_session_id != session_id)
                {
                    continue;
                }
            }

            const std::time_t raw = Clock::to_time_t(msg.created_at);
            out << msg.id << '\t'
                << raw << '\t'
                << escape_field(msg.speaker) << '\t'
                << escape_field(msg.message) << '\t'
                << escape_field(msg.kind) << '\n';
        }

        return out.str();
    }

    auto http_response(int code, std::string_view status, std::string_view content_type, std::string body) -> std::string
    {
        std::ostringstream out;
        out << "HTTP/1.1 " << code << ' ' << status << "\r\n"
            << "Content-Type: " << content_type << "\r\n"
            << "Access-Control-Allow-Origin: *\r\n"
            << "Cache-Control: no-store\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Connection: close\r\n\r\n"
            << body;
        return out.str();
    }

    auto send_private_system_message(const std::string& recipient_account_id, const std::string& recipient_session_id, std::string message) -> ChatMessage
    {
        return add_message({}, std::move(message), {}, {}, true, "command", recipient_account_id, recipient_session_id);
    }

    auto send_private_system_lines(const std::string& recipient_account_id, const std::string& recipient_session_id, const std::vector<std::string>& lines) -> void
    {
        for (const auto& line : lines)
        {
            if (!line.empty())
            {
                send_private_system_message(recipient_account_id, recipient_session_id, line);
            }
        }
    }

    auto send_broadcast_system_message(std::string message) -> ChatMessage
    {
        return add_message({}, std::move(message), {}, {}, true, "notification");
    }

    auto split_command_args(std::string_view text) -> std::vector<std::string>
    {
        std::vector<std::string> args;
        std::string current;
        bool in_quotes = false;

        for (const char ch : text)
        {
            if (ch == '"')
            {
                in_quotes = !in_quotes;
                continue;
            }

            if (!in_quotes && std::isspace(static_cast<unsigned char>(ch)))
            {
                if (!current.empty())
                {
                    args.push_back(trim(current));
                    current.clear();
                }
                continue;
            }

            current.push_back(ch);
        }

        if (!current.empty())
        {
            args.push_back(trim(current));
        }

        return args;
    }

    auto join_args(const std::vector<std::string>& args, std::size_t start_index) -> std::string
    {
        std::ostringstream out;
        for (std::size_t i = start_index; i < args.size(); ++i)
        {
            if (i > start_index)
            {
                out << ' ';
            }
            out << args[i];
        }
        return out.str();
    }

    auto iequals(std::string_view lhs, std::string_view rhs) -> bool
    {
        return to_lower(std::string(lhs)) == to_lower(std::string(rhs));
    }

    auto role_allows(AdminRole actual, AdminRole required) -> bool
    {
        return static_cast<int>(actual) >= static_cast<int>(required);
    }

    auto known_name_for_account(const std::string& account_id) -> std::string
    {
        if (account_id.empty())
        {
            return {};
        }

        {
            std::scoped_lock lock{g_access_mutex};
            if (const auto player_it = g_players.find(account_id); player_it != g_players.end() && !player_it->second.name.empty())
            {
                return player_it->second.name;
            }

            if (const auto name_it = g_account_names.find(account_id); name_it != g_account_names.end() && !name_it->second.empty())
            {
                return name_it->second;
            }
        }

        {
            std::scoped_lock lock{g_known_players_mutex};
            if (const auto it = g_known_players.find(account_id); it != g_known_players.end() && !it->second.name.empty())
            {
                return it->second.name;
            }
        }

        return {};
    }

    auto describe_account_entry(const std::string& account_id) -> std::string
    {
        const std::string name = known_name_for_account(account_id);
        if (name.empty())
        {
            return account_id;
        }
        return name + " [" + account_id + "]";
    }

    auto find_known_player_by_account(const std::string& account_id) -> std::optional<KnownPlayerRecord>
    {
        if (account_id.empty())
        {
            return std::nullopt;
        }

        std::scoped_lock lock{g_known_players_mutex};
        const auto it = g_known_players.find(account_id);
        if (it == g_known_players.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    auto format_unix_timestamp(std::time_t raw) -> std::string
    {
        if (raw <= 0)
        {
            return "never";
        }

        std::tm local_tm{};
        if (localtime_s(&local_tm, &raw) != 0)
        {
            return "invalid";
        }

        char buffer[32]{};
        if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local_tm) == 0)
        {
            return "invalid";
        }
        return buffer;
    }

    auto format_duration_compact(Clock::duration duration) -> std::string
    {
        const auto total_seconds = std::max<long long>(0, std::chrono::duration_cast<std::chrono::seconds>(duration).count());
        const long long days = total_seconds / 86400;
        const long long hours = (total_seconds % 86400) / 3600;
        const long long minutes = (total_seconds % 3600) / 60;
        const long long seconds = total_seconds % 60;

        std::ostringstream out;
        if (days > 0)
        {
            out << days << "d ";
        }
        if (days > 0 || hours > 0)
        {
            out << hours << "h ";
        }
        if (days > 0 || hours > 0 || minutes > 0)
        {
            out << minutes << "m ";
        }
        out << seconds << "s";
        return out.str();
    }

    auto describe_player_full(const PlayerRuntime& player) -> std::string
    {
        const auto now = Clock::now();
        std::ostringstream out;
        out << (player.name.empty() ? "Player" : player.name)
            << " [role:" << role_name(role_for_account(player.account_id))
            << " acc:" << player.account_id;
        if (!player.player_id.empty())
        {
            out << " pid:" << player.player_id;
        }
        if (!player.session_id.empty())
        {
            out << " sid:" << player.session_id;
        }
        out << " ready:" << (player.ready ? "yes" : "no");
        out << " online:" << format_duration_compact(now - player.connected_at);
        if (!player.controller_name.empty())
        {
            out << " controller:" << player.controller_name;
        }
        if (!player.character_name.empty())
        {
            out << " char:" << player.character_name;
        }
        out << "]";
        return out.str();
    }

    auto find_player_by_account(const std::string& account_id) -> std::optional<PlayerRuntime>
    {
        std::scoped_lock lock{g_access_mutex};
        const auto it = g_players.find(account_id);
        if (it == g_players.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    auto list_online_players() -> std::vector<PlayerRuntime>
    {
        std::vector<PlayerRuntime> players;
        std::scoped_lock lock{g_access_mutex};
        for (const auto& [_, player] : g_players)
        {
            if (player.ready && !player.session_id.empty())
            {
                players.push_back(player);
            }
        }

        std::sort(players.begin(), players.end(), [](const PlayerRuntime& lhs, const PlayerRuntime& rhs) {
            return lhs.connected_at < rhs.connected_at;
        });
        return players;
    }

    auto resolve_known_player_account_id(std::string raw_target) -> std::string
    {
        raw_target = trim(std::move(raw_target));
        if (raw_target.empty())
        {
            return {};
        }

        const std::string wanted = to_lower(raw_target);
        std::string exact_match;
        std::string prefix_match;
        bool ambiguous_prefix = false;

        std::scoped_lock lock{g_known_players_mutex};
        for (const auto& [account_id, record] : g_known_players)
        {
            const std::string known_name = to_lower(record.name);
            if (known_name.empty())
            {
                continue;
            }

            if (known_name == wanted)
            {
                exact_match = account_id;
                break;
            }

            if (known_name.rfind(wanted, 0) == 0)
            {
                if (prefix_match.empty())
                {
                    prefix_match = account_id;
                }
                else if (prefix_match != account_id)
                {
                    ambiguous_prefix = true;
                }
            }
        }

        if (!exact_match.empty())
        {
            return exact_match;
        }
        if (!ambiguous_prefix)
        {
            return prefix_match;
        }
        return {};
    }

    auto resolve_target_account_id(std::string raw_target) -> std::string
    {
        raw_target = normalize_hex_id(std::move(raw_target));
        if (raw_target.empty())
        {
            return {};
        }

        if (raw_target.size() == 32)
        {
            return raw_target;
        }

        const std::string wanted = to_lower(raw_target);
        std::string exact_match;
        std::string prefix_match;
        bool ambiguous_prefix = false;

        std::scoped_lock lock{g_access_mutex};
        for (const auto& [account_id, player] : g_players)
        {
            const std::string player_name = to_lower(player.name);
            if (player_name.empty())
            {
                continue;
            }

            if (player_name == wanted)
            {
                exact_match = account_id;
                break;
            }

            if (player_name.rfind(wanted, 0) == 0)
            {
                if (prefix_match.empty())
                {
                    prefix_match = account_id;
                }
                else if (prefix_match != account_id)
                {
                    ambiguous_prefix = true;
                }
            }
        }

        if (!exact_match.empty())
        {
            return exact_match;
        }
        if (!ambiguous_prefix)
        {
            return prefix_match;
        }
        return resolve_known_player_account_id(raw_target);
    }

    auto describe_player_brief(const PlayerRuntime& player) -> std::string
    {
        std::ostringstream out;
        out << (player.name.empty() ? "Player" : player.name)
            << " [role:" << role_name(role_for_account(player.account_id))
            << " acc:" << player.account_id;
        if (!player.player_id.empty())
        {
            out << " pid:" << player.player_id;
        }
        out << "]";
        return out.str();
    }

    auto enforce_role_hierarchy(const std::string& actor_account_id, const std::string& target_account_id) -> bool
    {
        const AdminRole actor_role = role_for_account(actor_account_id);
        const AdminRole target_role = role_for_account(target_account_id);
        return static_cast<int>(actor_role) > static_cast<int>(target_role);
    }

    struct CommandContext
    {
        std::string speaker;
        std::string account_id;
        std::string player_id;
        std::string session_id;
        AdminRole role = AdminRole::Player;
    };

    auto json_ok_response(std::optional<std::uint64_t> id = std::nullopt, bool command = false) -> std::string
    {
        std::ostringstream body;
        body << "{\"ok\":true";
        if (id.has_value())
        {
            body << ",\"id\":" << *id;
        }
        if (command)
        {
            body << ",\"command\":true";
        }
        body << "}\n";
        return http_response(200, "OK", "application/json; charset=utf-8", body.str());
    }

    auto check_and_commit_rate_limit(const std::string& account_id, bool command) -> std::optional<std::string>
    {
        if (account_id.empty())
        {
            return std::nullopt;
        }

        const auto now = SteadyClock::now();
        std::scoped_lock lock{g_rate_limit_mutex};
        auto& state = g_rate_limits[account_id];

        if (command)
        {
            if (g_command_min_interval_ms > 0 && state.last_command.time_since_epoch().count() != 0)
            {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - state.last_command);
                if (elapsed.count() < static_cast<long long>(g_command_min_interval_ms))
                {
                    return "Command rate limit hit. Try again in a moment.";
                }
            }

            state.last_command = now;
            return std::nullopt;
        }

        if (g_chat_min_interval_ms > 0 && state.last_chat_message.time_since_epoch().count() != 0)
        {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - state.last_chat_message);
            if (elapsed.count() < static_cast<long long>(g_chat_min_interval_ms))
            {
                return "You are sending messages too fast.";
            }
        }

        if (state.chat_window_started.time_since_epoch().count() == 0 ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - state.chat_window_started).count() >= static_cast<long long>(g_chat_rate_limit_window_ms))
        {
            state.chat_window_started = now;
            state.chat_messages_in_window = 0;
        }

        if (state.chat_messages_in_window >= g_chat_rate_limit_count)
        {
            return "Chat rate limit hit. Try again in a moment.";
        }

        ++state.chat_messages_in_window;
        state.last_chat_message = now;
        return std::nullopt;
    }

    auto reply_to_command(const CommandContext& context, std::string message) -> std::string
    {
        const ChatMessage reply = send_private_system_message(context.account_id, context.session_id, std::move(message));
        return json_ok_response(reply.id, true);
    }

    auto reply_lines_to_command(const CommandContext& context, const std::vector<std::string>& lines) -> std::string
    {
        send_private_system_lines(context.account_id, context.session_id, lines);
        return json_ok_response(std::nullopt, true);
    }

    auto send_near_chat_message(const CommandContext& context, std::string message) -> std::string
    {
        update_runtime_player_snapshots();

        const auto snapshots = snapshot_live_players();
        const auto sender_it = std::find_if(snapshots.begin(), snapshots.end(), [&](const LivePlayerSnapshot& snapshot) {
            return snapshot.account_id == context.account_id && snapshot.session_id == context.session_id;
        });

        if (sender_it == snapshots.end())
        {
            return reply_to_command(context, "Near chat is not ready yet. Try again in a moment.");
        }

        const double radius_squared = g_near_radius_cm * g_near_radius_cm;
        std::optional<std::uint64_t> first_id;
        std::size_t delivered = 0;

        for (const auto& snapshot : snapshots)
        {
            if (snapshot.session_id.empty())
            {
                continue;
            }

            if (near_distance_squared(*sender_it, snapshot) > radius_squared)
            {
                continue;
            }

            const ChatMessage added = add_message(
                context.speaker,
                message,
                context.account_id,
                context.player_id,
                false,
                "near",
                snapshot.account_id,
                snapshot.session_id);

            if (!first_id.has_value())
            {
                first_id = added.id;
            }
            ++delivered;
        }

        if (!first_id.has_value() || delivered == 0)
        {
            return reply_to_command(context, "No nearby players were found.");
        }

        return json_ok_response(first_id);
    }

    auto maybe_notify_target(const std::string& target_account_id, std::string message) -> void
    {
        const auto player = find_player_by_account(target_account_id);
        if (!player.has_value() || !player->ready || player->session_id.empty())
        {
            return;
        }
        send_private_system_message(player->account_id, player->session_id, std::move(message));
    }

    auto resolve_command_target(std::string raw_target) -> std::string
    {
        raw_target = normalize_hex_id(std::move(raw_target));
        if (raw_target.empty())
        {
            return {};
        }
        return resolve_target_account_id(std::move(raw_target));
    }

    auto revoke_player_session(const std::string& account_id) -> void
    {
        if (account_id.empty())
        {
            return;
        }

        {
            std::scoped_lock lock{g_access_mutex};
            g_ready_accounts.erase(account_id);
            g_account_sessions.erase(account_id);
            if (auto it = g_players.find(account_id); it != g_players.end())
            {
                it->second.ready = false;
                it->second.session_id.clear();
            }
        }

        std::scoped_lock rate_lock{g_rate_limit_mutex};
        g_rate_limits.erase(account_id);
    }

    auto kick_player_to_lobby(const PlayerRuntime& player) -> bool
    {
        if (player.account_id.empty() || player.controller_name.empty())
        {
            return false;
        }
        if (!resolve_runtime_exports() || !g_client_travel_fn)
        {
            return false;
        }

        std::unordered_map<std::string, std::vector<UnrealObject*>> class_cache;
        UnrealObject* controller = resolve_player_controller_object(player, class_cache);
        if (!controller)
        {
            return false;
        }

        std::wstring url = L"/Game/Maps/Lobby/R5ServerLobby";
        url.push_back(L'\0');

        ClientTravelParams params{};
        params.URL.data = url.data();
        params.URL.count = static_cast<std::int32_t>(url.size());
        params.URL.capacity = static_cast<std::int32_t>(url.size());
        params.TravelType = 0;
        params.bSeamless = false;

        if (!process_event_seh(controller, g_client_travel_fn, &params))
        {
            return false;
        }

        revoke_player_session(player.account_id);
        return true;
    }

    auto whois_lines_for_account(const std::string& account_id) -> std::vector<std::string>
    {
        std::vector<std::string> lines;
        if (account_id.empty())
        {
            lines.push_back("Player not found.");
            return lines;
        }

        const auto online = find_player_by_account(account_id);
        const auto known = find_known_player_by_account(account_id);

        lines.push_back("Player: " + describe_account_entry(account_id));
        lines.push_back("Role: " + std::string(role_name(role_for_account(account_id))));
        lines.push_back("Online: " + std::string(online.has_value() && online->ready ? "yes" : "no"));
        lines.push_back("AccountId: " + account_id);

        if (online.has_value())
        {
            if (!online->player_id.empty())
            {
                lines.push_back("PlayerId: " + online->player_id);
            }
            if (!online->session_id.empty())
            {
                lines.push_back("SessionId: " + online->session_id);
            }
            lines.push_back("Connected: " + format_duration_compact(Clock::now() - online->connected_at));
            if (!online->controller_name.empty())
            {
                lines.push_back("Controller: " + online->controller_name);
            }
            if (!online->player_state_name.empty())
            {
                lines.push_back("PlayerState: " + online->player_state_name);
            }
            if (!online->character_name.empty())
            {
                lines.push_back("Character: " + online->character_name);
            }
        }

        if (known.has_value())
        {
            if (!known->player_id.empty() && (!online.has_value() || online->player_id.empty()))
            {
                lines.push_back("Last PlayerId: " + known->player_id);
            }
            if (!known->last_session_id.empty() && (!online.has_value() || online->session_id.empty()))
            {
                lines.push_back("Last SessionId: " + known->last_session_id);
            }
            lines.push_back("First seen: " + format_unix_timestamp(known->first_seen_unix));
            lines.push_back("Last seen: " + format_unix_timestamp(known->last_seen_unix));
            lines.push_back("Seen count: " + std::to_string(known->seen_count));
        }
        else
        {
            lines.push_back("Known players DB: no record yet");
        }

        return lines;
    }

    auto seen_line_for_account(const std::string& account_id) -> std::string
    {
        if (account_id.empty())
        {
            return "Player not found.";
        }

        const auto online = find_player_by_account(account_id);
        if (online.has_value() && online->ready)
        {
            return describe_account_entry(account_id) + " is online now.";
        }

        const auto known = find_known_player_by_account(account_id);
        if (!known.has_value())
        {
            return describe_account_entry(account_id) + " has no known-player record yet.";
        }

        return describe_account_entry(account_id) + " last seen " + format_unix_timestamp(known->last_seen_unix) +
               " (" + std::to_string(known->seen_count) + " sessions tracked).";
    }

    auto reload_config_and_build_lines() -> std::vector<std::string>
    {
        const auto bound_port = g_port;
        load_config();

        std::vector<std::string> lines;
        if (g_port != bound_port)
        {
            lines.push_back("Port change detected in WRChat_Server.ini: " + std::to_string(g_port) + ".");
            lines.push_back("HTTP endpoint keeps using port " + std::to_string(bound_port) + " until server restart.");
            g_port = bound_port;
        }
        else
        {
            lines.push_back("Server config reloaded.");
        }

        lines.push_back("Port: " + std::to_string(g_port));
        lines.push_back("MaxMessages: " + std::to_string(g_max_messages));
        lines.push_back("Rate limit: " + std::to_string(g_chat_rate_limit_count) + " msgs / " + std::to_string(g_chat_rate_limit_window_ms) +
                        " ms; chat min " + std::to_string(g_chat_min_interval_ms) + " ms; command min " +
                        std::to_string(g_command_min_interval_ms) + " ms");
        return lines;
    }

    auto status_summary_for_player(const CommandContext& context) -> std::vector<std::string>
    {
        std::vector<std::string> lines;
        lines.push_back("Role: " + std::string(role_name(context.role)));
        lines.push_back("Muted: " + std::string(is_account_muted(context.account_id) ? "yes" : "no"));
        lines.push_back("Whitelist enabled: " + std::string(is_whitelist_enabled() ? "yes" : "no"));
        lines.push_back("Online players: " + std::to_string(list_online_players().size()));
        lines.push_back("Port: " + std::to_string(g_port) + "; feed cache: " + std::to_string(g_max_messages));
        lines.push_back("Rate limit: " + std::to_string(g_chat_rate_limit_count) + " msgs / " + std::to_string(g_chat_rate_limit_window_ms) + " ms; chat min " + std::to_string(g_chat_min_interval_ms) + " ms; command min " + std::to_string(g_command_min_interval_ms) + " ms");
        return lines;
    }

    auto account_list_lines(std::string title, const std::vector<std::string>& accounts) -> std::vector<std::string>
    {
        std::vector<std::string> lines;
        lines.push_back(std::move(title) + ": " + std::to_string(accounts.size()));
        for (const auto& account_id : accounts)
        {
            lines.push_back(describe_account_entry(account_id));
        }
        return lines;
    }

    auto help_lines_for_role(AdminRole role) -> std::vector<std::string>
    {
        std::vector<std::string> lines;
        lines.push_back("Player");
        if constexpr (kEnableNearChat)
        {
            lines.push_back("- /help");
            lines.push_back("- /ping");
            lines.push_back("- /who");
            lines.push_back("- /players");
            lines.push_back("- /status");
            lines.push_back("- /near <message>");
        }
        else
        {
            lines.push_back("- /help");
            lines.push_back("- /ping");
            lines.push_back("- /who");
            lines.push_back("- /players");
            lines.push_back("- /status");
        }

        if (role_allows(role, AdminRole::Moderator))
        {
            lines.push_back("Moderator");
            lines.push_back("- /say <message>");
            lines.push_back("- /mute <player|accountId>");
            lines.push_back("- /unmute <player|accountId>");
            lines.push_back("- /mutes");
        }
        if (role_allows(role, AdminRole::Admin))
        {
            lines.push_back("Admin");
            lines.push_back("- /admins");
            lines.push_back("- /bans");
            lines.push_back("- /ban <player|accountId>");
            lines.push_back("- /unban <player|accountId>");
            lines.push_back("- /kick <player|accountId>");
            lines.push_back("- /whois <player|accountId>");
            lines.push_back("- /seen <player|accountId>");
            lines.push_back("- /players full");
            lines.push_back("- /reloadacl");
            lines.push_back("- /reloadconfig");
            lines.push_back("- /whitelist add <player|accountId>");
            lines.push_back("- /whitelist remove <player|accountId>");
            lines.push_back("- /whitelist list");
            lines.push_back("- /whitelist show");
        }

        return lines;
    }

    auto handle_chat_command(const CommandContext& context, std::string_view raw_message) -> std::optional<std::string>
    {
        if (raw_message.empty() || raw_message.front() != '/')
        {
            return std::nullopt;
        }

        const std::vector<std::string> args = split_command_args(raw_message.substr(1));
        if (args.empty())
        {
            return reply_to_command(context, "Empty command. Use /help.");
        }

        const std::string command = to_lower(args.front());

        if (command == "help")
        {
            return reply_lines_to_command(context, help_lines_for_role(context.role));
        }

        if (command == "ping")
        {
            return reply_to_command(context, "pong");
        }

        if (command == "status")
        {
            return reply_lines_to_command(context, status_summary_for_player(context));
        }

        if (command == "near" || command == "local")
        {
            if constexpr (!kEnableNearChat)
            {
                return reply_to_command(context, "Near chat is temporarily disabled on this build.");
            }

            if (is_account_muted(context.account_id))
            {
                return reply_to_command(context, "You are muted on this server.");
            }

            const std::string near_message = normalize_text(join_args(args, 1), MAX_MESSAGE_BYTES);
            if (near_message.empty())
            {
                return reply_to_command(context, "Usage: /near <message>");
            }

            return send_near_chat_message(context, near_message);
        }

        if (command == "who" || command == "players")
        {
            std::vector<std::string> lines;
            const auto players = list_online_players();
            const bool want_full = command == "players" && args.size() >= 2 && to_lower(args[1]) == "full";
            if (want_full && !role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /players full.");
            }

            lines.push_back((want_full ? "Online players (full): " : "Online players: ") + std::to_string(players.size()));
            for (const auto& player : players)
            {
                lines.push_back(want_full ? describe_player_full(player) : describe_player_brief(player));
            }
            return reply_lines_to_command(context, lines);
        }

        if (command == "mutes")
        {
            if (!role_allows(context.role, AdminRole::Moderator))
            {
                return reply_to_command(context, "You need moderator permissions for /mutes.");
            }
            return reply_lines_to_command(context, account_list_lines("Muted accounts", snapshot_muted_accounts()));
        }

        if (command == "admins")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /admins.");
            }

            std::vector<std::string> lines;
            const auto admins = snapshot_admin_accounts();
            const auto moderators = snapshot_moderator_accounts();
            lines.push_back("Admins: " + std::to_string(admins.size()));
            for (const auto& account_id : admins)
            {
                lines.push_back(describe_account_entry(account_id));
            }
            lines.push_back("Moderators: " + std::to_string(moderators.size()));
            for (const auto& account_id : moderators)
            {
                lines.push_back(describe_account_entry(account_id));
            }
            return reply_lines_to_command(context, lines);
        }

        if (command == "bans")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /bans.");
            }
            return reply_lines_to_command(context, account_list_lines("Banned accounts", snapshot_banned_accounts()));
        }

        if (command == "whois")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /whois.");
            }
            if (args.size() < 2)
            {
                return reply_to_command(context, "Usage: /whois <player|accountId>");
            }

            const std::string target_account_id = resolve_command_target(args[1]);
            return reply_lines_to_command(context, whois_lines_for_account(target_account_id));
        }

        if (command == "seen")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /seen.");
            }
            if (args.size() < 2)
            {
                return reply_to_command(context, "Usage: /seen <player|accountId>");
            }

            const std::string target_account_id = resolve_command_target(args[1]);
            return reply_to_command(context, seen_line_for_account(target_account_id));
        }

        if (command == "kick")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /kick.");
            }
            if (args.size() < 2)
            {
                return reply_to_command(context, "Usage: /kick <player|accountId>");
            }

            const std::string target_account_id = resolve_command_target(args[1]);
            if (target_account_id.empty())
            {
                return reply_to_command(context, "Target not found.");
            }
            if (!enforce_role_hierarchy(context.account_id, target_account_id))
            {
                return reply_to_command(context, "You cannot target a player with equal or higher role.");
            }

            const auto target_player = find_player_by_account(target_account_id);
            if (!target_player.has_value() || !target_player->ready || target_player->session_id.empty())
            {
                return reply_to_command(context, "Target is not currently online.");
            }

            const bool kicked = kick_player_to_lobby(*target_player);
            append_admin_log(context.speaker, context.account_id, "kick", target_account_id, kicked ? "ok" : "failed");
            return reply_to_command(context, kicked ? "Kick sent. Player should return to lobby." : "Kick failed. Runtime controller was not available.");
        }

        if (command == "say")
        {
            if (!role_allows(context.role, AdminRole::Moderator))
            {
                return reply_to_command(context, "You need moderator permissions for /say.");
            }

            const std::string announcement = normalize_text(join_args(args, 1), MAX_MESSAGE_BYTES);
            if (announcement.empty())
            {
                return reply_to_command(context, "Usage: /say <message>");
            }

            const ChatMessage added = send_broadcast_system_message(announcement);
            append_admin_log(context.speaker, context.account_id, "say", "*", announcement);
            return json_ok_response(added.id, true);
        }

        if (command == "mute" || command == "unmute")
        {
            if (!role_allows(context.role, AdminRole::Moderator))
            {
                return reply_to_command(context, "You need moderator permissions for this command.");
            }
            if (args.size() < 2)
            {
                return reply_to_command(context, std::string("Usage: /") + command + " <player|accountId>");
            }

            const std::string target_account_id = resolve_command_target(args[1]);
            if (target_account_id.empty())
            {
                return reply_to_command(context, "Target not found.");
            }
            if (!enforce_role_hierarchy(context.account_id, target_account_id))
            {
                return reply_to_command(context, "You cannot target a player with equal or higher role.");
            }

            const bool enable = command == "mute";
            const bool changed = set_muted_account(target_account_id, enable);
            const std::string action = enable ? "mute" : "unmute";
            append_admin_log(context.speaker, context.account_id, action, target_account_id, changed ? "ok" : "no-op");

            if (enable)
            {
                maybe_notify_target(target_account_id, "You were muted on this server.");
            }
            else
            {
                maybe_notify_target(target_account_id, "You were unmuted on this server.");
            }

            if (!changed)
            {
                return reply_to_command(context, enable ? "Player is already muted." : "Player is not muted.");
            }
            return reply_to_command(context, enable ? "Player muted." : "Player unmuted.");
        }

        if (command == "ban" || command == "unban")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for this command.");
            }
            if (args.size() < 2)
            {
                return reply_to_command(context, std::string("Usage: /") + command + " <player|accountId>");
            }

            const std::string target_account_id = resolve_command_target(args[1]);
            if (target_account_id.empty())
            {
                return reply_to_command(context, "Target not found.");
            }
            if (!enforce_role_hierarchy(context.account_id, target_account_id))
            {
                return reply_to_command(context, "You cannot target a player with equal or higher role.");
            }

            const bool enable = command == "ban";
            const bool changed = set_banned_account(target_account_id, enable);
            const std::string action = enable ? "ban" : "unban";
            append_admin_log(context.speaker, context.account_id, action, target_account_id, changed ? "ok" : "no-op");

            if (enable)
            {
                maybe_notify_target(target_account_id, "You were banned from chat/admin access on this server.");
            }

            if (!changed)
            {
                return reply_to_command(context, enable ? "Player is already banned." : "Player is not banned.");
            }
            return reply_to_command(context, enable ? "Player banned from chat/admin access." : "Player unbanned.");
        }

        if (command == "whitelist")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for this command.");
            }
            if (args.size() < 2)
            {
                return reply_to_command(context, "Usage: /whitelist add <player|accountId> | remove <player|accountId> | list | show");
            }

            const std::string subcommand = to_lower(args[1]);
            if (subcommand == "list" || subcommand == "show")
            {
                return reply_lines_to_command(context, account_list_lines("Whitelist entries", snapshot_whitelist_accounts()));
            }

            if (args.size() < 3)
            {
                return reply_to_command(context, "Usage: /whitelist add <player|accountId> | remove <player|accountId>");
            }

            const std::string target_account_id = resolve_command_target(args[2]);
            if (target_account_id.empty())
            {
                return reply_to_command(context, "Target not found.");
            }

            const bool enable = subcommand == "add";
            const bool disable = subcommand == "remove";
            if (!enable && !disable)
            {
                return reply_to_command(context, "Usage: /whitelist add <player|accountId> | remove <player|accountId> | list");
            }

            if (enable && !enforce_role_hierarchy(context.account_id, target_account_id) && role_for_account(target_account_id) != AdminRole::Player)
            {
                return reply_to_command(context, "You cannot target a player with equal or higher role.");
            }
            if (disable && !enforce_role_hierarchy(context.account_id, target_account_id) && role_for_account(target_account_id) != AdminRole::Player)
            {
                return reply_to_command(context, "You cannot target a player with equal or higher role.");
            }

            const bool changed = set_whitelisted_account(target_account_id, enable);
            append_admin_log(context.speaker, context.account_id, enable ? "whitelist_add" : "whitelist_remove", target_account_id, changed ? "ok" : "no-op");

            if (!changed)
            {
                return reply_to_command(context, enable ? "Account is already whitelisted." : "Account is not on the whitelist.");
            }

            return reply_to_command(context, enable ? "Account added to whitelist." : "Account removed from whitelist.");
        }

        if (command == "reloadacl")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /reloadacl.");
            }

            load_acl_files();
            save_admins_json();
            append_admin_log(context.speaker, context.account_id, "reloadacl", "*", "ok");
            return reply_to_command(context, "ACL files reloaded.");
        }

        if (command == "reloadconfig")
        {
            if (!role_allows(context.role, AdminRole::Admin))
            {
                return reply_to_command(context, "You need admin permissions for /reloadconfig.");
            }

            const auto lines = reload_config_and_build_lines();
            append_admin_log(context.speaker, context.account_id, "reloadconfig", "*", "ok");
            return reply_lines_to_command(context, lines);
        }

        return reply_to_command(context, "Unknown command. Use /help.");
    }

    auto handle_request(std::string request) -> std::string
    {
        refresh_access_state();

        const auto line_end = request.find("\r\n");
        const std::string request_line = line_end == std::string::npos ? request : request.substr(0, line_end);

        std::istringstream parts{request_line};
        std::string method;
        std::string target;
        parts >> method >> target;

        if (method != "GET")
        {
            return http_response(405, "Method Not Allowed", "text/plain; charset=utf-8", "method not allowed\n");
        }

        std::string path = target;
        std::string query;
        const auto question = target.find('?');
        if (question != std::string::npos)
        {
            path = target.substr(0, question);
            query = target.substr(question + 1);
        }

        if (path == "/health")
        {
            return http_response(200, "OK", "application/json; charset=utf-8", "{\"ok\":true,\"mod\":\"WindroseChatServerCpp\"}\n");
        }

        if (path == "/v1/chat/feed")
        {
            const auto values = parse_query(query);
            const auto account_id_it = values.find("accountId");
            const auto session_id_it = values.find("sessionId");
            const std::string account_id = account_id_it == values.end() ? "" : normalize_hex_id(account_id_it->second);
            const std::string session_id = session_id_it == values.end() ? "" : normalize_hex_id(session_id_it->second);
            if (!is_account_session_ready(account_id, session_id))
            {
                return http_response(403, "Forbidden", "text/plain; charset=utf-8", "invalid session\n");
            }

            std::uint64_t since = 0;
            if (const auto it = values.find("since"); it != values.end() && !it->second.empty())
            {
                since = std::stoull(it->second);
            }
            return http_response(200, "OK", "text/plain; charset=utf-8", feed_since(since, account_id, session_id));
        }

        if (path == "/v1/chat/access")
        {
            const auto values = parse_query(query);
            const auto account_id_it = values.find("accountId");
            const auto session_id_it = values.find("sessionId");
            const std::string account_id = account_id_it == values.end() ? "" : normalize_hex_id(account_id_it->second);
            const std::string session_id = session_id_it == values.end() ? "" : normalize_hex_id(session_id_it->second);
            const bool ready = is_account_session_ready(account_id, session_id);

            std::ostringstream body;
            body << "{\"ok\":true,\"ready\":" << (ready ? "true" : "false") << "}\n";
            return http_response(200, "OK", "application/json; charset=utf-8", body.str());
        }

        if (path == "/v1/chat/send")
        {
            const auto values = parse_query(query);
            const auto speaker_it = values.find("speaker");
            const auto message_it = values.find("message");
            const auto account_id_it = values.find("accountId");
            const auto player_id_it = values.find("playerId");
            const auto session_id_it = values.find("sessionId");
            const auto system_it = values.find("system");
            const auto channel_it = values.find("channel");
            const std::string speaker = speaker_it == values.end() ? "Player" : speaker_it->second;
            const std::string message = message_it == values.end() ? "" : message_it->second;
            const std::string account_id = account_id_it == values.end() ? "" : account_id_it->second;
            const std::string player_id = player_id_it == values.end() ? "" : player_id_it->second;
            const std::string session_id = session_id_it == values.end() ? "" : session_id_it->second;
            const bool system_message = system_it != values.end() && !system_it->second.empty() && system_it->second != "0";
            const std::string requested_channel = channel_it == values.end() ? "" : channel_it->second;
            const std::string normalized = normalize_text(message, MAX_MESSAGE_BYTES);
            const std::string normalized_account_id = normalize_hex_id(account_id);
            const std::string normalized_player_id = normalize_hex_id(player_id);
            const std::string normalized_session_id = normalize_hex_id(session_id);
            const std::string normalized_speaker = normalize_text(speaker, MAX_SPEAKER_BYTES);
            const std::string normalized_channel = normalize_chat_kind(requested_channel);

            if (normalized.empty())
            {
                return http_response(400, "Bad Request", "text/plain; charset=utf-8", "empty message\n");
            }

            if (!is_account_session_ready(normalized_account_id, normalized_session_id))
            {
                return http_response(403, "Forbidden", "text/plain; charset=utf-8", "invalid session\n");
            }

            const CommandContext context{
                normalized_speaker.empty() ? std::string{"Player"} : normalized_speaker,
                normalized_account_id,
                normalized_player_id,
                normalized_session_id,
                role_for_account(normalized_account_id),
            };

            const bool is_command = !normalized.empty() && normalized.front() == '/';
            if (!system_message)
            {
                if (const auto rate_limit_message = check_and_commit_rate_limit(normalized_account_id, is_command); rate_limit_message.has_value())
                {
                    return reply_to_command(context, *rate_limit_message);
                }
            }

            if (const auto command_response = handle_chat_command(context, normalized); command_response.has_value())
            {
                return *command_response;
            }

            if (is_account_muted(normalized_account_id))
            {
                return reply_to_command(context, "You are muted on this server.");
            }

            if (!system_message && normalized_channel == "near")
            {
                if constexpr (!kEnableNearChat)
                {
                    return reply_to_command(context, "Near chat is temporarily disabled on this build.");
                }
                else
                {
                    return send_near_chat_message(context, normalized);
                }
            }

            const ChatMessage added = add_message(system_message ? std::string{} : context.speaker, normalized, normalized_account_id, normalized_player_id, system_message, system_message ? "notification" : "global");
            return json_ok_response(added.id);
        }

        return http_response(404, "Not Found", "text/plain; charset=utf-8", "not found\n");
    }

    auto handle_client(SOCKET client) -> void
    {
        std::string request;
        request.reserve(4096);

        char buffer[2048]{};
        while (request.size() < 8192)
        {
            const int received = recv(client, buffer, static_cast<int>(sizeof(buffer)), 0);
            if (received <= 0)
            {
                break;
            }
            request.append(buffer, buffer + received);
            if (request.find("\r\n\r\n") != std::string::npos)
            {
                break;
            }
        }

        const std::string response = handle_request(std::move(request));
        send(client, response.data(), static_cast<int>(response.size()), 0);
        shutdown(client, SD_BOTH);
        closesocket(client);
    }

    auto start_http_server() -> void
    {
        if (g_http_started.exchange(true))
        {
            return;
        }

        load_config();
        load_acl_files();
        g_http_running = true;

        g_http_thread = std::thread([] {
            WSADATA wsa{};
            if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            {
                append_log(L"WSAStartup failed");
                return;
            }

            g_listen_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (g_listen_socket == INVALID_SOCKET)
            {
                append_log(L"socket failed");
                WSACleanup();
                return;
            }

            BOOL reuse = TRUE;
            setsockopt(g_listen_socket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_ANY);
            address.sin_port = htons(g_port);

            if (bind(g_listen_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR)
            {
                append_log(L"bind failed on port " + std::to_wstring(g_port) + L", error=" + std::to_wstring(WSAGetLastError()));
                closesocket(g_listen_socket);
                g_listen_socket = INVALID_SOCKET;
                WSACleanup();
                return;
            }

            if (listen(g_listen_socket, SOMAXCONN) == SOCKET_ERROR)
            {
                append_log(L"listen failed");
                closesocket(g_listen_socket);
                g_listen_socket = INVALID_SOCKET;
                WSACleanup();
                return;
            }

            u_long nonblocking = 1;
            ioctlsocket(g_listen_socket, FIONBIO, &nonblocking);

            append_log(L"HTTP chat endpoint listening on 0.0.0.0:" + std::to_wstring(g_port));

            while (g_http_running.load())
            {
                SOCKET client = accept(g_listen_socket, nullptr, nullptr);
                if (client == INVALID_SOCKET)
                {
                    const int error = WSAGetLastError();
                    if (error == WSAEWOULDBLOCK)
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds{100});
                    }
                    continue;
                }

                handle_client(client);
            }

            if (g_listen_socket != INVALID_SOCKET)
            {
                closesocket(g_listen_socket);
                g_listen_socket = INVALID_SOCKET;
            }

            WSACleanup();
        });
    }

    auto stop_http_server() -> void
    {
        g_http_running = false;

        if (g_listen_socket != INVALID_SOCKET)
        {
            closesocket(g_listen_socket);
            g_listen_socket = INVALID_SOCKET;
        }

        if (g_http_thread.joinable())
        {
            g_http_thread.join();
        }
    }

    class WindroseChatServerCpp final : public CppUserModBaseABI
    {
    public:
        ~WindroseChatServerCpp() override
        {
            stop_http_server();
            append_log(L"destroyed");
        }

        auto on_program_start() -> void override
        {
            append_log(std::wstring{L"program start "} + MOD_VERSION);
            load_known_players_file();
            start_http_server();
        }

        auto on_unreal_init() -> void override
        {
            append_log(std::wstring{L"unreal init "} + MOD_VERSION);
            start_http_server();
            if constexpr (kEnableNearChat)
            {
                resolve_runtime_exports();
            }
        }

        auto on_update() -> void override
        {
            if constexpr (kEnableNearChat)
            {
                update_runtime_player_snapshots();
            }
        }
    };
}

extern "C"
{
    __declspec(dllexport) APO::WindroseChatServerCpp::CppUserModBaseABI* start_mod()
    {
        return new APO::WindroseChatServerCpp::WindroseChatServerCpp();
    }

    __declspec(dllexport) void uninstall_mod(APO::WindroseChatServerCpp::CppUserModBaseABI* mod)
    {
        delete mod;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        APO::WindroseChatServerCpp::g_module = module;
        DisableThreadLibraryCalls(module);
    }

    return TRUE;
}
