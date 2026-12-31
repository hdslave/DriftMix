#include "app/Ddj1000.h"

#include "app/ControllerProfiles.h"
#include "app/DeckHost.h"
#include "app/EngineHost.h"
#include "base/os/Time.h"
#include "domain/SampleEdits.h"
#include "edit/Commands.h"
#include "engine/Engine.h"
#include "engine/mix/Xfader.h"
#include "engine/sources/DeckSource.h"
#include "model/Project.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace app
{
namespace
{
// DDJ-1000 MIDI Message List E1, pp. 2–8. Channel numbers here are zero-based.
// https://downloads.support.alphatheta.com/software_info/dj-controllers/DDJ-1000/DDJ-1000_MIDI_Message_List_E1.pdf
constexpr int kPlay = 11, kCue = 12, kTouch = controllers::kDdjTouch, kSync = 88, kQuantize = 53, kSlip = 64;
constexpr int kIn = 16, kOut = 17, kFour = 20, kReloop = 80, kSelect = 114, kPadsFirst = 7;
constexpr int kRim = 33, kVinyl = 34, kJog = 35, kTempoHigh = 0, kTempoLow = 32;
constexpr int kPfl = 84, kVolumeHigh = 19, kVolumeLow = 51;
constexpr int kMixer = 6, kBlend = 12, kCross = 31;
using Dj = engine::mix::DjEffects;
constexpr int kColor = 23, kBeat = 4, kDepth = 2, kOn = 71, kShorter = 74, kLonger = 75;
constexpr int kTarget = 16, kEffect = 32;
constexpr std::array kStripCc {4, 7, 11, 15};
constexpr std::array kStripNames {"TRIM", "HI", "MID", "LOW", "COLOR"};
constexpr std::array kColors {"OFF", "DUB ECHO", "PITCH", "NOISE", "FILTER"};
constexpr std::array kEffects {"LOW CUT", "ECHO", "MT DELAY", "SPIRAL", "REVERB", "TRANS", "JET",
                               "FLANGER", "PHASER", "PITCH", "SLIP ROLL", "ROLL", "SAW", "TRI"};
constexpr std::array kLengths {"1/16", "1/8", "1/4", "1/2", "1", "2", "4"};
constexpr int kMeter = 2, kDialCache = 256, kMeterCache = kDialCache + 4;
constexpr int kLatch = 70; // hardware can report an absolute Beat FX state in place of E1's button edge
constexpr std::array kModes {27, 30, 32, 34, 105, 107, 109, 111};
constexpr int kBeatJumpMode = 2, kBeatLoopMode = 6; // indices into kModes
constexpr std::array kJumps {1, 2, 4, 8, 16, 32, 64, 128}; // backwards/forwards pairs
constexpr std::array kLoops {1, 2, 4, 8, 16, 32, 64, 128, 3, 6, 12, 24, 48, 96, 256, 512}; // eighths
constexpr std::array kKeys {-7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 12};
constexpr std::array kPadFx {Dj::Beat::Echo, Dj::Beat::Trans, Dj::Beat::Roll, Dj::Beat::Reverb,
                             Dj::Beat::LowCut, Dj::Beat::SlipRoll, Dj::Beat::Flanger, Dj::Beat::Phaser};
constexpr int kUsbA = 85, kLine = 86, kUsbB = 87;
constexpr double kPitchRange = 10.0;
constexpr double kSecondsPerCount = 1.8 / 2000.0; // Initial jog sensitivity, to be calibrated on hardware.
constexpr std::int64_t kRimTimeout = 90'000'000;
} // namespace

int Ddj1000::Slider::read(bool msb, int value, std::int64_t now) noexcept
{
    if (msb)
    {
        high = value;
        timeNs = now;
        return -1;
    }
    const int first = std::exchange(high, -1);
    // A missing low byte must not turn an unrelated later report into a large jump.
    if (first < 0 || now < timeNs || now - timeNs > 50'000'000)
        return -1;
    return first * 128 + value;
}

bool Ddj1000::Slider::crosses(int position, int target) noexcept
{
    const int from = std::exchange(previous, position);
    return from >= 0 && position != target && target >= std::min(from, position) && target <= std::max(from, position);
}

void Ddj1000::Knob::rearm() noexcept
{
    // A repeated retry must never replace the target with a rejected knob report.
    if (picked && slider.previous >= 0)
        target = slider.previous;
    slider = {};
    picked = false;
}

bool Ddj1000::Knob::accept(int position) noexcept
{
    if (slider.crosses(position, target) || position == target)
        picked = true;
    return picked;
}

const char* Ddj1000::Knob::hint() const noexcept
{
    if (target == 8192)
        return "PICK UP CENTER";
    return slider.previous < target ? "TURN RIGHT" : "TURN LEFT";
}

void Ddj1000::resetMixer() noexcept
{
    if (engine_ && live_.controls.scene >= 0)
        engine_->engine().djEffects().publish({});
    live_ = {};
    cross_ = blend_ = {};
    pendingCross_ = sentCross_ = -1;
}

void Ddj1000::cancelPadFx()
{
    if (live_.padDeck < 0)
        return;
    live_.padDeck = live_.padFx = live_.padNote = -1;
    if (engine_)
        engine_->engine().djEffects().publish(live_.controls);
}

void Ddj1000::letGo(DeckHost& decks, Lane& lane)
{
    if (live_.padDeck >= 0 && &lane == &lanes_[static_cast<std::size_t>(live_.padDeck)])
        cancelPadFx();
    // The song may have moved to another track. Its opening ticket never belongs to a replacement.
    for (const auto& d : decks.decks_)
        if (d->ticket == lane.ticket && d->player)
        {
            if (lane.down[kCue] && decks.cueTrack_ != d->track)
                d->player->cue(false);
            if (lane.hand != Hand::Off && std::ranges::find(decks.hands_, d->track) == decks.hands_.end())
                d->player->grab(false);
        }
    const bool line = lane.line, vinyl = lane.vinyl;
    const int mode = lane.mode, page = lane.page;
    lane = {};
    lane.line = line;
    lane.vinyl = vinyl;
    lane.mode = mode;
    lane.page = page;
}

bool Ddj1000::sameMix(const DeckHost& decks) const noexcept
{
    if (project_ != decks.bus_.generation() || decks.scene_ < 0)
        return false;
    const auto& scene = decks.bus_.project().scenes[static_cast<std::size_t>(decks.scene_)];
    return internal_ == (scene.routing.assignMode == model::AssignMode::MasterPlus6);
}

void Ddj1000::stopDisplay()
{
    if (! display_ && ! displaySession_)
        return;
    if (display_)
        display_->disconnect();
    display_ = nullptr;
    displaySession_ = 0;
    jogs_ = {};
}

void Ddj1000::disconnect(DeckHost& decks)
{
    stopDisplay();
    if (! attachment_)
        return;
    holdMix(decks);
    for (auto& lane : lanes_)
        lane.mode = -1; // the controller may boot into another bank
    attachment_ = dropped_ = writerDropped_ = 0;
    // A reconnect can report switch positions immediately. Do not move a running
    // effect to another channel or flatten a strip before its selector matches.
    const auto& c = live_.controls;
    live_.matchTarget = live_.matchEffect = c.on;
    live_.guardLatchUntil = -1;
    for (std::size_t i = 0; i < c.strip.size(); ++i)
        live_.matchSource[i] = c.strip[i] != Dj::Strip {} || (c.on && c.target == static_cast<int>(i));
}

void Ddj1000::release(DeckHost& decks)
{
    stopDisplay();
    for (auto& lane : lanes_)
    {
        letGo(decks, lane);
        lane.line = false;
    }
    resetMixer();
    scene_ = -1;
    count_ = 0;
    action_ = {};
    attachment_ = dropped_ = writerDropped_ = 0;
}

void Ddj1000::begin(DeckHost& decks, std::uint64_t attachment, bool ddjAudio)
{
    if (attachment_ != attachment)
    {
        disconnect(decks); // rescan may have replaced the reader between frames
        attachment_ = attachment;
        if (live_.guardLatchUntil < 0)
            live_.guardLatchUntil = base::os::monotonicNs() + 500'000'000;
    }
    const auto& scene = decks.bus_.project().scenes[static_cast<std::size_t>(decks.scene_)];
    const bool internal = scene.routing.assignMode == model::AssignMode::MasterPlus6;
    const bool changedScene = scene_ != decks.scene_;
    const bool changedMixer = internal_ != internal;
    if (changedMixer)
        resetMixer();
    if (changedScene)
    {
        // Live strips follow the physical mixer. The project supplies the new
        // scene's own fader, EQ, crossfader and transport pickup positions.
        cross_ = {};
        pendingCross_ = sentCross_ = -1;
        if (live_.controls.scene >= 0)
            live_.controls.scene = decks.scene_;
    }
    if (sentCross_ >= 0 && engine_)
    {
        const auto& feed = engine_->shownFeed();
        // A panel or strip move can supersede our command in the same drain.
        // Its exact value may never appear. Wait for a whole mixer snapshot
        // after the queue drains, since clock-only updates also advance blocks.
        if ((feed.xfadeEngaged && std::lround(feed.xfadePos * 16383) == sentCross_) ||
            (crossDrainedAt_ && static_cast<std::int32_t>(feed.publishes - *crossDrainedAt_) > 0))
            sentCross_ = -1;
        else if (! crossDrainedAt_ && engine_->bridge().drainedBlock() > crossPostedAt_)
            crossDrainedAt_ = engine_->engine().uiPublishes();
    }
    internal_ = internal;
    project_ = decks.bus_.generation();
    scene_ = decks.scene_;
    // On DDJ USB playback the original controller can process the master in hardware.
    // https://github.com/mixxxdj/mixxx/wiki/Ddj-1000#pioneer-hardware-effects
    ddjAudio_ = ddjAudio;
    if (ddjAudio_ && live_.controls.target == Dj::kMaster)
        live_.controls.on = false;
    for (int i = 0; i < base::kDecks; ++i)
    {
        const auto index = static_cast<std::size_t>(i);
        auto& lane = lanes_[index];
        const auto& track = scene.tracks[index];
        const auto* deck = track.type == model::TrackType::Deck && ! track.deck.song.empty()
                               ? decks.find(i, track.deck.song) : nullptr;
        const auto ticket = deck && deck->player ? deck->ticket : 0;
        if (changedScene || lane.ticket != ticket)
        {
            letGo(decks, lane);
            lane.ticket = ticket;
        }
        if (changedMixer)
        {
            lane.volume = {};
            lane.last[kPfl] = lane.last[kMeterCache] = 0;
            lane.down[kPfl] = false;
        }
        if (lane.synced != track.deck.sync)
        {
            lane.synced = track.deck.sync;
            lane.tempo = {};
        }
        // The SP-16 screen and strip have priority while a finger is down.
        if (std::ranges::find(decks.hands_, i) != decks.hands_.end())
            lane.hand = Hand::Off;
    }
}

bool Ddj1000::takePlatter(DeckHost& decks, midi::PortManager& ports, int slot, std::uint64_t attachment)
{
    // The UI may have installed a new player, project or port after the last controller frame.
    midi::TapMessage m;
    if (attachment != attachment_ || scene_ != decks.scene_ || ! sameMix(decks) ||
        ! ports.peekTapped(slot, m) || m.size != 3 || (m.bytes[0] & 0xf0) != 0x90 ||
        m.bytes[1] != kTouch || m.bytes[2] == 0)
        return false;
    const int channel = m.bytes[0] & (base::kMidiChannels - 1);
    if (! base::deckIndex(channel) || std::ranges::find(decks.hands_, channel) != decks.hands_.end())
        return false;
    const auto index = static_cast<std::size_t>(channel);
    const auto& lane = lanes_[index];
    const auto& track = decks.bus_.project().scenes[static_cast<std::size_t>(scene_)].tracks[index];
    if (lane.line || ! lane.vinyl || lane.down[kTouch] || lane.hand != Hand::Off ||
        ! lane.ticket || track.type != model::TrackType::Deck)
        return false;
    const auto* deck = decks.find(channel, track.deck.song);
    if (! deck || ! deck->player || deck->ticket != lane.ticket)
        return false;

    // This thread is the sole consumer. Leave every other message for its ordered frame drain.
    const auto status = ports.surfaceStatus(slot);
    if (! status.connected || status.dropped != dropped_ || ! ports.takeTapped(slot, {&m, 1}))
        return false;
    receive(decks, m, &ports.motion(slot));
    return true;
}

std::span<const midi::TapMessage> Ddj1000::takeInput(DeckHost& decks, midi::PortManager& ports, int slot,
                                                   std::uint64_t droppedBefore)
{
    // One bounded batch. Validate it before learning, mapping or acting on any of its buttons.
    const auto n = ports.takeTapped(slot, input_);
    const auto after = ports.surfaceStatus(slot);
    if (! after.connected)
        return {}; // finish() releases the holds
    if (after.dropped == dropped_)
        return {input_.data(), n};

    // Only acknowledge drops predating this drain. If the reader overran again during it,
    // the next batch may also contain part of the damaged sequence.
    dropped_ = droppedBefore;
    holdMix(decks);
    return {};
}

void Ddj1000::holdMix(DeckHost& decks)
{
    count_ = 0;
    for (auto& lane : lanes_)
    {
        // Input loss releases gestures, but does not unload the song or its jog picture.
        const auto ticket = lane.ticket;
        letGo(decks, lane);
        lane.ticket = ticket;
    }
    // Forget partial pairs and edges, but keep the last good mix, especially muted strips.
    cross_ = blend_ = {};
    pendingCross_ = sentCross_ = -1;
    live_.depth.rearm();
    live_.readout = Readout::Beat;
    live_.down.reset();
    live_.lamps.fill(0);
    for (auto& strip : live_.knobs)
        for (auto& knob : strip)
            knob.rearm();
}

std::string Ddj1000::lastControl() const
{
    if (! count_ && dropped_)
        return "MIDI DROPS " + std::to_string(dropped_);
    if (! count_)
        return "Waiting for deck input";
    std::string text = "D";
    text += std::to_string(deck_) + " ";
    text += action_;
    text += " / ";
    text += std::to_string(count_);
    return text;
}

namespace
{
constexpr std::array kKnobs {&Dj::Strip::trim, &Dj::Strip::hi, &Dj::Strip::mid, &Dj::Strip::low, &Dj::Strip::color};
}

bool Ddj1000::liveControl(const midi::TapMessage& m)
{
    const auto [status, number, value] = m.bytes;
    const int channel = status & (base::kMidiChannels - 1), kind = status & 0xf0;
    auto& c = live_.controls;
    if (kind == 0xb0)
    {
        const int cc = number & 31;
        const bool coarse = number < 32;
        if (number >= 64)
            return false;
        if (channel == kBeat && cc == kDepth)
        {
            const int raw = live_.depth.slider.read(coarse, value, m.timeNs);
            if (raw >= 0)
            {
                live_.readout = Readout::Beat;
                if (live_.depth.accept(raw))
                {
                    c.depth = static_cast<float>(raw) / 16383.0f;
                    c.scene = scene_;
                }
                else
                    live_.readout = Readout::Depth;
            }
            return true;
        }
        const bool color = channel == kMixer && base::deckIndex(cc - kColor);
        const int deck = color ? cc - kColor : channel;
        if (! base::deckIndex(deck))
            return false;
        const auto found = std::ranges::find(kStripCc, cc);
        if (! color && found == kStripCc.end())
            return false;
        const auto t = static_cast<std::size_t>(deck);
        if (lanes_[t].line)
            return true;
        const auto k = color ? kStripCc.size() : static_cast<std::size_t>(found - kStripCc.begin());
        auto& knob = live_.knobs[t][k];
        const int raw = knob.slider.read(coarse, value, m.timeNs);
        if (raw >= 0)
        {
            live_.readout = Readout::Strip;
            live_.channel = deck;
            live_.knob = static_cast<int>(k);
            const int pos = std::abs(raw - 8192) <= 64 ? 8192 : raw;
            if (knob.accept(pos))
            {
                c.strip[t].*kKnobs[k] = static_cast<float>(pos - 8192) / (pos < 8192 ? 8192.0f : 8191.0f);
                c.scene = scene_;
            }
        }
        return true;
    }
    if (kind != 0x90 && kind != 0x80)
        return false;
    const bool down = kind == 0x90 && value != 0;
    const bool color = channel == kMixer && number < 4;
    if (! color && channel != kBeat)
        return false;
    // Switches report their new position. Ignore the release of the old detent, in either order.
    if (! color && number >= kTarget && number <= kTarget + 6)
    {
        if (! down)
            return true;
        if (live_.matchTarget && c.on)
        {
            live_.matchTarget = number - kTarget != c.target;
            live_.readout = live_.matchTarget ? Readout::MatchTarget : Readout::Beat;
            return true;
        }
        live_.matchTarget = false;
        c.target = number - kTarget;
        if (c.target > Dj::kMaster)
            c.target = -1; // MIC and SAMPLER have no DriftMix bus
        if (c.target < 0 || (ddjAudio_ && c.target == Dj::kMaster) ||
            (base::deckIndex(c.target) && lanes_[static_cast<std::size_t>(c.target)].line))
            c.on = false;
    }
    else if (! color && number >= kEffect && number < kEffect + static_cast<int>(kEffects.size()))
    {
        if (! down)
            return true;
        if (live_.matchEffect && c.on && number - kEffect != static_cast<int>(c.beat))
        {
            live_.readout = Readout::MatchEffect;
            return true;
        }
        live_.matchEffect = false;
        c.beat = static_cast<Dj::Beat>(number - kEffect);
    }
    else if (! color && number == kLatch)
    {
        // Some units latch locally. A repeated state is never a second toggle. Disregard
        // a conflicting initial switch dump after a port replacement and restore the lamp.
        if (kind != 0x90)
            return true;
        if (live_.guardLatchUntil > 0 && down != c.on && m.timeNs < live_.guardLatchUntil)
        {
            live_.lamps[5] = 0;
            return true;
        }
        live_.guardLatchUntil = 0;
        if (! down || (c.target == Dj::kMaster && ! ddjAudio_) ||
            (base::deckIndex(c.target) && ! lanes_[static_cast<std::size_t>(c.target)].line))
            c.on = down;
    }
    else
    {
        if (! color && number != kOn && number != kShorter && number != kLonger)
            return false;
        const bool press = down && ! live_.down[number];
        live_.down[number] = down;
        if (! press)
            return true;
        if (color)
        {
            const auto mode = static_cast<Dj::Color>(number + 1);
            c.color = mode == c.color ? Dj::Color::Off : mode;
        }
        else if (number == kOn)
        {
            live_.guardLatchUntil = 0;
            if (c.on || (c.target == Dj::kMaster && ! ddjAudio_) ||
                (base::deckIndex(c.target) && ! lanes_[static_cast<std::size_t>(c.target)].line))
                c.on = ! c.on;
        }
        else
            c.division = std::clamp(c.division + (number == kLonger ? 1 : -1), 0, Dj::kMaxDivision);
    }
    c.scene = scene_;
    if (c.on)
        cancelPadFx();
    if (! c.on)
        live_.matchTarget = live_.matchEffect = false;
    live_.readout = color ? Readout::Color : Readout::Beat;
    return true;
}

std::string Ddj1000::mixerText() const
{
    if (! internal_ || ! engine_)
        return "EXTERNAL";
    const auto& c = live_.controls;
    if (live_.padDeck >= 0)
        return "D" + std::to_string(live_.padDeck + 1) + " PAD FX " +
               kEffects[static_cast<std::size_t>(kPadFx[static_cast<std::size_t>(live_.padFx)])];
    if (live_.readout == Readout::MatchTarget)
        return c.target == Dj::kMaster ? "SELECT MASTER" : "SELECT CH " + std::to_string(c.target + 1);
    if (live_.readout == Readout::MatchEffect)
        return std::string("SELECT ") + kEffects[static_cast<std::size_t>(c.beat)];
    if (live_.readout == Readout::MatchSource)
        return "D" + std::to_string(live_.channel + 1) + " SELECT USB A";
    if (live_.readout == Readout::Depth)
        return std::string("DEPTH ") + live_.depth.hint();
    if (live_.readout == Readout::Color)
        return std::string("COLOR ") + kColors[static_cast<std::size_t>(c.color)];
    if (live_.readout == Readout::Strip)
    {
        const auto k = static_cast<std::size_t>(live_.knob), t = static_cast<std::size_t>(live_.channel);
        auto text = "D" + std::to_string(t + 1) + " " + kStripNames[k] + " ";
        if (! live_.knobs[t][k].picked)
            return text + live_.knobs[t][k].hint();
        const float v = c.strip[t].*kKnobs[k];
        if (k == kStripCc.size())
            return text + kColors[static_cast<std::size_t>(c.color)] + " " + std::to_string(std::lround(v * 100)) + "%";
        if (k == 0 && v == -1)
            return text + "MUTE";
        const auto db = std::lround(k == 0 ? 20 * std::log10(1 + v) : 15 * v);
        return text + (db > 0 ? "+" : "") + std::to_string(db) + " dB";
    }
    if (c.scene < 0)
        return "INTERNAL / FLAT";
    if (c.target < 0)
        return "MIC/SAMPLER OFF";
    if (ddjAudio_ && c.target == Dj::kMaster)
        return "MASTER FX / DDJ";
    if (base::deckIndex(c.target) && lanes_[static_cast<std::size_t>(c.target)].line)
        return "SELECT USB A";
    std::string text = c.target == Dj::kMaster ? "MASTER " : "D" + std::to_string(c.target + 1) + " ";
    return text + kEffects[static_cast<std::size_t>(c.beat)] + " " + kLengths[static_cast<std::size_t>(c.division)] +
           (c.on ? " ON " : " OFF ") + std::to_string(std::lround(c.depth * 100)) + "%";
}

void Ddj1000::fxLamps(midi::PortManager& ports, int slot, std::int64_t now)
{
    const auto& c = live_.controls;
    for (std::size_t i = 0; i < live_.lamps.size(); ++i)
    {
        const bool beat = i >= 4;
        if (beat && ddjAudio_ && c.target == Dj::kMaster)
        {
            live_.lamps[i] = 0;
            continue;
        }
        constexpr std::array notes {0, 1, 2, 3, kOn, kLatch, kShorter, kLonger};
        const bool on = notes[i] == kShorter ? c.division > 0 :
                        notes[i] == kLonger ? c.division < Dj::kMaxDivision :
                        beat ? c.on : i + 1 == static_cast<std::size_t>(c.color);
        const int value = on ? 127 : 0;
        auto& last = live_.lamps[i];
        if (last == value + 1)
            continue;
        const midi::TapMessage lamp {now, 3, {static_cast<std::uint8_t>(beat ? 0x94 : 0x96),
                                             static_cast<std::uint8_t>(notes[i]),
                                             static_cast<std::uint8_t>(value)}};
        if (ports.feedback(slot, {&lamp, 1}))
            last = value + 1;
    }
}

void Ddj1000::selectBank(int deck, int mode, int page)
{
    auto& lane = lanes_[static_cast<std::size_t>(deck)];
    if (lane.mode == mode && lane.page == page)
        return; // a delayed confirmation must not cancel a pad already down on this page
    if (live_.padDeck == deck)
        cancelPadFx();
    lane.pads.reset();
    lane.mode = mode;
    lane.page = page;
}

void Ddj1000::padInput(DeckHost& decks, int channel, int number, bool down)
{
    const int deck = (channel - kPadsFirst) / 2;
    const bool shifted = (channel - kPadsFirst) % 2 != 0;
    auto& lane = lanes_[static_cast<std::size_t>(deck)];
    // A pad can be the first report from a new bank. Late releases from
    // the previous page must never switch back or end the new effect.
    if (down)
        selectBank(deck, number / 16, (number / 8) % 2);
    const auto edge = static_cast<std::size_t>(number + (shifted ? 128 : 0));
    if (lane.pads[edge] == down)
        return;
    lane.pads[edge] = down;
    if (! down)
    {
        if (! shifted && live_.padDeck == deck && live_.padNote == number)
            cancelPadFx();
        return;
    }
    const int scene = decks.scene_;
    const auto pad = static_cast<std::size_t>(number % 16);
    auto* player = decks.playerAt(scene, deck);
    if (! player)
        return;
    const auto seen = [&](std::string_view label) {
        action_ = label;
        deck_ = deck + 1;
        ++count_;
    };
    if (shifted)
    {
        if (lane.mode == 0)
        {
            const auto& cues = decks.bus_.project().scenes[static_cast<std::size_t>(scene)]
                                   .tracks[static_cast<std::size_t>(deck)].deck.hotCues;
            if (std::ranges::any_of(cues, [number](const auto& cue) { return cue.pad == number; }))
            {
                decks.clearHotCue(scene, deck, number);
                seen("CLEAR CUE");
            }
        }
        return;
    }
    switch (lane.mode)
    {
        case 0:
            seen("HOT CUE");
            decks.hotCue(scene, deck, number);
            break;
        case 1: case 5:
            // Borrow the one Beat processor only while idle. Never replace a running effect.
            if (internal_ && engine_ && ! lane.line && ! live_.controls.on && live_.padDeck < 0)
            {
                live_.controls.scene = scene;
                live_.padDeck = deck;
                live_.padNote = number;
                live_.padFx = (lane.mode == 1 ? 0 : 4) + static_cast<int>(pad / 4);
                seen("PAD FX");
            }
            break;
        case kBeatJumpMode:
        {
            const auto state = decks.status(scene, deck);
            if (state.grid.known() && ! state.held)
            {
                const auto delta = std::llround(kJumps[pad / 2] * state.grid.beat);
                player->seek(state.position + (pad % 2 ? delta : -delta));
                seen("JUMP");
            }
            break;
        }
        case 4: case 7:
            player->setKey(kKeys[pad]);
            if (lane.mode == 4)
            {
                player->seek(player->state().cue);
                player->setPlaying(true);
            }
            seen(lane.mode == 4 ? "KEYBOARD" : "KEY SHIFT");
            break;
        case kBeatLoopMode:
            player->loop(base::LoopAction::Auto, kLoops[pad]);
            seen("BEAT LOOP");
            break;
        default: break; // No sampler bank on the four deck output.
    }
}

void Ddj1000::receive(DeckHost& decks, const midi::TapMessage& m, const engine::midi_rt::SurfaceMotion* motion)
{
    if (m.size != 3 || m.bytes[1] >= 128 || m.bytes[2] >= 128)
        return;
    const auto [status, number, value] = m.bytes;
    const int kind = status & 0xf0, channel = status & (base::kMidiChannels - 1);
    const bool note = kind == 0x90 || kind == 0x80;
    const bool down = kind == 0x90 && value != 0;
    const int scene = decks.scene_;
    // Show actual deck traffic even with no song loaded. Mixer messages also arrive in LINE mode
    // on some units, so a raw MIDI activity lamp alone would be ambiguous.
    const auto seen = [&](int track, std::string_view action) {
        deck_ = track + 1;
        action_ = action;
        ++count_;
    };
    if (internal_ && engine_ && liveControl(m))
        return;
    if (channel == kMixer && kind == 0xb0 && internal_ && engine_)
    {
        if (number == kBlend || number == kBlend + 32)
        {
            auto cue = engine_->engine().cueSelection();
            if (cue.blend == base::CueSelection::kSplit)
            {
                blend_ = {}; // split mono is a separate mode with no physical knob position
                return;
            }
            const int raw = blend_.read(number == kBlend, value, m.timeNs);
            if (raw >= 0 && blend_.crosses((raw * 100 + 8191) / 16383, cue.blend))
            {
                cue.blend = static_cast<std::uint8_t>(blend_.previous);
                engine_->engine().setCueSelection(cue);
            }
        }
        else if (number == kCross || number == kCross + 32)
        {
            const int raw = cross_.read(number == kCross, value, m.timeNs);
            const auto& feed = engine_->shownFeed();
            const int current = feed.xfadeEngaged ? static_cast<int>(std::lround(feed.xfadePos * 16383)) : 8192;
            // The feed can be several audio blocks behind a fast physical blend.
            const int target = pendingCross_ >= 0 ? pendingCross_ : sentCross_ >= 0 ? sentCross_ : current;
            if (raw >= 0 && cross_.crosses(raw, target))
                pendingCross_ = raw; // send at most one engine command per UI frame
        }
        return;
    }
    if (channel >= kPadsFirst && channel < kPadsFirst + 2 * base::kDecks)
    {
        if (note)
            padInput(decks, channel, number, down);
        return;
    }
    if (! base::deckIndex(channel))
        return;
    const auto index = static_cast<std::size_t>(channel);
    auto& lane = lanes_[index];
    if (down && ! lane.down[number])
    {
        const auto mode = std::ranges::find(kModes, number);
        if (mode != kModes.end() || (number >= 36 && number <= 51))
        {
            selectBank(channel, mode != kModes.end() ? static_cast<int>(mode - kModes.begin()) : (number - 36) % 8,
                       mode == kModes.end() && number >= 44 ? 1 : 0);
        }
        switch (number)
        {
            case kPlay: seen(channel, "PLAY"); break;
            case kCue: seen(channel, "CUE"); break;
            case kTouch: seen(channel, "TOUCH"); break;
            case kIn: case kOut: case kFour: case kReloop: seen(channel, "LOOP"); break;
            case kSync: seen(channel, "SYNC"); break;
            case kSlip: seen(channel, "SLIP"); break;
            case kQuantize: seen(channel, "QUANTIZE"); break;
            default: break;
        }
    }
    if (kind == 0xb0 && (number == kRim || number == kJog || number == kVinyl))
        seen(channel, "JOG");
    if (down && (number == kUsbA || number == kLine || number == kUsbB))
    {
        // A selector can take its deck off this USB connection before a release is sent.
        letGo(decks, lane);
        begin(decks, attachment_, ddjAudio_);
        lane.line = number != kUsbA; // single cable on USB A, leave LINE and USB B alone
        if (lane.line && live_.matchSource[index])
        {
            live_.channel = channel;
            live_.readout = Readout::MatchSource;
            return;
        }
        live_.matchSource[index] = false;
        if (live_.channel == channel && live_.readout == Readout::MatchSource)
            live_.readout = Readout::Beat;
        if (lane.line)
        {
            // Ignore movement on another source. Keep even a fully muted
            // strip in the live mix and require each knob to cross it again.
            for (auto& knob : live_.knobs[index])
                knob.rearm();
            if (live_.controls.target == channel)
                live_.controls.on = false;
            if (live_.channel == channel)
                live_.readout = Readout::Beat;
        }
        return;
    }
    if (down && number == kSelect)
    {
        // A layer change can swallow releases. Neither layer on that side keeps a hand.
        letGo(decks, lanes_[index]);
        letGo(decks, lanes_[index ^ 2u]);
        begin(decks, attachment_, ddjAudio_);
        return;
    }
    // Mixer buttons have the same MIDI channels as the four decks. Only the internal mix
    // follows them. EXTERNAL leaves each line input under the DDJ hardware mixer.
    if (note && number == kPfl)
    {
        if (engine_ && internal_ && ! lane.line && down && ! lane.down[kPfl])
        {
            auto cue = engine_->engine().cueSelection();
            cue.pads ^= static_cast<std::uint16_t>(1u << channel);
            engine_->engine().setCueSelection(cue);
        }
        lane.down[kPfl] = down;
        return;
    }
    if (kind == 0xb0 && internal_ && ! lane.line && (number == kVolumeHigh || number == kVolumeLow))
    {
        const int raw = lane.volume.read(number == kVolumeHigh, value, m.timeNs);
        if (raw < 0)
            return;
        const int position = (raw + 64) / 129;
        const int target = decks.bus_.project().scenes[static_cast<std::size_t>(scene)].tracks[index].volume;
        if (lane.volume.crosses(position, target))
        {
            const auto scope = base::Scope::ofTrack(base::SceneIndex {scene}, base::TrackIndex {channel});
            decks.bus_.execute(std::make_unique<edit::SetParam>(params::ParamId::TrackVolume, scope, position));
        }
        return;
    }
    auto* player = decks.playerAt(scene, channel);
    if (! player)
    {
        if (note)
            lane.down[number] = down;
        return;
    }
    const auto& track = decks.bus_.project().scenes[static_cast<std::size_t>(scene)].tracks[index].deck;
    const auto panelHeld = [&] { return std::ranges::find(decks.hands_, channel) != decks.hands_.end(); };
    const auto wheel = [&] {
        return engine::midi_rt::SurfaceMotion::Cursor {
            motion, m.serial, static_cast<std::uint16_t>(((0xb0 | channel) << 8) | kVinyl),
            static_cast<std::uint16_t>(((0x80 | channel) << 8) | kTouch), kSecondsPerCount * player->sampleRate()};
    };
    const auto grab = [&](Hand hand) {
        if (lane.hand == hand)
            return;
        using Grip = engine::sources::DeckSource::Grip;
        if (lane.hand != Hand::Off)
        {
            const bool lift = lane.hand == Hand::Scratch && note && number == kTouch && ! down;
            player->grab(false, lift ? Grip::Platter : Grip::Panel);
        }
        lane.hand = hand;
        lane.frames = 0;
        if (hand != Hand::Off)
        {
            player->setNudge(hand == Hand::Bend);
            player->grab(true, hand == Hand::Scratch ? Grip::Platter : Grip::Panel);
            if (hand == Hand::Scratch && motion && note)
                player->drag(0, m.timeNs, wheel()); // the accepted touch anchors the first turn
            player->setNudge(track.nudge);
        }
    };
    if (note)
    {
        if (lane.down[number] == down)
            return;
        lane.down[number] = down;
        if (number == kCue && decks.cueTrack_ != channel)
            player->cue(down);
        if (number == kTouch && lane.vinyl && ! panelHeld())
            grab(down ? Hand::Scratch : Hand::Off);
        if (! down)
            return;
        using enum base::LoopAction;
        switch (number)
        {
            case kPlay: player->togglePlay(); break;
            case 71: player->seek(track.cue); player->setPlaying(true); break;
            case 72: player->seek(0); break;
            case 76: player->loop(Half); break;
            case 77: player->loop(Double); break;
            case 100: player->setKey(0); seen(channel, "KEY RESET"); break;
            case 23:
                grab(Hand::Off);
                lane.vinyl = ! lane.vinyl;
                seen(channel, lane.vinyl ? "VINYL" : "BEND");
                break;
            case 94: case 95: case 112: case 113:
            {
                const int seconds = number >= 112 ? 10 : 1;
                const auto delta = std::llround(player->sampleRate() * seconds);
                player->seek(player->state().position + (number % 2 ? delta : -delta));
                seen(channel, "SEARCH");
                break;
            }
            case 81: case 83:
            {
                const auto here = player->state().position;
                const bool forward = number == 83;
                std::int64_t point = -1;
                for (const auto& cue : track.hotCues)
                    if (forward ? (cue.frame > here && (point < 0 || cue.frame < point))
                                : (cue.frame < here && cue.frame > point))
                        point = cue.frame;
                if (point >= 0)
                    player->seek(point);
                break;
            }
            case kIn: player->loop(In); break;
            case kOut: player->loop(Out); break;
            case kFour: player->loop(player->state().loop.active ? Reloop : Auto, 32); break;
            case kReloop: player->loop(Reloop); break;
            case kSlip: player->loop(Slip); break;
            case kSync:
                lane.tempo = {};
                decks.setSync(scene, channel, ! track.sync);
                break;
            case kQuantize:
            {
                auto next = track;
                next.quantize = ! track.quantize;
                domain::setDeck(decks.bus_, scene, channel, std::move(next), "QUANTIZE");
                break;
            }
            default: break;
        }
        return;
    }
    if (kind != 0xb0)
        return;
    if (number == kTempoHigh || number == kTempoLow)
    {
        const int raw = lane.tempo.read(number == kTempoHigh, value, m.timeNs);
        if (raw < 0)
            return;
        seen(channel, "TEMPO");
        if (track.sync || std::abs(track.tempo) > kPitchRange)
        {
            lane.tempo = {};
            return;
        }
        const int target = 8192 + static_cast<int>(std::lround(track.tempo * (track.tempo > 0 ? 8191 : 8192) /
                                                               kPitchRange));
        const int position = std::abs(raw - 8192) <= 8 ? 8192 : raw;
        if (lane.tempo.crosses(position, target))
        {
            auto next = track;
            next.tempo = kPitchRange * (position - 8192) / (position > 8192 ? 8191.0 : 8192.0);
            domain::setDeck(decks.bus_, scene, channel, std::move(next), "TEMPO", 1);
        }
    }
    else if ((number == 31 || number == 38 || number == 41) && value != 64 && ! panelHeld())
    {
        // Fast search. Accumulate multiple turns in this UI tick before the audio snapshot catches up.
        const auto from = lane.search >= 0 ? lane.search : player->state().position;
        const auto delta = std::llround((value - 64) * 0.05 * player->sampleRate());
        lane.search = std::clamp<std::int64_t>(from + delta, 0, player->frames());
        seen(channel, "SEARCH");
    }
    else if ((number == kVinyl || number == kJog || number == kRim) && value != 64 && ! panelHeld())
    {
        grab(lane.vinyl && lane.down[kTouch] && number == kVinyl ? Hand::Scratch : Hand::Bend);
        lane.frames += (value - 64) * kSecondsPerCount * player->sampleRate();
        lane.lastTurn = m.timeNs;
        if (lane.hand == Hand::Scratch && motion)
            player->drag(lane.frames, m.timeNs, wheel());
        else
            player->drag(lane.frames, m.timeNs);
    }
}

bool Ddj1000::finish(DeckHost& decks, midi::PortManager& ports, int slot, std::int64_t now)
{
    const auto stats = ports.surfaceStatus(slot);
    if (! stats.connected)
    {
        disconnect(decks);
        return false;
    }
    const auto session = display_ ? display_->session() : 0;
    if (session != displaySession_)
    {
        displaySession_ = session;
        jogs_ = {};
        for (auto& lane : lanes_)
        {
            lane.last.fill(0);
            lane.nextDial = 0;
        }
    }
    if (pendingCross_ >= 0 && engine_)
    {
        const float position = static_cast<float>(pendingCross_) / 16383.0f;
        if (engine_->bridge().control(engine::bridge::ControlId::Xfade, position, false,
                                      static_cast<int>(engine::mix::XfField::Pos)))
        {
            sentCross_ = pendingCross_;
            crossPostedAt_ = engine_->bridge().engineBlock();
            crossDrainedAt_.reset();
        }
        else
        {
            sentCross_ = -1;
            cross_ = {};
        }
        pendingCross_ = -1;
    }
    const auto& scene = decks.bus_.project().scenes[static_cast<std::size_t>(decks.scene_)];
    const auto cueMask = engine_ ? engine_->engine().cueSelection().pads : 0;
    const auto missed = stats.missed;
    if (internal_ && engine_)
    {
        if (live_.controls.scene >= 0)
        {
            auto controls = live_.controls;
            if (live_.padDeck >= 0)
            {
                controls.target = live_.padDeck;
                controls.beat = kPadFx[static_cast<std::size_t>(live_.padFx)];
                controls.division = 2 + live_.padNote % 4;
                controls.depth = 0.45f;
                controls.on = true;
            }
            engine_->engine().djEffects().publish(controls);
        }
        if (missed != writerDropped_)
            live_.lamps.fill(0);
        if (stats.feedback)
            fxLamps(ports, slot, now);
    }
    for (int i = 0; i < base::kDecks; ++i)
    {
        const auto index = static_cast<std::size_t>(i);
        auto& lane = lanes_[index];
        auto* player = decks.playerAt(decks.scene_, i);
        if (player && lane.search >= 0)
            player->seek(std::exchange(lane.search, -1));
        if (player && lane.hand == Hand::Bend && now - lane.lastTurn >= kRimTimeout)
        {
            player->grab(false);
            lane.hand = Hand::Off;
        }
        // The jog display has its own transport. Input-only MIDI still supports
        // the display, gestures and mixer, without queuing any lamp updates.
        if (! stats.feedback && ! session)
            continue;
        const auto& track = scene.tracks[index].deck;
        const auto state = player ? player->state() : engine::sources::DeckSource::State {};
        const bool needsGrid = lane.mode == kBeatJumpMode || lane.mode == kBeatLoopMode;
        const auto status = session || (player && (needsGrid || now >= lane.nextDial))
                                ? decks.status(decks.scene_, i) : DeckStatus {};
        if (session)
        {
            // Follow the engine's gates even through a quiet passage. An external
            // mix has no software trim or information about the hardware faders.
            bool audible = player && state.playing && ! lane.line;
            if (internal_ && engine_)
            {
                const auto& feed = engine_->shownFeed();
                audible &= (feed.audibleMask & (1u << i)) && feed.trackLive.volume[index] > 0 &&
                           feed.xfadeGain[index] > 0 && live_.controls.strip[index].trim > -1;
            }
            else
                audible &= scene.tracks[index].volume > 0;
            display_->publish(session, i, jogs_[index].update(i, lane.ticket, status, track, audible));
        }
        if (! stats.feedback)
            continue;
        if (missed != writerDropped_)
            lane.last.fill(0);
        const auto message = [now](int command, int number, int value) {
            return midi::TapMessage {now, 3, {static_cast<std::uint8_t>(command), static_cast<std::uint8_t>(number),
                                             static_cast<std::uint8_t>(value)}};
        };
        const auto send = [&](int key, int value, std::initializer_list<midi::TapMessage> data) {
            auto& last = lane.last[static_cast<std::size_t>(key)];
            if (last != value + 1 && ports.feedback(slot, {data.begin(), data.size()}))
                last = static_cast<std::uint16_t>(value + 1);
        };
        const auto note = [&](int number, int value) {
            send(number, value, {message(0x90 + i, number, value)});
        };
        note(kPlay, state.playing && ! state.cueing ? 127 : 0);
        note(kCue, player && (state.cueing || (! state.playing && state.position == track.cue)) ? 127 : 0);
        note(kSync, player && track.sync ? 127 : 0);
        note(kQuantize, player && track.quantize ? 127 : 0);
        note(kIn, state.loop.pending() || state.loop.active ? 127 : 0);
        note(kOut, state.loop.active ? 127 : 0);
        note(kFour, state.loop.active ? 127 : 0);
        note(kReloop, ! state.loop.active && state.loop.out > state.loop.in ? 127 : 0);
        note(23, player && lane.vinyl ? 127 : 0);
        note(26, 0); // no independent master-tempo lock
        note(101, 0); // no automatic key matching
        note(kSlip, state.loop.slip ? 127 : 0);
        if (internal_ && ! lane.line && engine_)
            note(kPfl, (cueMask & (1u << i)) ? 127 : 0);
        std::bitset<base::kPads> marked;
        if (player)
            for (const auto& cue : track.hotCues)
                if (cue.pad >= 0 && cue.pad < base::kPads)
                    marked[static_cast<std::size_t>(cue.pad)] = true;
        for (int pad = 0; pad < base::kPads; ++pad)
        {
            const int colour = marked[static_cast<std::size_t>(pad)] ? 1 : 0;
            send(128 + pad, colour, {message(0x90 + kPadsFirst + 2 * i, pad, colour)});
        }

        if (lane.mode >= 0)
        {
            // The unit chooses the active page. Echo its selection, then colour just its visible pads.
            for (std::size_t mode = 0; mode < kModes.size(); ++mode)
                note(kModes[mode], static_cast<int>(mode) == lane.mode ? 127 : 0);
            note(36 + lane.mode, lane.page == 0 ? 127 : 0);
            note(44 + lane.mode, lane.page == 1 ? 127 : 0);
            if (lane.mode != 0)
            {
                const auto& grid = status.grid;
                for (int p = 0; p < 8; ++p)
                {
                    const auto pad = static_cast<std::size_t>(lane.page * 8 + p);
                    const int number = lane.mode * 16 + static_cast<int>(pad);
                    int colour = 0;
                    if (player)
                    {
                        switch (lane.mode)
                        {
                            case 1: case 5:
                                if (internal_ && ! lane.line && ! live_.controls.on)
                                    colour = live_.padDeck == i && live_.padNote == number ? 127 : 5;
                                break;
                            case kBeatJumpMode: colour = grid.known() ? (p % 2 == 0 ? 1 : 22) : 0; break;
                            case 4: case 7: colour = state.key == kKeys[pad] ? 127 : 22; break;
                            case kBeatLoopMode:
                                if (grid.known())
                                    colour = state.loop.active && std::abs(static_cast<double>(state.loop.out -
                                                 state.loop.in) / grid.beat - kLoops[pad] / 8.0) < 0.01 ? 127 : 5;
                                break;
                            default: break;
                        }
                    }
                    send(128 + number, colour, {message(0x90 + kPadsFirst + 2 * i, number, colour)});
                }
            }
        }
        // E1 pp. 3 and 8. The meters and the fixed fields on the LCD share a 20 Hz budget.
        if (! session)
        {
            note(93, player ? 0 : 127); // hide information when unloaded
            note(91, player ? 1 : 0); // white ring, independent of sync
            note(89, 0); // DriftMix clock leads, no master deck
            note(90, player && track.sync ? 127 : 0);
            note(73, 0); // no analysed musical key in the deck source
            note(74, 13 + std::clamp(state.key, -12, 12));
        }
        if (now < lane.nextDial)
            continue;
        lane.nextDial = now + 50'000'000;
        if (internal_ && ! lane.line && engine_)
        {
            // Mirror DriftMix's post-fader feed without consuming or clearing a second peak snapshot.
            const auto& peak = engine_->shownFeed().peak[index];
            const float level = std::max(peak[0], peak[1]);
            const int meter = level > 0.0f ? static_cast<int>(std::lround(
                std::clamp(1.0f + std::log10(level) / 2.4f, 0.0f, 1.0f) * 127.0f)) : 0;
            send(kMeterCache, meter, {message(0xb0 + i, kMeter, meter)});
        }
        if (! player || session)
            continue;
        const auto pair = [&](int cc, int value) {
            send(kDialCache + cc - 20, value,
                 {message(0xb0 + i, cc, value >> 7), message(0xb0 + i, cc + 32, value & 127)});
        };
        const auto degrees = [&](std::int64_t frame) {
            return static_cast<int>(std::fmod(status.seconds(frame) * 200.0, 360.0)); // 33⅓ rpm
        };
        const int seconds = std::clamp(static_cast<int>(status.seconds(state.position)), 0, 5999);
        const double bpm = status.grid.known() ? 60.0 * status.sampleRate * state.speed / status.grid.beat : 0;
        note(68, 0); // elapsed
        note(66, seconds / 60);
        note(67, seconds % 60);
        pair(20, degrees(state.position));
        pair(21, static_cast<int>(std::round(std::clamp(bpm * 10.0, 0.0, 9999.0))));
        // E1 encodes -100..+100% in 0..9999. Centre and quantisation need a physical check.
        pair(22, static_cast<int>(std::round(std::clamp(state.speed * 5000.0, 0.0, 9999.0))));
        pair(23, track.cue >= 0 ? degrees(track.cue) : 16383);
    }
    writerDropped_ = missed;
    return true;
}
} // namespace app
