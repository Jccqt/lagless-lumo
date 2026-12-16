#include "crash_report.h"

#include <windows.h>
#include <dbghelp.h>

#include <cstdio>
#include <cstdlib>
#include <exception>

#include "log.h"
#include "paths.h"

namespace lumo {
namespace {

// Everything the handler needs is made at start, so it does not have to
// allocate memory or load anything while the process is broken.
wchar_t g_reportPath[MAX_PATH];
wchar_t g_dumpPath[MAX_PATH];
wchar_t g_logCopyPath[MAX_PATH];
wchar_t g_logPath[MAX_PATH];
wchar_t g_markerPath[MAX_PATH];
volatile LONG g_writing = 0;

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION,
                                          PMINIDUMP_CALLBACK_INFORMATION);
MiniDumpWriteDumpFn g_writeDump = nullptr;

const wchar_t* ExceptionName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION: return L"access violation (bad memory access)";
        case EXCEPTION_STACK_OVERFLOW: return L"stack overflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return L"illegal instruction";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return L"divide by zero";
        case EXCEPTION_IN_PAGE_ERROR: return L"page error (a file or disk could not be read)";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return L"array bounds exceeded";
        case EXCEPTION_PRIV_INSTRUCTION: return L"privileged instruction";
        case 0xC0000409: return L"stack buffer overrun or fast fail";
        case 0xE06D7363: return L"unhandled C++ exception";
        default: return L"unknown error";
    }
}

void WriteUtf8(HANDLE file, const wchar_t* text) {
    char utf8[8192];
    const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8), nullptr, nullptr);
    DWORD written = 0;
    if (n > 1) WriteFile(file, utf8, static_cast<DWORD>(n - 1), &written, nullptr);
}

void WriteReport(EXCEPTION_POINTERS* ep, const wchar_t* reason) {
    if (InterlockedExchange(&g_writing, 1) != 0) return;  // one report only

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t what[512] = L"";
    wchar_t where[MAX_PATH + 64] = L"unknown";
    if (ep && ep->ExceptionRecord) {
        const EXCEPTION_RECORD* r = ep->ExceptionRecord;
        if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
            const ULONG_PTR kind = r->ExceptionInformation[0];
            _snwprintf_s(what, _countof(what), _TRUNCATE, L"0x%08lX, %s, %s address 0x%p",
                         r->ExceptionCode, ExceptionName(r->ExceptionCode),
                         kind == 0 ? L"reading" : kind == 1 ? L"writing" : L"running",
                         reinterpret_cast<void*>(r->ExceptionInformation[1]));
        } else {
            _snwprintf_s(what, _countof(what), _TRUNCATE, L"0x%08lX, %s", r->ExceptionCode,
                         ExceptionName(r->ExceptionCode));
        }
        HMODULE module = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCWSTR>(r->ExceptionAddress), &module)) {
            wchar_t name[MAX_PATH] = L"";
            GetModuleFileNameW(module, name, MAX_PATH);
            const wchar_t* base = name;
            for (const wchar_t* p = name; *p; ++p) {
                if (*p == L'\\' || *p == L'/') base = p + 1;
            }
            _snwprintf_s(where, _countof(where), _TRUNCATE, L"%s + 0x%llX", base,
                         static_cast<unsigned long long>(
                             reinterpret_cast<const BYTE*>(r->ExceptionAddress) -
                             reinterpret_cast<const BYTE*>(module)));
        }
    } else {
        _snwprintf_s(what, _countof(what), _TRUNCATE, L"%s", reason);
    }

    wchar_t text[4096];
    _snwprintf_s(text, _countof(text), _TRUNCATE,
                 L"Lagless Lumo closed because of an error.\r\n"
                 L"\r\n"
                 L"Time:    %04u-%02u-%02u %02u:%02u:%02u\r\n"
                 L"Version: %S\r\n"
                 L"Error:   %s\r\n"
                 L"Where:   %s\r\n"
                 L"Thread:  %lu\r\n"
                 L"\r\n"
                 L"Nothing was sent anywhere. To help fix it, open an issue at\r\n"
                 L"https://github.com/Jccqt/lagless-lumo/issues and attach this file,\r\n"
                 L"lagless-lumo-crash.log and lagless-lumo-crash.dmp (all next to the app).\r\n"
                 L"Say what you were doing when it closed.\r\n",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, LUMO_VERSION,
                 what, where, GetCurrentThreadId());

    HANDLE file = CreateFileW(g_reportPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        WriteUtf8(file, text);
        CloseHandle(file);
    }

    // The log is started fresh on each run, so a copy keeps it for the report.
    CopyFileW(g_logPath, g_logCopyPath, FALSE);

    if (g_writeDump) {
        HANDLE dump = CreateFileW(g_dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (dump != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info = {};
            info.ThreadId = GetCurrentThreadId();
            info.ExceptionPointers = ep;
            info.ClientPointers = FALSE;
            g_writeDump(GetCurrentProcess(), GetCurrentProcessId(), dump,
                        static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo),
                        ep ? &info : nullptr, nullptr, nullptr);
            CloseHandle(dump);
        }
    }

    // Tells the next run to mention it.
    HANDLE marker = CreateFileW(g_markerPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_HIDDEN, nullptr);
    if (marker != INVALID_HANDLE_VALUE) CloseHandle(marker);
}

LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS* ep) {
    WriteReport(ep, L"");
    return EXCEPTION_EXECUTE_HANDLER;  // ends the process
}

void OnTerminate() {
    WriteReport(nullptr, L"the app stopped because of an unexpected C++ error (std::terminate)");
    std::_Exit(3);
}

void Copy(wchar_t (&out)[MAX_PATH], const std::wstring& path) {
    wcsncpy_s(out, path.c_str(), _TRUNCATE);
}

}  // namespace

void InstallCrashHandler() {
    const std::wstring folder = ExeFolder();
    Copy(g_reportPath, folder + L"\\lagless-lumo-crash.txt");
    Copy(g_dumpPath, folder + L"\\lagless-lumo-crash.dmp");
    Copy(g_logCopyPath, folder + L"\\lagless-lumo-crash.log");
    Copy(g_markerPath, folder + L"\\lagless-lumo-crash.new");
    Copy(g_logPath, LogFilePath());

    if (HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        g_writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(
            reinterpret_cast<void*>(GetProcAddress(dbghelp, "MiniDumpWriteDump")));
    }
    SetUnhandledExceptionFilter(&OnUnhandledException);
    std::set_terminate(&OnTerminate);
}

bool TakeLastCrash() {
    if (GetFileAttributesW(g_markerPath) == INVALID_FILE_ATTRIBUTES) return false;
    DeleteFileW(g_markerPath);
    return true;
}

std::wstring CrashReportPath() { return g_reportPath; }

}  // namespace lumo
