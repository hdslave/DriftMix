#include "domain/Render.h"
#include "edit/CommandBus.h"
#include "model/Project.h"

#include <catch_amalgamated.hpp>

using namespace domain::render;

TEST_CASE("render: TO TRACK refuses inactive slots when every mixer channel is occupied", "[render][driftmix]")
{
    auto p = model::newProject();
    const model::SampleRef ref {"sha256:mix", "$Lib/RenderedAudio/a_1.wav", "a_1", {}};
    CHECK(freeTracks(*p, 0).empty());
    CHECK_FALSE(placeOnTracks(*p, 0, {ref}));
    p->scenes[0].tracks[3].type = model::TrackType::Sample;
    CHECK(freeTracks(*p, 0) == std::vector<int> {3});
    CHECK_FALSE(placeOnTracks(*p, 0, {ref, ref}));
    edit::CommandBus bus(std::move(p));
    REQUIRE(bus.execute(placeOnTracks(bus.project(), 0, {ref})));
    CHECK(bus.project().scenes[0].tracks[3].playback.sample == ref.id);
    CHECK(bus.project().scenes[0].tracks[4].playback.sample.empty());
    CHECK(freeTracks(bus.project(), 0).empty());
    REQUIRE(bus.undo());
    CHECK(freeTracks(bus.project(), 0) == std::vector<int> {3});
}
