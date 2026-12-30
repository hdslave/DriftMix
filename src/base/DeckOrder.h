// Presentation only. Mixer channels have fixed deck identities in projects, routes and MIDI.
// Only the first four positions move. OFF, the line input and other addresses pass through.
#pragma once

#include "base/Limits.h"

namespace base
{
struct DeckOrder
{
    bool mixer = false;

    // Zero-based physical position -> deck index.
    constexpr int indexAt(int position) const noexcept
    {
        static_assert(kDecks == 4);
        constexpr int channels[] = {2, 0, 1, 3};
        return mixer && deckIndex(position) ? channels[position] : position;
    }

    // Screen labels and the panel use one-based addresses.
    constexpr int deckAt(int slot) const noexcept { return indexAt(slot - 1) + 1; }
    constexpr int slotOf(int deck) const noexcept
    {
        for (int slot = 1; slot <= kDecks; ++slot)
            if (deckAt(slot) == deck)
                return slot;
        return deck;
    }
    constexpr int step(int deck, int detents) const noexcept
    {
        return deckAt((slotOf(deck) - 1 + detents % kDecks + kDecks) % kDecks + 1);
    }
};
} // namespace base
