#include "domain/ExternalMidi.h"

#include "edit/CommandBus.h"
#include "edit/Commands.h"
#include "model/Project.h"

#include <catch_amalgamated.hpp>

using model::TrackType;
namespace em = domain::externalMidi;

TEST_CASE("Loading legacy sources keeps mixer channels playable and spare lanes inert", "[external-midi]")
{
    const auto legacy = GENERATE(TrackType::Midi, TrackType::As1, TrackType::Thru);
    const bool replace = GENERATE(false, true);
    auto project = model::newProject();
    auto& scene = project->scenes[1];
    for (auto& track : scene.tracks)
    {
        track.type = legacy;
        track.midi.notes[0] = 41;
        track.solo = true;
    }
    scene.tracks[1].type = TrackType::Plugin;
    scene.tracks[2].type = TrackType::Sample;
    edit::CommandBus bus(replace ? model::newProject() : std::move(project));
    if (replace)
        bus.replaceProject(std::move(project));
    const auto& tracks = bus.project().scenes[1].tracks;
    CHECK(tracks[0].type == TrackType::Deck);
    CHECK(tracks[1].type == TrackType::Plugin);
    CHECK(tracks[2].type == TrackType::Sample);
    CHECK(tracks[3].type == TrackType::Deck);
    CHECK(tracks[0].midi.notes[0] == 41);
    for (int i = base::kDecks; i < base::kTracks; ++i)
    {
        const auto& track = tracks[static_cast<std::size_t>(i)];
        CHECK(track.type == TrackType::Sample);
        CHECK_FALSE(track.solo);
    }
    CHECK_FALSE(bus.undo());
}

TEST_CASE("external midi: other tracks take no preset and no AUDIO IN", "[external-midi]")
{
    auto project = model::newProject();
    auto& track = project->scenes[0].tracks[0];
    track.type = GENERATE(TrackType::Deck, TrackType::Sample, TrackType::Plugin);
    auto next = track.midi;
    next.synthPreset = "Maker/Device";
    CHECK_FALSE(em::setPreset(*project, 0, 0, std::move(next)));
    CHECK_FALSE(em::setAudioIn(*project, 0, 0, 1));
    int dropped = 0;
    CHECK_FALSE(em::changeType(*project, base::kScenes, 0, TrackType::Midi, dropped));
    CHECK_FALSE(em::changeType(*project, 0, -1, TrackType::Midi, dropped));
}
