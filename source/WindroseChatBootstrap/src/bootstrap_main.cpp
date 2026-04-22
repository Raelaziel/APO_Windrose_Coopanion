#include <windows.h>

#include <cwchar>
#include <string>
#include <vector>

namespace
{
HMODULE g_module = nullptr;
HMODULE g_real_version = nullptr;
HMODULE g_voice_module = nullptr;
constexpr wchar_t kOverlayMutexName[] = L"Local\\APO_WindroseChatExternalOverlay";

std::wstring Trim(std::wstring value)
{
    const auto first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(L" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::wstring ToLower(std::wstring value)
{
    for (wchar_t& ch : value) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return value;
}

std::wstring DirectoryOf(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return L".";
    }
    return path.substr(0, slash);
}

std::wstring FileNameOf(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return path;
    }
    return path.substr(slash + 1);
}

std::wstring Quote(const std::wstring& value)
{
    std::wstring out = L"\"";
    for (const wchar_t ch : value) {
        if (ch == L'"') {
            out += L"\\\"";
        } else {
            out.push_back(ch);
        }
    }
    out += L"\"";
    return out;
}

bool FileExists(const std::wstring& path)
{
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void AppendLog(const std::wstring& module_dir, const std::wstring& line)
{
    const std::wstring log_path = module_dir + L"\\WRChatBootstrap.log";
    HANDLE file = CreateFileW(log_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }

    SYSTEMTIME now{};
    GetLocalTime(&now);

    wchar_t prefix[96]{};
    swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u] ",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);

    std::wstring text = prefix + line + L"\r\n";
    const int bytes_needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (bytes_needed > 0) {
        std::vector<char> buffer(static_cast<size_t>(bytes_needed));
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), buffer.data(), bytes_needed, nullptr, nullptr);
        DWORD written = 0;
        WriteFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &written, nullptr);
    }

    CloseHandle(file);
}

std::wstring ReadConfigValue(const std::wstring& config_path, const std::wstring& wanted_key)
{
    HANDLE file = CreateFileW(config_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 1024 * 1024) {
        CloseHandle(file);
        return {};
    }

    std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
    CloseHandle(file);
    bytes.resize(read);

    const int wide_size = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    std::wstring content;
    if (wide_size > 0) {
        content.resize(static_cast<size_t>(wide_size));
        MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), content.data(), wide_size);
    } else {
        content.assign(bytes.begin(), bytes.end());
    }

    const std::wstring wanted = ToLower(wanted_key);
    size_t cursor = 0;
    while (cursor < content.size()) {
        size_t end = content.find_first_of(L"\r\n", cursor);
        if (end == std::wstring::npos) {
            end = content.size();
        }

        std::wstring line = Trim(content.substr(cursor, end - cursor));
        cursor = end + 1;

        if (line.empty() || line[0] == L';' || line[0] == L'#' || line[0] == L'[') {
            continue;
        }

        const size_t equals = line.find(L'=');
        if (equals == std::wstring::npos) {
            continue;
        }

        const std::wstring key = ToLower(Trim(line.substr(0, equals)));
        if (key == wanted) {
            return Trim(line.substr(equals + 1));
        }
    }

    return {};
}

std::wstring ResolveOverlayExe(const std::wstring& module_dir, const std::wstring& config_path)
{
    std::wstring configured = ReadConfigValue(config_path, L"OverlayExe");
    if (configured.empty()) {
        configured = ReadConfigValue(config_path, L"ChatOverlayExe");
    }

    if (!configured.empty()) {
        if (configured.find(L":\\") != std::wstring::npos || configured.rfind(L"\\\\", 0) == 0) {
            return configured;
        }
        return module_dir + L"\\" + configured;
    }

    return module_dir + L"\\WindroseChatOverlay.exe";
}

std::wstring ResolveVoiceDll(const std::wstring& module_dir, const std::wstring& config_path)
{
    std::wstring configured = ReadConfigValue(config_path, L"VoiceClientDll");
    if (configured.empty()) {
        configured = ReadConfigValue(config_path, L"ClientVoiceDll");
    }

    if (!configured.empty()) {
        if (configured.find(L":\\") != std::wstring::npos || configured.rfind(L"\\\\", 0) == 0) {
            return configured;
        }
        return module_dir + L"\\" + configured;
    }

    return module_dir + L"\\WindroseVoiceClient.dll";
}

bool StartOverlay(const std::wstring& module_dir, const std::wstring& exe_path, DWORD pid)
{
    HANDLE existing_mutex = OpenMutexW(SYNCHRONIZE, FALSE, kOverlayMutexName);
    if (existing_mutex) {
        CloseHandle(existing_mutex);
        AppendLog(module_dir, L"overlay already running, skip start");
        return true;
    }

    if (!FileExists(exe_path)) {
        AppendLog(module_dir, L"overlay exe not found: " + exe_path);
        return false;
    }

    std::wstring command_line = Quote(exe_path) + L" --pid " + std::to_wstring(pid);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};

    std::wstring working_dir = DirectoryOf(exe_path);
    if (!CreateProcessW(exe_path.c_str(), command_line.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, working_dir.c_str(), &startup, &process)) {
        AppendLog(module_dir, L"CreateProcess failed for overlay, error " + std::to_wstring(GetLastError()));
        return false;
    }

    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    AppendLog(module_dir, L"started WindroseChatOverlay.exe");
    return true;
}

bool LoadVoiceModule(const std::wstring& module_dir, const std::wstring& dll_path)
{
    if (g_voice_module) {
        AppendLog(module_dir, L"voice module already loaded");
        return true;
    }

    if (!FileExists(dll_path)) {
        AppendLog(module_dir, L"voice module not found, skip load: " + dll_path);
        return false;
    }

    g_voice_module = LoadLibraryW(dll_path.c_str());
    if (!g_voice_module) {
        AppendLog(module_dir, L"LoadLibrary failed for voice module, error " + std::to_wstring(GetLastError()));
        return false;
    }

    AppendLog(module_dir, L"loaded voice module: " + dll_path);
    return true;
}

DWORD WINAPI BootstrapThread(void*)
{
    Sleep(1200);

    wchar_t module_path[MAX_PATH]{};
    GetModuleFileNameW(g_module, module_path, MAX_PATH);
    const std::wstring module_dir = DirectoryOf(module_path);

    wchar_t process_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, process_path, MAX_PATH);
    const std::wstring process_name = ToLower(FileNameOf(process_path));
    if (process_name != L"windrose-win64-shipping.exe") {
        AppendLog(module_dir, L"ignored process " + process_name);
        return 0;
    }

    const std::wstring config_path = module_dir + L"\\WRChat_Client.ini";
    const std::wstring overlay_exe = ResolveOverlayExe(module_dir, config_path);
    const std::wstring voice_dll = ResolveVoiceDll(module_dir, config_path);
    StartOverlay(module_dir, overlay_exe, GetCurrentProcessId());
    LoadVoiceModule(module_dir, voice_dll);
    return 0;
}

HMODULE RealVersion()
{
    if (g_real_version) {
        return g_real_version;
    }

    wchar_t system_dir[MAX_PATH]{};
    GetSystemDirectoryW(system_dir, MAX_PATH);
    const std::wstring path = std::wstring(system_dir) + L"\\version.dll";
    g_real_version = LoadLibraryW(path.c_str());
    return g_real_version;
}

template <typename Fn>
Fn Resolve(const char* name)
{
    HMODULE real = RealVersion();
    if (!real) {
        return nullptr;
    }
    return reinterpret_cast<Fn>(GetProcAddress(real, name));
}
}

extern "C" BOOL WINAPI GetFileVersionInfoA(LPCSTR file_name, DWORD handle, DWORD len, LPVOID data)
{
    using Fn = BOOL(WINAPI*)(LPCSTR, DWORD, DWORD, LPVOID);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoA")) return fn(file_name, handle, len, data);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

extern "C" BOOL WINAPI GetFileVersionInfoByHandle(DWORD handle, DWORD len, LPVOID data)
{
    using Fn = BOOL(WINAPI*)(DWORD, DWORD, LPVOID);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoByHandle")) return fn(handle, len, data);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

extern "C" BOOL WINAPI GetFileVersionInfoExA(DWORD flags, LPCSTR file_name, DWORD handle, DWORD len, LPVOID data)
{
    using Fn = BOOL(WINAPI*)(DWORD, LPCSTR, DWORD, DWORD, LPVOID);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoExA")) return fn(flags, file_name, handle, len, data);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

extern "C" BOOL WINAPI GetFileVersionInfoExW(DWORD flags, LPCWSTR file_name, DWORD handle, DWORD len, LPVOID data)
{
    using Fn = BOOL(WINAPI*)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoExW")) return fn(flags, file_name, handle, len, data);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

extern "C" DWORD WINAPI GetFileVersionInfoSizeA(LPCSTR file_name, LPDWORD handle)
{
    using Fn = DWORD(WINAPI*)(LPCSTR, LPDWORD);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoSizeA")) return fn(file_name, handle);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI GetFileVersionInfoSizeExA(DWORD flags, LPCSTR file_name, LPDWORD handle)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPCSTR, LPDWORD);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoSizeExA")) return fn(flags, file_name, handle);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI GetFileVersionInfoSizeExW(DWORD flags, LPCWSTR file_name, LPDWORD handle)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPCWSTR, LPDWORD);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoSizeExW")) return fn(flags, file_name, handle);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI GetFileVersionInfoSizeW(LPCWSTR file_name, LPDWORD handle)
{
    using Fn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoSizeW")) return fn(file_name, handle);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" BOOL WINAPI GetFileVersionInfoW(LPCWSTR file_name, DWORD handle, DWORD len, LPVOID data)
{
    using Fn = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
    if (const auto fn = Resolve<Fn>("GetFileVersionInfoW")) return fn(file_name, handle, len, data);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

extern "C" DWORD WINAPI VerFindFileA(DWORD flags, LPCSTR file_name, LPCSTR win_dir, LPCSTR app_dir, LPSTR cur_dir, PUINT cur_dir_len, LPSTR dest_dir, PUINT dest_dir_len)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT, LPSTR, PUINT);
    if (const auto fn = Resolve<Fn>("VerFindFileA")) return fn(flags, file_name, win_dir, app_dir, cur_dir, cur_dir_len, dest_dir, dest_dir_len);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI VerFindFileW(DWORD flags, LPCWSTR file_name, LPCWSTR win_dir, LPCWSTR app_dir, LPWSTR cur_dir, PUINT cur_dir_len, LPWSTR dest_dir, PUINT dest_dir_len)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT, LPWSTR, PUINT);
    if (const auto fn = Resolve<Fn>("VerFindFileW")) return fn(flags, file_name, win_dir, app_dir, cur_dir, cur_dir_len, dest_dir, dest_dir_len);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI VerInstallFileA(DWORD flags, LPCSTR src_name, LPCSTR dest_name, LPCSTR src_dir, LPCSTR dest_dir, LPCSTR cur_dir, LPSTR tmp_file, PUINT tmp_file_len)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT);
    if (const auto fn = Resolve<Fn>("VerInstallFileA")) return fn(flags, src_name, dest_name, src_dir, dest_dir, cur_dir, tmp_file, tmp_file_len);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI VerInstallFileW(DWORD flags, LPCWSTR src_name, LPCWSTR dest_name, LPCWSTR src_dir, LPCWSTR dest_dir, LPCWSTR cur_dir, LPWSTR tmp_file, PUINT tmp_file_len)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT);
    if (const auto fn = Resolve<Fn>("VerInstallFileW")) return fn(flags, src_name, dest_name, src_dir, dest_dir, cur_dir, tmp_file, tmp_file_len);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI VerLanguageNameA(DWORD lang, LPSTR buffer, DWORD size)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPSTR, DWORD);
    if (const auto fn = Resolve<Fn>("VerLanguageNameA")) return fn(lang, buffer, size);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" DWORD WINAPI VerLanguageNameW(DWORD lang, LPWSTR buffer, DWORD size)
{
    using Fn = DWORD(WINAPI*)(DWORD, LPWSTR, DWORD);
    if (const auto fn = Resolve<Fn>("VerLanguageNameW")) return fn(lang, buffer, size);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

extern "C" BOOL WINAPI VerQueryValueA(LPCVOID block, LPCSTR sub_block, LPVOID* buffer, PUINT len)
{
    using Fn = BOOL(WINAPI*)(LPCVOID, LPCSTR, LPVOID*, PUINT);
    if (const auto fn = Resolve<Fn>("VerQueryValueA")) return fn(block, sub_block, buffer, len);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

extern "C" BOOL WINAPI VerQueryValueW(LPCVOID block, LPCWSTR sub_block, LPVOID* buffer, PUINT len)
{
    using Fn = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
    if (const auto fn = Resolve<Fn>("VerQueryValueW")) return fn(block, sub_block, buffer, len);
    SetLastError(ERROR_PROC_NOT_FOUND);
    return FALSE;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        CloseHandle(CreateThread(nullptr, 0, BootstrapThread, nullptr, 0, nullptr));
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_voice_module) {
            FreeLibrary(g_voice_module);
            g_voice_module = nullptr;
        }
        if (g_real_version) {
            FreeLibrary(g_real_version);
            g_real_version = nullptr;
        }
    }
    return TRUE;
}
