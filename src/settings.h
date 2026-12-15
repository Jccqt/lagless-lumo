// Saved settings: lagless-lumo.ini next to the .exe, written by the
// settings menu.
#pragma once

#include <string>

#include "options.h"

namespace lumo {

std::wstring SettingsFilePath();

// Fills in options from the settings file, if there is one.
void LoadSettings(Options& options);

// Writes the saved settings. Command-line options are never saved.
void SaveSettings(const Options& options);

// Deletes the settings file, so the defaults apply.
void ResetSettings();

}  // namespace lumo
