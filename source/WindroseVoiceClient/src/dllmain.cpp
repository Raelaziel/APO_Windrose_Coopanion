#include <windows.h>

#include <cwchar>
#include <string>
#include <vector>

namespace
{
HMODULE g_module = nullptr;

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

std::wstring ToLower(std::wstring value)
{
    for (wchar_t& ch : value) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return value;
}

std::wstring ModulePath()
{
    wchar_t buffer[MAX_PATH]{};
    GetModuleFileNameW(g_module, buffer, MAX_PATH);
    return buffer;
}

void AppendLog(const std::wstring& line)
{
    const std::wstring log_path = DirectoryOf(ModulePath()) + L"\\WindroseVoiceClient.log";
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

DWORD WINAPI BootstrapThread(void*)
{
    Sleep(1500);

    wchar_t process_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, process_path, MAX_PATH);
    const std::wstring process_name = ToLower(FileNameOf(process_path));
    if (process_name != L"windrose-win64-shipping.exe") {
        AppendLog(L"ignored process " + process_name);
        return 0;
    }

    AppendLog(L"WindroseVoiceClient scaffold loaded");

    const bool eos_loaded = GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll") != nullptr;
    const bool engine_version_proxy_loaded = GetModuleHandleW(L"version.dll") != nullptr;
    AppendLog(std::wstring(L"EOSSDK-Win64-Shipping.dll=") + (eos_loaded ? L"loaded" : L"missing"));
    AppendLog(std::wstring(L"version.dll=") + (engine_version_proxy_loaded ? L"loaded" : L"missing"));
    AppendLog(L"next step: local player controller lookup + ClientEnableNetworkVoice/ToggleSpeaking diagnostics");
    return 0;
}
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, BootstrapThread, nullptr, 0, nullptr);
        if (thread) {
            CloseHandle(thread);
        }
    }
    return TRUE;
}
