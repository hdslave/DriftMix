#include "unit/midi/MidiRig.h"
#include "params/Params.h"
#include <catch_amalgamated.hpp>

TEST_CASE("DriftMix steps key the Ducker and only armed decks transmit MIDI", "[driftmix]")
{
    using engine::notes::NoteSource;
    miditest::Rig r;
    for (int t = 0; t < base::kDecks; ++t)
    {
        r.setType(t, model::TrackType::Deck);
        r.press(t, 8 + t, 90, NoteSource::Sequencer);
    }
    r.press(4, 14, 90, NoteSource::Sequencer);
    r.blocks(1);
    CHECK(r.e->router().duckMask() == base::kDeckMask);
    CHECK(r.e->router().duckFrame(2) == 10);
    CHECK(r.sent(0x90).empty());
    using params::ParamId;
    REQUIRE(r.midi().setTrackParam(0, 2, ParamId::MidiStepOut, 1));
    REQUIRE(r.midi().setTrackParam(0, 2, ParamId::MidiNote, 54));
    r.midi().setOutChannel(2, 10);
    r.press(2, 3, 100, NoteSource::Pad);
    r.press(2, 4, 100, NoteSource::Midi);
    r.blocks(1);
    CHECK(r.sent(0x90).empty());
    const auto start = r.frame();
    r.press(2, 11, 100, NoteSource::Sequencer);
    r.press(3, 13, 100, NoteSource::Sequencer);
    r.blocks(1);
    const auto hits = r.sent(0x90);
    REQUIRE(hits.size() == 1);
    CHECK(hits.front().frame == start + 11);
    CHECK(hits.front().bytes[0] == 0x99);
    CHECK(hits.front().bytes[1] == 54);
    REQUIRE(r.midi().setTrackParam(0, 2, ParamId::MidiStepOut, 0));
    r.blocks(2);
    CHECK_FALSE(r.sent(0x80).empty());
}
