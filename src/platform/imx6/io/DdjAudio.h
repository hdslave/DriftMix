// Original DDJ-1000 playback on the SP-16 USB host. Interface 0 is vendor-specific.
// MIDI and HID stay with their kernel drivers. No device is opened during enumeration.
#pragma once

#include "base/threads/ThreadMap.h"
#include "hal/Audio.h"
#include "hal/DdjAudio.h"

namespace platform::imx6::io
{
bool ddjPresent();
hal::AudioDeviceInfo ddjInfo();
using DdjResult = base::Result<std::unique_ptr<hal::AudioDevice>>;
DdjResult openDdj(const hal::AudioRequest& request, const base::threads::ThreadMap& map);

// Pack four planar outputs into a zero-initialized transfer (18 bytes per frame).
// Reuse the same buffer only for DDJ output so its last stereo pair stays silent.
void packDdjOutput(const hal::AudioIO& io, std::uint8_t* dst) noexcept;

// Takes ownership of the descriptor even on failure. Tests supply a socket and record the usbfs requests.
using UsbIoctl = int (*)(int, unsigned long, void*) noexcept;
DdjResult adoptDdj(int fd, const base::threads::ThreadMap& map, UsbIoctl usb);
} // namespace platform::imx6::io
