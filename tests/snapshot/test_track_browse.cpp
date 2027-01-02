// Without a library, SEARCH still appears on the rail and above knob 2.
#include "snapshot/Screens.h"

TEST_CASE("snapshot.track_browse: SEARCH and the empty library match the DriftMix frame", "[snapshot][browse]")
{
    snapshot::ShellFixture fx;
    snapshot::checkScreen(fx, "track.browse", "track_browse");
}
