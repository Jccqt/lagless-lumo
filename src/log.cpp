#include "log.h"

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace lumo {
namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;
bool g_console = false;
std::wstring g_path;

std::wstring ExeDirectory() {
    wchar_t buffer[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    std::wstring path(buffer, len);
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}

void WriteToConsole(const std::wstring& text) {
    if (!g_console) return;
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == nullptr || out == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    if (!WriteConsoleW(out, text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr)) {
        // Output is redirected to a file or pipe: write UTF-8 instead.
        int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                       nullptr, 0, nullptr, nullptr);
        std::string utf8(static_cast<size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(),
                            size, nullptr, nullptr);
        WriteFile(out, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
}

}  // namespace

void LogInit() {
    // When started from cmd or PowerShell, print to that console too.
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        g_console = true;
    } else if (GetStdHandle(STD_OUTPUT_HANDLE) != nullptr &&
               GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN) {
        g_console = true;  // Output redirected to a file or pipe.
    }

    g_path = ExeDirectory() + L"\\lagless-lumo.log";
    if (_wfopen_s(&g_file, g_path.c_str(), L"w, ccs=UTF-8") != 0) {
        g_file = nullptr;
    }
}

void LogShutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        fclose(g_file);
        g_file = nullptr;
    }
}

void Log(const wchar_t* fmt, ...) {
    wchar_t message[2048];
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(message, _countof(message), _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[2200];
    _snwprintf_s(line, _countof(line), _TRUNCATE, L"[%02u:%02u:%02u.%03u] %s\n", st.wHour,
                 st.wMinute, st.wSecond, st.wMilliseconds, message);

    std::lock_guard<std::mutex> lock(g_mutex);
    OutputDebugStringW(line);
    if (g_file) {
        fputws(line, g_file);
        fflush(g_file);
    }
    WriteToConsole(line);
}

void ConsolePrint(const std::wstring& text) {
    std::lock_guard<std::mutex> lock(g_mutex);
    WriteToConsole(text);
    if (g_file) {
        fputws(text.c_str(), g_file);
        fflush(g_file);
    }
}

std::wstring HrToString(HRESULT hr) {
    wchar_t* text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, static_cast<DWORD>(hr), 0, reinterpret_cast<wchar_t*>(&text), 0,
                   nullptr);
    wchar_t code[16];
    _snwprintf_s(code, _countof(code), _TRUNCATE, L"0x%08X", static_cast<unsigned>(hr));
    std::wstring result = code;
    if (text) {
        std::wstring msg = text;
        LocalFree(text);
        while (!msg.empty() && (msg.back() == L'\n' || msg.back() == L'\r' || msg.back() == L' ')) {
            msg.pop_back();
        }
        result += L" (" + msg + L")";
    }
    return result;
}

std::wstring LogFilePath() { return g_path; }

}  // namespace lumo
