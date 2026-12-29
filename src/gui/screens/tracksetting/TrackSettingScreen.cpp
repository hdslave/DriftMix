// TRACK SETTING shows the four deck tracks beside the MASTER meter. The strip edits the selected
// track. Selecting a pair of tiles exchanges their contents and sequences.
#include "gui/screens/Screens.h"

namespace gui::screens
{
namespace
{
constexpr StripSpec kTrackSettingStrip {
    "TRACK {track}", {"env.velocitySensitive", "track.choke", "track.colour", "track.motionRec", "track.muteMode", ""}};
} // namespace

void registerTrackSetting(ScreenRegistry& screens, BodyRegistry&)
{
    screens.add(ScreenSpec {.id = "trackSetting",
                            .title = "TRACK SETTING",
                            .parent = "home",
                            .body = BodyTemplate::ContentMeter,
                            .contextBar = ContextBarKind::Menu,
                            .rail = {},
                            .bodyComponent = "TrackTile",
                            .strip = kTrackSettingStrip,
                            .meter = "master",
                            .alignToPads = true});
}
} // namespace gui::screens
