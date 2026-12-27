// Pixel comparison of the empty DriftMix slot and its navigation header.
#include "snapshot/Screens.h"

TEST_CASE("snapshot.track_fx1: FX1 matches the DriftMix reference pixel for pixel", "[snapshot]")
{
    snapshot::ShellFixture fx;
    snapshot::checkScreen(fx, "track.fx1", "track_fx1");
}
