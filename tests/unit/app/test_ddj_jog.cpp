#include "app/DdjJog.h"
#include "app/ControllerProfiles.h"
#include "app/DeckHost.h"
#include "dsp/SongPeaks.h"
#include "model/Track.h"

#include <catch_amalgamated.hpp>

#include <algorithm>

namespace
{
std::vector<std::uint8_t> unpackDisplay(const hal::DdjTransfer& packets, int address, int type)
{
    std::vector<std::uint8_t> result;
    unsigned sequence = 0;
    for (const auto& packet : *packets)
    {
        ++sequence;
        REQUIRE(packet[0] == address);
        REQUIRE(packet[1] == type);
        REQUIRE(packet[2] + 256u * packet[3] == sequence);
        REQUIRE(packet[4] + 256u * packet[5] == packets->size());
        result.insert(result.end(), packet.begin() + 6, packet.end());
    }
    return result;
}
} // namespace

TEST_CASE("DDJ jog reports preserve full grid, waveform endpoints, loop, key, sync and cue changes", "[driftmix][ddj-wheel]")
{
    dsp::SongPeaks peaks(756, 1);
    app::DeckStatus s;
    s.load = app::DeckStatus::Load::Ready;
    s.sampleRate = 44100;
    s.frames = 44100 * 153;
    s.grid = {22050, 22050};
    s.position = 44100 * 61 + 22050;
    s.loop = {44100, 88200, -1, true, true};
    s.key = -4;
    s.speed = 0.95;
    s.peaks = &peaks;
    model::DeckTrack track;
    track.sync = true;
    track.cue = 88200;
    track.hotCues = {{15, 88200}, {-1, 0}, {16, 0}};
    app::DdjJog jog;
    const auto before = jog.update(3, 9, s, track, true);
    REQUIRE(before.wave->size() == 1);
    REQUIRE(before.wave->front()[6] == 0);
    peaks.set(0, {255, 0, 0});
    for (int i = 1; i < 755; ++i)
        peaks.set(i, {});
    REQUIRE(jog.update(3, 9, s, track, true).wave == before.wave);
    peaks.set(755, {0, 0, 127});
    const auto screen = jog.update(3, 9, s, track, true);
    const auto& live = screen.live;
    CHECK(live[0] == 0x40);
    CHECK(live[1] == 0x21);
    CHECK(live[2] == 0x1b);
    CHECK(live[3] == 0x0a);
    CHECK(live[5] == 0x11);
    CHECK(live[9] == 0xb4);
    CHECK(live[10] == 0x0d);
    CHECK(live[11] == 1);
    CHECK(live[12] == 1);
    CHECK(live[13] + 256 * live[14] == 500);
    CHECK(live[21] == 114);
    CHECK(live[38] == 114);
    CHECK(live[23] + 256 * live[24] == 65536 - 500);
    CHECK(live[25] + 256 * live[26] == 1000);
    CHECK(live[28] + 256 * live[29] == 2000);
    CHECK(live[31] + 256 * live[32] == 2000);
    CHECK(live[61] == 9);

    const auto grid = unpackDisplay(screen.grid, 0x40, 0x2f);
    REQUIRE(grid.size() == 22 * 58);
    CHECK(grid[0] + 256 * grid[1] == 306);
    CHECK(grid[2] == 4);
    CHECK(grid[6] == 1);
    CHECK(grid[58] == 2);
    CHECK(grid[59] + 256 * grid[60] == 7000);
    const auto cues = unpackDisplay(screen.cues, 0x40, 0x30);
    REQUIRE(cues.size() == 2 * 58);
    CHECK(cues[0] == 2);
    CHECK(cues[1] == 33);
    CHECK(cues[94] == 1);
    CHECK(cues[97] == 2);
    const auto wave = unpackDisplay(screen.wave, 0x40, 0x2c);
    REQUIRE(wave.size() == 73 * 58);
    CHECK(wave[0] == 0x80);
    CHECK(wave[5] == 40);
    CHECK(wave[5 + 599 * 7] == 20);
    CHECK(wave[1] != wave[1 + 599 * 7]);
    CHECK(std::all_of(wave.begin() + 8, wave.begin() + 1 + 599 * 7, [](auto x) { return ! x; }));
    CHECK(std::all_of(wave.begin() + 4201, wave.end(), [](auto x) { return ! x; }));

    s.playing = true;
    s.position = 0;
    track.hotCues.clear();
    const auto moved = jog.update(3, 9, s, track, false);
    CHECK(moved.live[2] == 0x19);
    CHECK(moved.live[3] == 8);
    CHECK(moved.live[11] == 0);
    CHECK(moved.wave == screen.wave);
    CHECK(moved.grid == screen.grid);
    CHECK(moved.cues != screen.cues);
    CHECK((*moved.cues)[1][6 + 94 - 58] == 0);
    CHECK(jog.update(3, 10, s, track, true).wave != moved.wave);
    s.grid = {};
    CHECK(jog.update(3, 10, s, track, true).wave->size() == 1);
    s.grid = {1, 0};
    CHECK(jog.update(3, 10, s, track, true).grid->size() == 1);
    const auto empty = jog.update(3, 0, {}, {}, false);
    CHECK(empty.live[9] == 0x10);
    for (const auto& transfer : {empty.grid, empty.cues, empty.wave})
    {
        REQUIRE(transfer->size() == 1);
        CHECK(transfer->front()[6] == 0);
    }
}

TEST_CASE("DDJ browser turns and buttons on all layers leave deck and pad channels alone", "[driftmix][ddj-wheel]")
{
    using namespace app::controllers;
    Mapper mapper;
    mapper.setProfile(findProfile(kDdj));
    std::vector<hal::ControlEvent> events;
    const auto send = [&](std::uint8_t status, std::uint8_t number, std::uint8_t value) {
        return mapper.map({123, 3, {status, number, value}}, 7, events);
    };
    REQUIRE(send(0xb6, 64, 3));
    REQUIRE(send(0xb6, 100, 126));
    REQUIRE(events.size() == 2);
    CHECK(events[0].control == hal::Control::Selector);
    CHECK(events[0].value == 3);
    CHECK(events[1].value == -2);
    for (std::uint8_t note = 70; note <= 73; ++note)
    {
        events.clear();
        REQUIRE_FALSE(send(0x90, note, 127));
        REQUIRE_FALSE(send(0x97, note, 127));
        REQUIRE(send(0x96, note, 127));
        REQUIRE(send(0x96, note, 127));
        REQUIRE(send(0x86, note, 0));
        REQUIRE(events.size() == 2);
        CHECK(events.front().control == hal::Control::SelectorPush);
        CHECK(events.back().kind == hal::ControlEvent::Kind::Release);
    }
    REQUIRE(send(0x96, 101, 127));
    CHECK(events.back().control == hal::Control::Back);
    REQUIRE(send(0x96, 122, 127));
    CHECK(events.back().control == hal::Control::ExtBrowse);
}
