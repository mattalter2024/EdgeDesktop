#include "win32/raw_input_tracker.h"

extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <algorithm>
#include <cwctype>
#include <string>

namespace edgedesktop::win32 {

namespace {

constexpr USHORT kUsagePageGenericDesktop = 0x01;
constexpr USHORT kUsageGenericMouse = 0x02;
constexpr USHORT kUsageGenericX = 0x30;
constexpr USHORT kUsageGenericY = 0x31;

constexpr USHORT kUsagePageDigitizer = 0x0D;
constexpr USHORT kUsageDigitizerTouchPad = 0x05;
constexpr USHORT kUsageDigitizerTipSwitch = 0x42;
constexpr USHORT kUsageDigitizerContactCount = 0x54;

std::wstring ToUpperWide(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        ch = static_cast<wchar_t>(towupper(ch));
    }
    return out;
}

bool ContainsSubstring(const std::wstring& haystack, const wchar_t* needle) {
    return haystack.find(needle) != std::wstring::npos;
}

}  // namespace

RawInputTracker::~RawInputTracker() {
    hidCache_.clear();
    legacyTouchpadCache_.clear();
}

bool RawInputTracker::Initialize(HWND messageHwnd, MouseCallback onMouse, TouchpadCallback onTouchpad) {
    onMouse_ = std::move(onMouse);
    onTouchpad_ = std::move(onTouchpad);

    RAWINPUTDEVICE devices[2]{};

    // 1. Windows Precision Touchpad (HID Digitizer / Touch Pad)
    devices[0].usUsagePage = kUsagePageDigitizer;
    devices[0].usUsage = kUsageDigitizerTouchPad;
    devices[0].dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
    devices[0].hwndTarget = messageHwnd;

    // 2. Standard Mouse (also receives pointer deltas from legacy touchpads)
    devices[1].usUsagePage = kUsagePageGenericDesktop;
    devices[1].usUsage = kUsageGenericMouse;
    devices[1].dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
    devices[1].hwndTarget = messageHwnd;

    BOOL ok = RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE));
    RefreshDevices();
    return ok != FALSE;
}

void RawInputTracker::RefreshDevices() {
    hidCache_.clear();
    legacyTouchpadCache_.clear();
    hasPrecisionTouchpad_ = false;
    hasLegacyTouchpad_ = false;

    UINT numDevices = 0;
    if (GetRawInputDeviceList(nullptr, &numDevices, sizeof(RAWINPUTDEVICELIST)) != 0 || numDevices == 0) {
        return;
    }

    std::vector<RAWINPUTDEVICELIST> list(numDevices);
    if (GetRawInputDeviceList(list.data(), &numDevices, sizeof(RAWINPUTDEVICELIST)) == static_cast<UINT>(-1)) {
        return;
    }

    for (UINT i = 0; i < numDevices; ++i) {
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof(info);
        UINT infoSize = sizeof(info);
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICEINFO, &info, &infoSize) == static_cast<UINT>(-1)) {
            continue;
        }
        if (info.dwType == RIM_TYPEHID &&
            info.hid.usUsagePage == kUsagePageDigitizer &&
            info.hid.usUsage == kUsageDigitizerTouchPad) {
            hasPrecisionTouchpad_ = true;
        } else if (info.dwType == RIM_TYPEMOUSE) {
            if (IsLegacyTouchpadMouse(list[i].hDevice)) {
                hasLegacyTouchpad_ = true;
            }
        }
    }
}

bool RawInputTracker::IsLegacyTouchpadMouse(HANDLE hDevice) {
    if (!hDevice) return false;
    auto it = legacyTouchpadCache_.find(hDevice);
    if (it != legacyTouchpadCache_.end()) {
        return it->second;
    }

    UINT nameLen = 0;
    bool isTouchpad = false;
    if (GetRawInputDeviceInfoW(hDevice, RIDI_DEVICENAME, nullptr, &nameLen) == 0 && nameLen > 0) {
        std::wstring name(nameLen, L'\0');
        if (GetRawInputDeviceInfoW(hDevice, RIDI_DEVICENAME, name.data(), &nameLen) != static_cast<UINT>(-1)) {
            std::wstring upper = ToUpperWide(name);
            // Common hardware IDs / identifiers for Synaptics, ELAN, ALPS, FocalTech, Precision Touchpad mice
            if (ContainsSubstring(upper, L"TOUCHPAD") ||
                ContainsSubstring(upper, L"SYN") ||
                ContainsSubstring(upper, L"SYNA") ||
                ContainsSubstring(upper, L"ELAN") ||
                ContainsSubstring(upper, L"ETD") ||
                ContainsSubstring(upper, L"ALPS") ||
                ContainsSubstring(upper, L"MSFT0001") ||
                ContainsSubstring(upper, L"DLL0") ||
                ContainsSubstring(upper, L"GDX")) {
                isTouchpad = true;
            }
        }
    }

    legacyTouchpadCache_[hDevice] = isTouchpad;
    return isTouchpad;
}

RawInputTracker::HidTouchpadCache* RawInputTracker::GetOrBuildTouchpadCache(HANDLE hDevice) {
    auto it = hidCache_.find(hDevice);
    if (it != hidCache_.end()) {
        return &it->second;
    }

    UINT preparsedSize = 0;
    if (GetRawInputDeviceInfoW(hDevice, RIDI_PREPARSEDDATA, nullptr, &preparsedSize) != 0 ||
        preparsedSize == 0) {
        return nullptr;
    }

    HidTouchpadCache cache;
    cache.preparsedData.resize(preparsedSize);
    if (GetRawInputDeviceInfoW(hDevice, RIDI_PREPARSEDDATA, cache.preparsedData.data(), &preparsedSize) ==
        static_cast<UINT>(-1)) {
        return nullptr;
    }

    auto ppd = reinterpret_cast<PHIDP_PREPARSED_DATA>(cache.preparsedData.data());
    HIDP_CAPS caps{};
    if (HidP_GetCaps(ppd, &caps) != HIDP_STATUS_SUCCESS) {
        return nullptr;
    }
    if (caps.UsagePage != kUsagePageDigitizer || caps.Usage != kUsageDigitizerTouchPad) {
        return nullptr;
    }

    // Parse value caps (Contact Count, X, Y)
    USHORT valueCapsCount = caps.NumberInputValueCaps;
    if (valueCapsCount > 0) {
        std::vector<HIDP_VALUE_CAPS> valueCaps(valueCapsCount);
        if (HidP_GetValueCaps(HidP_Input, valueCaps.data(), &valueCapsCount, ppd) == HIDP_STATUS_SUCCESS) {
            std::unordered_map<USHORT, ContactCollectionCaps> byCollection;
            for (USHORT i = 0; i < valueCapsCount; ++i) {
                const HIDP_VALUE_CAPS& vc = valueCaps[i];
                if (vc.IsRange) continue;

                if (vc.UsagePage == kUsagePageDigitizer &&
                    vc.NotRange.Usage == kUsageDigitizerContactCount) {
                    cache.hasContactCount = true;
                    cache.contactCountCollection = vc.LinkCollection;
                } else if (vc.UsagePage == kUsagePageGenericDesktop &&
                           vc.NotRange.Usage == kUsageGenericX) {
                    auto& c = byCollection[vc.LinkCollection];
                    c.linkCollection = vc.LinkCollection;
                    c.xMin = vc.LogicalMin;
                    c.xMax = (vc.LogicalMax > vc.LogicalMin) ? vc.LogicalMax : (vc.LogicalMin + 1);
                } else if (vc.UsagePage == kUsagePageGenericDesktop &&
                           vc.NotRange.Usage == kUsageGenericY) {
                    auto& c = byCollection[vc.LinkCollection];
                    c.linkCollection = vc.LinkCollection;
                    c.yMin = vc.LogicalMin;
                    c.yMax = (vc.LogicalMax > vc.LogicalMin) ? vc.LogicalMax : (vc.LogicalMin + 1);
                }
            }

            // Parse button caps to find Tip Switch per contact collection
            USHORT buttonCapsCount = caps.NumberInputButtonCaps;
            if (buttonCapsCount > 0) {
                std::vector<HIDP_BUTTON_CAPS> buttonCaps(buttonCapsCount);
                if (HidP_GetButtonCaps(HidP_Input, buttonCaps.data(), &buttonCapsCount, ppd) ==
                    HIDP_STATUS_SUCCESS) {
                    for (USHORT i = 0; i < buttonCapsCount; ++i) {
                        const HIDP_BUTTON_CAPS& bc = buttonCaps[i];
                        if (!bc.IsRange &&
                            bc.UsagePage == kUsagePageDigitizer &&
                            bc.NotRange.Usage == kUsageDigitizerTipSwitch) {
                            auto cIt = byCollection.find(bc.LinkCollection);
                            if (cIt != byCollection.end()) {
                                cIt->second.hasTipSwitch = true;
                            }
                        }
                    }
                }
            }

            for (auto& kv : byCollection) {
                if (kv.second.xMax > kv.second.xMin && kv.second.yMax > kv.second.yMin) {
                    cache.contacts.push_back(kv.second);
                }
            }
            std::sort(cache.contacts.begin(), cache.contacts.end(),
                      [](const ContactCollectionCaps& a, const ContactCollectionCaps& b) {
                          return a.linkCollection < b.linkCollection;
                      });
        }
    }

    auto inserted = hidCache_.emplace(hDevice, std::move(cache));
    return &inserted.first->second;
}

void RawInputTracker::ParseTouchpadReport(HANDLE hDevice, const RAWHID& rawHid) {
    if (rawHid.dwCount == 0 || rawHid.dwSizeHid == 0) {
        return;
    }

    HidTouchpadCache* cache = GetOrBuildTouchpadCache(hDevice);
    if (!cache || cache->contacts.empty()) {
        return;
    }

    hasPrecisionTouchpad_ = true;
    auto ppd = reinterpret_cast<PHIDP_PREPARSED_DATA>(cache->preparsedData.data());

    for (DWORD packetIdx = 0; packetIdx < rawHid.dwCount; ++packetIdx) {
        const BYTE* reportPtr = rawHid.bRawData + (packetIdx * rawHid.dwSizeHid);
        auto reportMut = const_cast<PCHAR>(reinterpret_cast<const char*>(reportPtr));

        ULONG reportedCount = 0;
        bool gotContactCount = false;
        if (cache->hasContactCount) {
            if (HidP_GetUsageValue(HidP_Input,
                                   kUsagePageDigitizer,
                                   cache->contactCountCollection,
                                   kUsageDigitizerContactCount,
                                   &reportedCount,
                                   ppd,
                                   reportMut,
                                   rawHid.dwSizeHid) == HIDP_STATUS_SUCCESS) {
                gotContactCount = true;
            }
        }

        int activeContacts = 0;
        double sumNormX = 0.0;
        double sumNormY = 0.0;

        for (size_t i = 0; i < cache->contacts.size(); ++i) {
            const ContactCollectionCaps& c = cache->contacts[i];

            bool tipDown = true;
            if (c.hasTipSwitch) {
                USAGE usages[16]{};
                ULONG usageLen = 16;
                if (HidP_GetUsages(HidP_Input,
                                   kUsagePageDigitizer,
                                   c.linkCollection,
                                   usages,
                                   &usageLen,
                                   ppd,
                                   reportMut,
                                   rawHid.dwSizeHid) == HIDP_STATUS_SUCCESS) {
                    tipDown = false;
                    for (ULONG u = 0; u < usageLen; ++u) {
                        if (usages[u] == kUsageDigitizerTipSwitch) {
                            tipDown = true;
                            break;
                        }
                    }
                }
            } else if (gotContactCount && i >= reportedCount) {
                tipDown = false;
            }

            if (!tipDown) {
                continue;
            }

            ULONG rawX = 0;
            ULONG rawY = 0;
            bool okX = (HidP_GetUsageValue(HidP_Input,
                                           kUsagePageGenericDesktop,
                                           c.linkCollection,
                                           kUsageGenericX,
                                           &rawX,
                                           ppd,
                                           reportMut,
                                           rawHid.dwSizeHid) == HIDP_STATUS_SUCCESS);
            bool okY = (HidP_GetUsageValue(HidP_Input,
                                           kUsagePageGenericDesktop,
                                           c.linkCollection,
                                           kUsageGenericY,
                                           &rawY,
                                           ppd,
                                           reportMut,
                                           rawHid.dwSizeHid) == HIDP_STATUS_SUCCESS);

            if (okX && okY) {
                double nx = static_cast<double>(static_cast<LONG>(rawX) - c.xMin) /
                            static_cast<double>(c.xMax - c.xMin);
                double ny = static_cast<double>(static_cast<LONG>(rawY) - c.yMin) /
                            static_cast<double>(c.yMax - c.yMin);
                nx = std::max(0.0, std::min(1.0, nx));
                ny = std::max(0.0, std::min(1.0, ny));
                sumNormX += nx;
                sumNormY += ny;
                ++activeContacts;
            }
        }

        TouchpadFrame frame;
        if (activeContacts > 0) {
            frame.contactCount = activeContacts;
            frame.avgNormX = static_cast<float>(sumNormX / static_cast<double>(activeContacts));
            frame.avgNormY = static_cast<float>(sumNormY / static_cast<double>(activeContacts));
        } else if (gotContactCount && reportedCount == 0) {
            frame.contactCount = 0;
        } else {
            frame.contactCount = 0;
        }

        if (onTouchpad_) {
            onTouchpad_(frame);
        }
    }
}

void RawInputTracker::HandleRawInput(HRAWINPUT hRawInput) {
    UINT size = 0;
    if (GetRawInputData(hRawInput, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) {
        return;
    }

    if (rawInputBuffer_.size() < size) {
        rawInputBuffer_.resize(size);
    }

    if (GetRawInputData(hRawInput, RID_INPUT, rawInputBuffer_.data(), &size, sizeof(RAWINPUTHEADER)) != size) {
        return;
    }

    const auto* raw = reinterpret_cast<const RAWINPUT*>(rawInputBuffer_.data());
    if (raw->header.dwType == RIM_TYPEHID) {
        ParseTouchpadReport(raw->header.hDevice, raw->data.hid);
    } else if (raw->header.dwType == RIM_TYPEMOUSE) {
        const RAWMOUSE& mouse = raw->data.mouse;
        if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 &&
            (mouse.lLastX != 0 || mouse.lLastY != 0)) {
            RawMouseDelta delta;
            delta.dx = static_cast<int>(mouse.lLastX);
            delta.dy = static_cast<int>(mouse.lLastY);
            delta.source = IsLegacyTouchpadMouse(raw->header.hDevice)
                               ? InputSource::Touchpad
                               : InputSource::Mouse;
            if (onMouse_) {
                onMouse_(delta);
            }
        }
    }
}

}  // namespace edgedesktop::win32
