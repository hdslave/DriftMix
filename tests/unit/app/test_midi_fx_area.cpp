// MIDI FX through app::UiRouter (app/views/track/MidiFx.cpp): the view "midiFx.slots" follows the model of the
// selected track; the commands edit it through the CommandBus (one undo step each, a slot's knob turns coalesced),
// refuse what does not apply, and run FREEZE TO PATTERN (refusals, the report, the next empty pattern or the shown
// one). No shell: the selection is the project's current scene / pattern and track 1.
#include "app/UiRouter.h"
#include "app/views/Areas.h"

#include "edit/CommandBus.h"
#include "gui/screens/midifx/MidiFxView.h"
#include "model/Project.h"
#include "params/MidiFx.h"

#include <catch_amalgamated.hpp>

#include <algorithm>

#include <string_view>

namespace fxp = params::midifx;
using gui::screens::MidiFxSlotsView;

namespace
{
struct Area
{
    edit::CommandBus bus;
    app::AppContext ctx;
    app::UiRouter router;
    Area() : bus(model::newProject())
    {
        ctx.bus = &bus;
        app::registerTrackArea(router, ctx);
    }
    bool cmd(std::string_view id, int a = 0, int b = 0, int c = 0) { return router.command({id, a, b, c}); }
    const MidiFxSlotsView& view() const
    {
        const auto* v = static_cast<const MidiFxSlotsView*>(router.view(gui::screens::kMidiFxView));
        REQUIRE(v != nullptr);
        return *v;
    }
    model::Project& edit() { return const_cast<model::Project&>(bus.project()); } // test set-up only
};

constexpr int kEcho = static_cast<int>(fxp::Type::Echo), kPitch = static_cast<int>(fxp::Type::Pitch);
} // namespace

TEST_CASE("midi fx area: the view follows the track; the commands edit it, one undo step each", "[app][midi-fx]")
{
    Area a;
    CHECK_FALSE(a.view().takes); // a deck
    CHECK_FALSE(a.cmd("midiFx.setType", 0, kEcho));
    a.edit().scenes[0].tracks[0].type = model::TrackType::Plugin;
    const auto before = a.bus.project();
    CHECK(a.view().takes);
    CHECK_FALSE(a.view().freezable);
    const auto c0 = a.view().changes;

    REQUIRE(a.cmd("midiFx.setType", 1, kEcho));
    CHECK(a.view().slots[1].type == kEcho);
    CHECK(a.view().slots[1].values == fxp::defaults(fxp::Type::Echo));
    CHECK(a.view().changes != c0);
    REQUIRE(a.cmd("midiFx.setValue", 1, fxp::echo::Repeats, 5));
    REQUIRE(a.cmd("midiFx.setValue", 1, fxp::echo::Repeats, 7));
    CHECK(a.view().slots[1].values[fxp::echo::Repeats] == 7);
    CHECK_FALSE(a.cmd("midiFx.setValue", 0, 0, 1)); // an empty slot
    REQUIRE(a.cmd("midiFx.toggleBypass", 1));
    CHECK(a.view().slots[1].bypass);
    CHECK_FALSE(a.cmd("midiFx.toggleBypass", 2)); // empty
    REQUIRE(a.cmd("midiFx.togglePatternOff"));
    CHECK(a.view().patternOff);
    CHECK(a.bus.project().scenes[0].patterns[0].midiFxOff[0]);

    REQUIRE(a.cmd("midiFx.select", 2));
    CHECK(a.view().selected == 2);
    CHECK_FALSE(a.cmd("midiFx.select", 3));
    CHECK(a.view().selected == 2);

    for (int i = 0; i < 4; ++i) // OFF, BYPASS, both REPEATS turns, NOTE ECHO
        REQUIRE(a.bus.undo());
    CHECK(a.bus.project() == before);

    // A PLUGIN track takes MIDI FX but does not freeze them.
    CHECK_FALSE(a.view().freezable);
    REQUIRE(a.cmd("midiFx.setType", 0, kPitch));
    CHECK_FALSE(a.cmd("midiFx.freeze"));
    CHECK(a.view().freeze.why == "EXTERNAL MIDI TRACKS ONLY");
}
