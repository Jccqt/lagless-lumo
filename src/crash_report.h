// If the app crashes, writes a short report next to the exe saying what went
// wrong (lagless-lumo-crash.txt), a copy of the log, and a small dump file
// that a developer can open. Nothing is sent anywhere.
#pragma once

#include <string>

namespace lumo {

// Call once at start, after LogInit.
void InstallCrashHandler();

// True if the last run crashed. Clears the flag, so it is told only once.
bool TakeLastCrash();

// The report's full path, for messages.
std::wstring CrashReportPath();

}  // namespace lumo
