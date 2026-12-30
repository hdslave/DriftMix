// The unit's MIDI ports (plan §9.2, §13.1): the DIN sockets ("din", slot 0: snddinmidi raw MIDI + the /dev/din_midi
// realtime queue + the /proc/midi_through OUT/THRU switch), the USB-B gadget ("usb-b", slot 1, while the port is in
// MIDI mode) and every class-compliant USB MIDI device on the USB-A port (shared raw MIDI). MASS STORAGE MODE
// switches the USB-B gadget (io/UsbGadget.h). Hot-plug: the kernel's sound uevents.
#pragma once

#include "hal/Midi.h"
#include "platform/imx6/io/DdjDisplay.h"
#include "platform/shared/linux/system/Uevent.h"

#include <string>
#include <vector>

namespace platform::imx6
{
struct UnitMidiPort
{
    hal::MidiPortInfo info;
    std::string device; // its ALSA name
};

class Imx6MidiSystem final : public hal::MidiSystem
{
public:
    explicit Imx6MidiSystem(const base::threads::ThreadMap& map) : map_(map) {}
    hal::DdjDisplay* ddjDisplay() override
    {
        if (! attempted_)
        {
            attempted_ = true;
            display_ = io::startDdjDisplay(map_);
        }
        return display_.get();
    }
    std::vector<hal::MidiPortInfo> list() override;
    base::Result<std::unique_ptr<hal::MidiPort>> open(const std::string& id) override;
    int changeHandle() const noexcept override { return watch_.handle(); }
    std::uint64_t changeCount() noexcept override { return watch_.count(); }
    hal::UsbDeviceMode usbDeviceMode() const override;
    base::Result<void> setUsbDeviceMode(hal::UsbDeviceMode mode) override;

private:
    const base::threads::ThreadMap& map_;
    std::unique_ptr<hal::DdjDisplay> display_;
    bool attempted_ = false;
    shared::linux_sys::HotplugWatch watch_ {"sound"};
    std::vector<UnitMidiPort> listed_; // by the last list(): open() asks every sound card again only for another id
};
} // namespace platform::imx6
