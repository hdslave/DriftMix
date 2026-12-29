#include "unit/midi/MidiRig.h"
#include "engine/bridge/ParamApply.h"
#include "engine/scene/SceneImage.h"
#include "model/Project.h"
#include "params/MidiFx.h"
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

TEST_CASE("DriftMix maps MIDI and AS-1 to decks and keeps step output opt-in", "[driftmix][midifx]")
{
    using engine::notes::NoteSource;
    using model::TrackType;
    using params::ParamId;
    const auto type = GENERATE(TrackType::Midi, TrackType::As1);
    CAPTURE(type);
    miditest::Rig r;
    auto project = model::newProject();
    auto& track = project->scenes[0].tracks[0];
    track.type = type;
    track.midi.notes[0] = 54;
    track.midiFx[0].type = static_cast<int>(params::midifx::Type::Pitch);
    track.midiFx[0].values[params::midifx::pitch::Transpose] = 12;
    r.e->installScene(*engine::scene::buildSceneImage(*project, 0, r.e->fx()));
    auto& router = r.e->router();
    REQUIRE(router.settings(0, 0).type == TrackType::Deck);
    CHECK((router.midiFxTracks(0).notes & 1u) == 0);
    r.press(0, 0, 100, NoteSource::Sequencer);
    r.blocks(1);
    CHECK(r.sent(0x90).empty());

    const auto scope = base::Scope::ofTrack(base::SceneIndex{0}, base::TrackIndex{0});
    REQUIRE(engine::bridge::applyParam(*r.e, ParamId::TrackType, scope, static_cast<float>(TrackType::Plugin)));
    REQUIRE(router.settings(0, 0).type == TrackType::Plugin);
    CHECK((router.midiFxTracks(0).plugins & 1u) != 0);
    REQUIRE(engine::bridge::applyParam(*r.e, ParamId::TrackType, scope, static_cast<float>(type)));
    REQUIRE(router.settings(0, 0).type == TrackType::Deck);
    CHECK((router.midiFxTracks(0).notes & 1u) == 0);
    CHECK((router.midiFxTracks(0).plugins & 1u) == 0);
    REQUIRE(engine::bridge::applyParam(*r.e, ParamId::MidiStepOut, scope, 1.0f));
    r.press(0, 1, 100, NoteSource::Pad);
    r.press(0, 2, 100, NoteSource::Midi);
    r.press(0, 3, 100, NoteSource::Sequencer);
    const auto start = r.frame();
    r.blocks(1);
    const auto hits = r.sent(0x90);
    REQUIRE(hits.size() == 1);
    CHECK(hits.front().frame == start + 3);
    CHECK(hits.front().bytes[1] == 54); // the deck's STEP OUT note, unaffected by the old pitch chain
}
