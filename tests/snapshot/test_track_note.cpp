#include "snapshot/Screens.h"

TEST_CASE("snapshot.track_note: NOTE shows the plug-in instrument", "[snapshot]")
{
    snapshot::ShellFixture fx;
    snapshot::selectFixtureTrack(fx, "track.note");
    snapshot::checkScreen(fx, "track.note", "track_note");
}
