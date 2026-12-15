#include "device_info.h"

#include <cfgmgr32.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>

#include "log.h"

using Microsoft::WRL::ComPtr;

namespace lumo {
namespace {

// Defined here rather than through <initguid.h> + <devpkey.h> so this file
// does not depend on GUID instantiation order.
const DEVPROPKEY kDevContainerId = {
    {0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};
const PROPERTYKEY kPropFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const PROPERTYKEY kPropContainerId = {
    {0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};

// Devices built into the PC all share this container id, so it says nothing.
const GUID kNullContainer = {
    0x00000000, 0x0000, 0x0000, {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

bool UsefulContainer(const GUID& g) {
    return g != GUID_NULL && g != kNullContainer;
}

// Turns a device interface path such as
//   \\?\usb#vid_1234&pid_5678&mi_00#7&1a2b3c&0&0000#{guid}\global
// into its device instance id
//   USB\VID_1234&PID_5678&MI_00\7&1a2b3c&0&0000
std::wstring InstanceIdFromInterface(const std::wstring& symbolicLink) {
    std::wstring s = symbolicLink;
    if (s.rfind(L"\\\\?\\", 0) == 0 || s.rfind(L"\\\\.\\", 0) == 0) s = s.substr(4);
    std::wstring parts[3];
    size_t start = 0;
    for (int i = 0; i < 3; ++i) {
        size_t hash = s.find(L'#', start);
        if (hash == std::wstring::npos) return L"";
        parts[i] = s.substr(start, hash - start);
        start = hash + 1;
    }
    (void)start;
    return parts[0] + L"\\" + parts[1] + L"\\" + parts[2];
}

GUID ContainerIdFromInterface(const std::wstring& symbolicLink) {
    GUID result = GUID_NULL;
    std::wstring instanceId = InstanceIdFromInterface(symbolicLink);
    if (instanceId.empty()) return result;
    DEVINST devInst = 0;
    if (CM_Locate_DevNodeW(&devInst, const_cast<wchar_t*>(instanceId.c_str()),
                           CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
        return result;
    }
    GUID container = GUID_NULL;
    ULONG size = sizeof(container);
    DEVPROPTYPE type = 0;
    if (CM_Get_DevNode_PropertyW(devInst, &kDevContainerId, &type,
                                 reinterpret_cast<PBYTE>(&container), &size,
                                 0) == CR_SUCCESS &&
        type == DEVPROP_TYPE_GUID) {
        result = container;
    }
    return result;
}

std::wstring GetString(IMFActivate* activate, const GUID& key) {
    wchar_t* value = nullptr;
    UINT32 length = 0;
    std::wstring result;
    if (SUCCEEDED(activate->GetAllocatedString(key, &value, &length))) {
        result.assign(value, length);
        CoTaskMemFree(value);
    }
    return result;
}

std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

// Higher means "more likely to be an HDMI capture card".
int CaptureCardScore(const std::wstring& name) {
    const std::wstring n = Lower(name);
    static const wchar_t* kAvoid[] = {L"virtual", L"integrated", L"webcam", L"facetime",
                                      L"ir camera", L"front", L"rear", L"droidcam", L"iriun"};
    for (auto* word : kAvoid) {
        if (n.find(word) != std::wstring::npos) return -10;
    }
    static const wchar_t* kGood[] = {L"acasis", L"vc-002", L"vp-002", L"capture", L"hdmi",
                                     L"cam link", L"elgato", L"avermedia", L"live gamer",
                                     L"magewell", L"usb3", L"uvc", L"video"};
    int score = 0;
    for (auto* word : kGood) {
        if (n.find(word) != std::wstring::npos) score += 2;
    }
    if (n.find(L"camera") != std::wstring::npos) score -= 1;
    return score;
}

}  // namespace

bool ContainsNoCase(const std::wstring& text, const std::wstring& part) {
    return Lower(text).find(Lower(part)) != std::wstring::npos;
}

std::wstring GuidToString(const GUID& guid) {
    wchar_t buffer[64] = {};
    StringFromGUID2(guid, buffer, 64);
    return buffer;
}

std::vector<VideoDevice> EnumerateVideoDevices() {
    std::vector<VideoDevice> devices;

    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 1))) return devices;
    attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFEnumDeviceSources(attributes.Get(), &activates, &count);
    if (FAILED(hr)) {
        Log(L"Could not list video devices: %s", HrToString(hr).c_str());
        return devices;
    }

    for (UINT32 i = 0; i < count; ++i) {
        VideoDevice device;
        device.index = static_cast<int>(i);
        device.name = GetString(activates[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME);
        device.symbolicLink =
            GetString(activates[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK);
        device.containerId = ContainerIdFromInterface(device.symbolicLink);
        devices.push_back(device);
        activates[i]->Release();
    }
    CoTaskMemFree(activates);
    return devices;
}

std::vector<AudioDevice> EnumerateAudioCaptureDevices() {
    std::vector<AudioDevice> devices;

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  IID_PPV_ARGS(&enumerator));
    if (FAILED(hr)) return devices;

    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection))) {
        return devices;
    }
    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(collection->Item(i, &device))) continue;

        AudioDevice info;
        wchar_t* id = nullptr;
        if (SUCCEEDED(device->GetId(&id))) {
            info.id = id;
            CoTaskMemFree(id);
        }

        ComPtr<IPropertyStore> props;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
            PROPVARIANT value;
            PropVariantInit(&value);
            if (SUCCEEDED(props->GetValue(kPropFriendlyName, &value)) && value.vt == VT_LPWSTR) {
                info.name = value.pwszVal;
            }
            PropVariantClear(&value);
            if (SUCCEEDED(props->GetValue(kPropContainerId, &value)) && value.vt == VT_CLSID &&
                value.puuid) {
                info.containerId = *value.puuid;
            }
            PropVariantClear(&value);
        }
        devices.push_back(info);
    }
    return devices;
}

int ChooseVideoDevice(const std::vector<VideoDevice>& devices, int index,
                      const std::wstring& name) {
    if (devices.empty()) return -1;
    if (index >= 0) return index < static_cast<int>(devices.size()) ? index : -1;
    if (!name.empty()) {
        for (const auto& d : devices) {
            if (ContainsNoCase(d.name, name)) return d.index;
        }
        return -1;
    }
    int best = 0;
    int bestScore = CaptureCardScore(devices[0].name);
    for (size_t i = 1; i < devices.size(); ++i) {
        int score = CaptureCardScore(devices[i].name);
        if (score > bestScore) {
            best = static_cast<int>(i);
            bestScore = score;
        }
    }
    return best;
}

int ChooseAudioDevice(const std::vector<AudioDevice>& devices, const VideoDevice* video,
                      const std::wstring& name) {
    if (!name.empty()) {
        for (size_t i = 0; i < devices.size(); ++i) {
            if (ContainsNoCase(devices[i].name, name)) return static_cast<int>(i);
        }
        return -1;
    }
    if (!video) return -1;
    if (UsefulContainer(video->containerId)) {
        for (size_t i = 0; i < devices.size(); ++i) {
            if (devices[i].containerId == video->containerId) return static_cast<int>(i);
        }
    }
    // Windows often names the card's audio input after the card, for
    // example "Digital Audio Interface (USB3 Video)".
    if (!video->name.empty()) {
        for (size_t i = 0; i < devices.size(); ++i) {
            if (ContainsNoCase(devices[i].name, video->name)) return static_cast<int>(i);
        }
    }
    return -1;
}

}  // namespace lumo
