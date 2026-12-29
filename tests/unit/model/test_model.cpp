// The model and its reflection table.
#include "model/Reflect.h"

#include <catch_amalgamated.hpp>

#include <map>
#include <string>

TEST_CASE("model: the reflection table covers every struct with unique, stable tags", "[model]")
{
    STATIC_REQUIRE(model::reflectionComplete<model::Project>());
    STATIC_REQUIRE(model::reflectionComplete<model::Track>());
    STATIC_REQUIRE(model::fieldCount<model::Track>() == 37);
    std::map<std::string_view, int> tags;
    model::forEachField<model::Track>([&](const auto& f) { tags.emplace(f.name, f.tag); });
    CHECK(tags.size() == model::fieldCount<model::Track>());
    CHECK(tags.contains("directOut"));
    CHECK(tags.contains("insertFx"));
    CHECK(tags.contains("insertOrder"));
    CHECK(tags.contains("sendB"));
    CHECK(tags.contains("masterKeyFollow"));
    CHECK(tags.contains("midiFx"));
    CHECK(tags.contains("synthInput"));
    CHECK(tags.at("deck") == 34);
    CHECK(tags.at("eqLow") == 35);
    CHECK(tags.at("eqMid") == 36);
    CHECK(tags.at("eqHigh") == 37);
    CHECK(model::structName<model::Scene>() == "Scene");
}

TEST_CASE("model: a new project starts with four decks and flat EQ", "[model]")
{
    const auto p = model::newProject();
    CHECK(p->settings.tempo == 120.0);
    for (const auto& scene : p->scenes)
    {
        for (std::size_t i = 0; i < scene.tracks.size(); ++i)
        {
            const auto& track = scene.tracks[i];
            CHECK(track.type == (i < base::kDecks ? model::TrackType::Deck : model::TrackType::Sample));
            CHECK(track.eqLow == 0);
            CHECK(track.eqMid == 0);
            CHECK(track.eqHigh == 0);
        }
    }
    CHECK(p->scenes[0].tracks[0].midi.notes[0] == 60);
    CHECK(p->scenes[0].tracks[0].midi.cc1[0].cc == 7);
    CHECK(p->scenes[0].tracks[0].midi.cc2[5].cc == 76);
    CHECK(p->scenes[0].tracks[0].midi.program == 0); // no OFF (plan §9.5)
    CHECK(p->scenes[15].patterns[15].length == 16);
    CHECK(p->scenes[3].patterns[2].cells[15][63].empty());
    CHECK(p->midi.output.channels[15] == 16);
    CHECK_FALSE(p->scenes[0].bpm.has_value());
}

TEST_CASE("model: step locks stay sorted and unique", "[model]")
{
    model::Pattern p;
    p.setLock({3, 1, model::LockSlot::Pitch, 1.0, {}});
    p.setLock({0, 5, model::LockSlot::MidiNote, 64.0, {}});
    p.setLock({3, 1, model::LockSlot::Volume, 90.0, model::LockChange::Glide});
    p.setLock({3, 1, model::LockSlot::Pitch, -2.0, {}}); // replaces
    REQUIRE(p.locks.size() == 3);
    CHECK(p.locks[0].slot == model::LockSlot::MidiNote);
    CHECK(p.locks[1].slot == model::LockSlot::Volume);
    REQUIRE(p.lock(3, 1, model::LockSlot::Pitch) != nullptr);
    CHECK(p.lock(3, 1, model::LockSlot::Pitch)->value == -2.0);
    CHECK(p.lock(3, 2, model::LockSlot::Pitch) == nullptr);
    CHECK(p.clearLock(0, 5, model::LockSlot::MidiNote));
    CHECK_FALSE(p.clearLock(0, 5, model::LockSlot::MidiNote));
    CHECK(p.locks.size() == 2);
}
