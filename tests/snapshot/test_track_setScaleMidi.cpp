// MIDI SCALE on a plug-in track.
#include "snapshot/Screens.h"

TEST_CASE("snapshot.track_setScaleMidi: shows the plug-in track scale", "[snapshot]")
{
    snapshot::ShellFixture fx;
    snapshot::v1PlaybackDefaults(fx);
    snapshot::selectFixtureTrack(fx, "track.setScaleMidi");
    snapshot::checkScreen(fx, "track.setScaleMidi", "track_setScaleMidi");
}
