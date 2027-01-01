// Original DDJ-1000 MIDI mode. The live mix survives MIDI disconnects on the message thread.
#pragma once

#include "app/DdjJog.h"
#include "base/Limits.h"
#include "engine/mix/DjEffects.h"
#include "midi/PortManager.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace app
{
class DeckHost;
class EngineHost;

class Ddj1000
{
public:
    Ddj1000(EngineHost* engine, const std::string& name) : engine_(engine), name_(name) {}
    const std::string& name() const noexcept { return name_; }
    void display(hal::DdjDisplay* display) { display_ = display; }
    std::string_view jogText() const noexcept
    {
        if (displaySession_)
            return "HID / GRAPHICS";
        using Probe = hal::DdjDisplay::Probe;
        const auto probe = display_ ? display_->probe() : Probe::Unavailable;
        if (probe == Probe::Unavailable)
            return "MIDI / NO HID";
        if (probe == Probe::Opened)
            return "MIDI / HID IDLE";
        return "MIDI / READOUTS";
    }
    bool sameMix(const DeckHost& decks) const noexcept;
    void disconnect(DeckHost& decks);
    void begin(DeckHost& decks, std::uint64_t attachment, bool ddjAudio);
    bool takePlatter(DeckHost& decks, midi::PortManager& ports, int slot, std::uint64_t attachment);
    std::span<const midi::TapMessage> takeInput(DeckHost& decks, midi::PortManager& ports, int slot,
                                                std::uint64_t droppedBefore);
    void receive(DeckHost& decks, const midi::TapMessage& m, const engine::midi_rt::SurfaceMotion* motion = nullptr);
    bool finish(DeckHost& decks, midi::PortManager& ports, int slot, std::int64_t now);
    void release(DeckHost& decks);
    std::string lastControl() const;
    std::string mixerText() const;

private:
    enum class Hand { Off, Scratch, Bend };
    struct Slider
    {
        // Each 14-bit control has its own high byte. Interleaved controls must not share it.
        int high = -1, previous = -1;
        std::int64_t timeNs = 0;
        int read(bool msb, int value, std::int64_t now) noexcept;
        bool crosses(int position, int target) noexcept;
    };
    struct Lane
    {
        std::uint64_t ticket = 0;
        std::bitset<128> down;
        Hand hand = Hand::Off;
        double frames = 0;
        std::int64_t lastTurn = 0, search = -1;
        Slider tempo, volume;
        std::bitset<256> pads; // normal and shifted notes have independent edges
        int mode = -1, page = 0;
        bool vinyl = true;
        bool line = false, synced = false;
        std::array<std::uint16_t, 128 + 128 + 5> last {}; // value + 1, zero means unsent
        std::int64_t nextDial = 0;
    };
    hal::DdjDisplay* display_ = nullptr;
    std::uint64_t displaySession_ = 0;
    std::array<DdjJog, base::kDecks> jogs_ {};
    void stopDisplay();
    void letGo(DeckHost& decks, Lane& lane);
    void holdMix(DeckHost& decks);
    void resetMixer() noexcept;
    void selectBank(int deck, int mode, int page);
    void padInput(DeckHost& decks, int channel, int note, bool down);
    void cancelPadFx();
    bool liveControl(const midi::TapMessage& m);
    void fxLamps(midi::PortManager& ports, int slot, std::int64_t now);
    struct Knob
    {
        Slider slider;
        bool picked = false;
        int target = 8192;
        void rearm() noexcept;
        bool accept(int position) noexcept;
        const char* hint() const noexcept;
    };
    enum class Readout { Beat, Color, Depth, Strip, MatchTarget, MatchEffect, MatchSource };
    struct Live
    {
        engine::mix::DjEffects::Controls controls;
        std::array<std::array<Knob, 5>, base::kDecks> knobs {};
        Knob depth {{}, true, 0}; // take the first report at startup, re-arm on input loss
        std::bitset<128> down; // Color keys and Beat buttons occupy distinct note ranges
        std::array<int, 8> lamps {};
        int padDeck = -1, padFx = -1, padNote = -1;
        std::int64_t guardLatchUntil = 0;
        int channel = -1, knob = -1;
        Readout readout = Readout::Beat;
        bool matchTarget = false, matchEffect = false;
        std::bitset<base::kDecks> matchSource;
    } live_;
    std::array<midi::TapMessage, midi::PortManager::kTapQueue> input_ {};
    std::array<Lane, base::kDecks> lanes_ {};
    Slider cross_, blend_;
    int pendingCross_ = -1, sentCross_ = -1;
    std::uint64_t crossPostedAt_ = 0;
    std::optional<std::uint32_t> crossDrainedAt_;
    int scene_ = -1;
    bool internal_ = false, ddjAudio_ = false;
    EngineHost* engine_;
    const std::string name_;
    std::uint64_t project_ = 0;
    std::string_view action_;
    int deck_ = 0;
    std::uint64_t count_ = 0;
    std::uint64_t attachment_ = 0, dropped_ = 0, writerDropped_ = 0;
};
} // namespace app
