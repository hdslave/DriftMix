// Pixel comparison of the empty DriftMix slot and its navigation header.
#include "snapshot/Screens.h"

TEST_CASE("snapshot.track_fx2: FX2 matches the DriftMix reference pixel for pixel", "[snapshot]")
{
    snapshot::ShellFixture fx;
    snapshot::checkScreen(fx, "track.fx2", "track_fx2");
}
