// Where the app keeps its files, and folders for screenshots and recordings.
#pragma once

#include <string>

namespace lumo {

// The folder LaglessLumo.exe is in, without a trailing backslash.
std::wstring ExeFolder();

// Makes the folder (and any missing parents) and checks that a file can be
// written there. Returns false if not.
bool MakeWritableFolder(const std::wstring& folder);

// The folder to save screenshots or recordings in.
//   custom: the folder picked in the settings, or empty for the default.
//   subfolder: "Screenshots" or "Recordings", made next to the exe by default.
// If the picked folder is missing or read-only, the default is used and note
// says so. If the folder next to the exe is read-only too, the user's
// Videos or Pictures folder is used. Returns empty if nothing is writable.
std::wstring SaveFolder(const std::wstring& custom, const wchar_t* subfolder, bool pictures,
                        std::wstring& note);

// A file name with the date and time, like
// "Lagless Lumo 2026-12-16 21-30-05.mp4". Adds " (2)" if it already exists.
std::wstring TimestampedPath(const std::wstring& folder, const wchar_t* extension);

// The last part of a path, for short on-screen messages.
std::wstring FileNameOf(const std::wstring& path);

}  // namespace lumo
