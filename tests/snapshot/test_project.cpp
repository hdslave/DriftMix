// PROJECT title band and actions with no saved project.
#include "snapshot/Fixture.h"

#include <catch_amalgamated.hpp>

TEST_CASE("snapshot.project: PROJECT renders its action rows", "[snapshot]")
{
    snapshot::ShellFixture fx;
    REQUIRE(fx.shell->open("project"));
    // The page remembers its row for the whole run; the picture has the first one.
    fx.shell->dispatch({hal::ControlEvent::Kind::Turn, hal::Control::Selector, std::int16_t {-20}}, fx.now += 10);
    fx.settle();
    const auto d = fx.against("project");
    INFO("differing " << d.differing << " in [" << d.x0 << "," << d.y0 << " – " << d.x1 << "," << d.y1 << "]");
    CHECK(d.same());
}

TEST_CASE("snapshot.project: copying the current scene confirms the chosen destination", "[snapshot]")
{
    snapshot::ShellFixture fx;
    gui::UiCommand received {};
    bool copied = false;
    fx.onCommand = [&](const gui::UiCommand& command) {
        if (command.id == "scene.copyTo")
        {
            received = command;
            copied = true;
        }
        return true;
    };
    REQUIRE(fx.shell->open("project"));
    fx.settle();
    fx.shell->state().scene = 2;
    using Control = hal::Control;
    using Kind = hal::ControlEvent::Kind;
    const auto control = [&](Kind kind, Control id, int value = 0) {
        fx.shell->dispatch({kind, id, static_cast<std::int16_t>(value)}, fx.now += 10);
        fx.settle();
    };
    control(Kind::Turn, Control::Selector, -20);
    control(Kind::Turn, Control::Selector, 6); // SCENE TOOLS
    control(Kind::Press, Control::SelectorPush);
    control(Kind::Turn, Control::Selector, 2); // COPY CURRENT SCENE
    control(Kind::Press, Control::SelectorPush); // choose a destination
    REQUIRE(fx.shell->popupOpen());
    control(Kind::Press, Control::SelectorPush); // SCENE 1
    REQUIRE(fx.shell->popupOpen());
    CHECK_FALSE(copied);
    control(Kind::Turn, Control::Selector, 1); // CANCEL → COPY
    control(Kind::Press, Control::SelectorPush);
    REQUIRE(copied);
    CHECK(received.a == 1);
    CHECK(received.b == 0);
}
