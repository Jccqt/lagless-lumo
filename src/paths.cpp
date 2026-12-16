#include "paths.h"

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

#include "log.h"

namespace lumo {

std::wstring ExeFolder() {
    wchar_t buffer[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    std::wstring path(buffer, len);
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : path.substr(0, slash);
}

bool MakeWritableFolder(const std::wstring& folder) {
    if (folder.empty()) return false;
    const int made = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    if (made != ERROR_SUCCESS && made != ERROR_ALREADY_EXISTS && made != ERROR_FILE_EXISTS) {
        return false;
    }
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        return false;
    }
    // A small file that removes itself, to be sure writing works there.
    const std::wstring probe = folder + L"\\.lagless-lumo-write-test";
    HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_HIDDEN |
                                  FILE_FLAG_DELETE_ON_CLOSE,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

std::wstring SaveFolder(const std::wstring& custom, const wchar_t* subfolder, bool pictures,
                        std::wstring& note) {
    note.clear();
    if (!custom.empty()) {
        if (MakeWritableFolder(custom)) return custom;
        Log(L"The chosen save folder \"%s\" is missing or read-only; using the default.",
            custom.c_str());
        note = L"The chosen folder can't be used, so the default folder is used.";
    }
    const std::wstring local = ExeFolder() + L"\\" + subfolder;
    if (MakeWritableFolder(local)) return local;

    PWSTR known = nullptr;
    std::wstring fallback;
    if (SUCCEEDED(SHGetKnownFolderPath(pictures ? FOLDERID_Pictures : FOLDERID_Videos, 0, nullptr,
                                       &known))) {
        fallback = std::wstring(known) + L"\\Lagless Lumo";
    }
    CoTaskMemFree(known);
    if (!fallback.empty() && MakeWritableFolder(fallback)) {
        Log(L"The folder next to the app is read-only; saving to %s.", fallback.c_str());
        if (note.empty()) note = L"The app's folder is read-only, so files go to " + fallback + L".";
        return fallback;
    }
    Log(L"No writable folder found for %s.", subfolder);
    return L"";
}

std::wstring TimestampedPath(const std::wstring& folder, const wchar_t* extension) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t name[96];
    _snwprintf_s(name, _countof(name), _TRUNCATE, L"Lagless Lumo %04u-%02u-%02u %02u-%02u-%02u",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring base = folder + L"\\" + name;
    std::wstring path = base + extension;
    for (int n = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && n < 100; ++n) {
        path = base + L" (" + std::to_wstring(n) + L")" + extension;
    }
    return path;
}

std::wstring FileNameOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

}  // namespace lumo
