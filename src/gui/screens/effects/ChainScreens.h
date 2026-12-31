// The device chain screens (screens/effects.md): one DEVICE CHAIN, the EffectPanel rack, opened from two places.
//   track.rack   from TRACK MENU's DEVICE CHAIN card (and its devices); BACK returns to TRACK MENU.
//   mixer.busFx  from a deck's FX key, the header's send FX key or MASTER. BACK returns to the opening page.
// Each has its own DEVICE PANEL (the expanded plug-in screen) and PLUGIN XY, so their BACK returns to the chain they
// were opened from. All of them edit the device at UiState::rackSlot; the TRACK, SEND and MASTER keys on either chain
// move it between the selected track's inserts, SEND 1–4 and MASTER 1–6.
#pragma once

#include "gui/core/ScreenHost.h"
#include "gui/core/UiState.h"
#include "gui/screens/effects/FxView.h"

#include <string_view>

namespace gui::screens
{
namespace chain
{
inline constexpr std::string_view kTrack = "track.rack", kTrackEditor = "track.rack.editor",
                                  kTrackXy = "track.rack.xy";
inline constexpr std::string_view kMixer = "mixer.busFx", kMixerEditor = "mixer.busFx.editor",
                                  kMixerXy = "mixer.busFx.xy";
inline constexpr std::string_view kLine = "line.rack", kLineEditor = "line.rack.editor", kLineXy = "line.rack.xy";
} // namespace chain

constexpr bool lineRack(std::string_view id) noexcept
{
    return id == chain::kLine || id == chain::kLineEditor || id == chain::kLineXy;
}

constexpr bool isDeviceChain(std::string_view id) noexcept { return id == chain::kTrack || id == chain::kMixer || id == chain::kLine; }
constexpr bool isDeviceEditor(std::string_view id) noexcept
{
    return id == chain::kTrackEditor || id == chain::kMixerEditor || id == chain::kLineEditor;
}
constexpr bool isDeviceXy(std::string_view id) noexcept { return id == chain::kTrackXy || id == chain::kMixerXy || id == chain::kLineXy; }
// A screen that shows the device at UiState::rackSlot: a chain, its DEVICE PANEL or its PLUGIN XY.
constexpr bool showsRackSlot(std::string_view id) noexcept
{
    return isDeviceChain(id) || isDeviceEditor(id) || isDeviceXy(id);
}
constexpr bool fromMixer(std::string_view id) noexcept
{
    return id == chain::kMixer || id == chain::kMixerEditor || id == chain::kMixerXy;
}
// The DEVICE PANEL and PLUGIN XY under the chain screen `id`.
constexpr std::string_view deviceEditorOf(std::string_view id) noexcept
{
    if (lineRack(id))
        return chain::kLineEditor;
    return fromMixer(id) ? chain::kMixerEditor : chain::kTrackEditor;
}
constexpr std::string_view deviceXyOf(std::string_view id) noexcept
{
    if (lineRack(id))
        return chain::kLineXy;
    return fromMixer(id) ? chain::kMixerXy : chain::kTrackXy;
}

// Start on the first occupied device in signal order, or the first place in an empty chain.
inline base::FxSlot firstBusSlot(ScreenHost& host, base::FxScope bus)
{
    const auto* view = host.viewAs<FxSlotsView>("fx.slots");
    const auto slots = deviceChain(view, bus);
    for (const auto slot : slots)
        if (! fxIsNone(fxSlotOf(view, slot).effect))
            return slot;
    return slots.front();
}

inline bool openBusChain(ScreenHost& host, base::FxScope bus)
{
    host.state().rackSlot = firstBusSlot(host, bus);
    return host.open(chain::kMixer);
}
} // namespace gui::screens
