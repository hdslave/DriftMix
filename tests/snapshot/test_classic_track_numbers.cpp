#include "snapshot/Fixture.h"

#include "gui/core/Layout.h"
#include "gui/core/PerformanceLayout.h"

#include <catch_amalgamated.hpp>

TEST_CASE("snapshot.classic: the four player numbers stay over their own strips", "[snapshot][classic]")
{
    snapshot::ShellFixture fx;
    fx.shell->state().skin = gui::theme::Skin::Classic;
    REQUIRE(fx.shell->open("mixer"));
    const auto& dl = fx.settle();
    namespace grid = gui::layout::performance;
    for (std::size_t i = 0; i < grid::left.size(); ++i)
    {
        CAPTURE(i);
        const auto number = std::to_string(i + 1);
        const float left = grid::left[i] * grid::px;
        int found = 0;
        for (const auto& cmd : dl.commands())
            if (cmd.op == gui::DrawCmd::Op::Text && cmd.rect.y >= gui::layout::bodyY && cmd.rect.y < 196 && cmd.rect.x >= left &&
                cmd.rect.x < left + grid::width * grid::px && dl.textOf(cmd) == number)
                ++found;
        CHECK(found == 1);
    }
}
