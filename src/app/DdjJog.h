#pragma once

#include "base/Limits.h"
#include "dsp/SongGrid.h"
#include "hal/DdjDisplay.h"

namespace model { struct DeckTrack; }

namespace app
{
struct DeckStatus;

class DdjJog
{
public:
    // One per deck, updated on the UI thread. Borrowed overview data never leaves this call.
    const hal::DdjScreen& update(int deck, std::uint64_t ticket, const DeckStatus& s,
                                 const model::DeckTrack& track, bool onAir);
private:
    std::uint64_t ticket_ = 0;
    dsp::BeatGrid grid_ {};
    std::array<std::int64_t, base::kPads> cues_ {};
    bool complete_ = false;
    hal::DdjScreen screen_;
};
} // namespace app
