// Finding capture devices: video (Media Foundation) and audio (WASAPI).
#pragma once

#include <windows.h>
#include <cguid.h>

#include <string>
#include <vector>

namespace lumo {

struct VideoDevice {
    int index = 0;
    std::wstring name;
    std::wstring symbolicLink;   // stable id used to open the device again
    GUID containerId = GUID_NULL;  // groups the video and audio parts of one USB device
};

struct AudioDevice {
    std::wstring name;
    std::wstring id;             // WASAPI endpoint id
    GUID containerId = GUID_NULL;
};

std::vector<VideoDevice> EnumerateVideoDevices();
std::vector<AudioDevice> EnumerateAudioCaptureDevices();

// Picks the video device to use. Returns -1 when none fits.
// Without an index or name, prefers names that look like a capture card
// over webcams and virtual cameras.
int ChooseVideoDevice(const std::vector<VideoDevice>& devices, int index, const std::wstring& name);

// Picks the audio input that belongs to the chosen video device: an exact
// name match if one was given, otherwise the input inside the same USB
// device (same container id), otherwise a name match. Returns -1 when none
// fits, so we never play a microphone by accident.
int ChooseAudioDevice(const std::vector<AudioDevice>& devices, const VideoDevice* video,
                      const std::wstring& name);

bool ContainsNoCase(const std::wstring& text, const std::wstring& part);
std::wstring GuidToString(const GUID& guid);

}  // namespace lumo
