#include "domain/MidiFxFreeze.h"

#include "edit/CommandBus.h"
#include "edit/Commands.h"
#include "model/Project.h"
#include "params/MidiFx.h"

#include <catch_amalgamated.hpp>

TEST_CASE("MIDI FX freeze leaves mixer sources and their steps intact", "[midi-fx][freeze]")
{
    const auto type = GENERATE(model::TrackType::Deck, model::TrackType::Sample, model::TrackType::Plugin);
    const bool replace = GENERATE(false, true);
    auto project = model::newProject();
    auto& track = project->scenes[0].tracks[0];
    track.type = type;
    auto& slot = track.midiFx[0];
    slot.type = static_cast<int>(params::midifx::Type::Pitch);
    slot.values = params::midifx::defaults(params::midifx::Type::Pitch);
    project->scenes[0].patterns[0].cells[0][0].trig = model::Trig::Full;
    edit::CommandBus bus(std::move(project));
    const auto& scene = bus.project().scenes[0];
    const auto before = scene.patterns[0];
    const auto result = domain::midifx::freezeToPattern(bus.project(), 0, 0, 0, replace);
    CHECK_FALSE(result.command);
    CHECK(result.why == "EXTERNAL MIDI TRACKS ONLY");
    CHECK(scene.patterns[0] == before);
    CHECK_FALSE(bus.undo());
}

TEST_CASE("MIDI FX freeze rejects an invalid destination before indexing the project", "[midi-fx][freeze]")
{
    const auto project = model::newProject();
    const auto result = domain::midifx::freezeToPattern(*project, 0, 0, -1);
    CHECK_FALSE(result.command);
    CHECK(result.why == "NOTHING TO FREEZE");
}
