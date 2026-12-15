// Simple logging to a file next to the .exe, the debugger, and the
// parent console (when started from a terminal).
#pragma once

#include <windows.h>

#include <string>

namespace lumo {

void LogInit();
void LogShutdown();

// printf-style logging. Thread-safe.
void Log(const wchar_t* fmt, ...);

// Writes text to the parent console only (used by --list and --help).
void ConsolePrint(const std::wstring& text);

// Formats an HRESULT as "0x80070005 (Access is denied.)".
std::wstring HrToString(HRESULT hr);

// Path of the log file, for showing to the user.
std::wstring LogFilePath();

}  // namespace lumo
